#include "mill_panelheater_gen2.h"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "esphome/core/util.h"
#ifdef USE_NETWORK
#include "esphome/components/network/util.h"
#endif

namespace esphome::mill_panelheater_gen2 {

static const char *const TAG = "mill_panelheater_gen2.climate";

// WiFi light sequences as the original WiFi module sends them; each step goes out 250 ms apart.
using WifiLightStep = MillPanelHeaterGen2::WifiLightStep;
static constexpr WifiLightStep WIFI_LIGHT_CONNECTED[] = {
    {true, 0x02, 0}, {true, 0x02, 0}, {true, 0x04, 0}, {false, 0x52, 0x01}};
static constexpr WifiLightStep WIFI_LIGHT_NOT_CONNECTED[] = {
    {false, 0x52, 0x00}, {true, 0x05, 0}, {true, 0x03, 0}, {true, 0x03, 0}};

void MillPanelHeaterGen2::setup() {
  ESP_LOGD(TAG, "MillPanelHeaterGen2 initialization...");
  this->reset_communication_timeout_();

  if (this->restore_mode_select_ != nullptr) {
    this->restore_mode_ = this->restore_mode_select_->load();
  }

  this->startup_command_pending_ = false;
  this->startup_mode_.reset();
  this->startup_target_temperature_.reset();

  switch (this->restore_mode_) {
    case NO_RESTORE:
      ESP_LOGD(TAG, "Restore mode: NO_RESTORE");
      break;
    case RESTORE: {
      ESP_LOGD(TAG, "Restore mode: RESTORE");
      auto restore = this->restore_state_();
      if (restore.has_value()) {
        if (restore->mode == climate::CLIMATE_MODE_OFF || restore->mode == climate::CLIMATE_MODE_HEAT) {
          this->startup_mode_ = restore->mode;
          const float restored_target_temperature = restore->target_temperature;
          if (std::isfinite(restored_target_temperature) &&
              restored_target_temperature >= MIN_TARGET_TEMPERATURE &&
              restored_target_temperature <= MAX_TARGET_TEMPERATURE) {
            this->startup_target_temperature_ = restored_target_temperature;
          }
          ESP_LOGI(TAG, "Loaded saved climate state: mode=%s, target=%.1f C",
                   LOG_STR_ARG(climate::climate_mode_to_string(*this->startup_mode_)),
                   restored_target_temperature);
          this->startup_command_pending_ = true;
        } else {
          ESP_LOGW(TAG, "Saved climate mode is unsupported; skipping startup restore");
        }
      } else {
        ESP_LOGD(TAG, "No previously saved climate state to restore");
      }
      break;
    }
    case ALWAYS_OFF:
      ESP_LOGD(TAG, "Restore mode: ALWAYS_OFF");
      this->startup_mode_ = climate::CLIMATE_MODE_OFF;
      this->startup_command_pending_ = true;
      break;
    case ALWAYS_ON:
      ESP_LOGD(TAG, "Restore mode: ALWAYS_ON");
      this->startup_mode_ = climate::CLIMATE_MODE_HEAT;
      this->startup_command_pending_ = true;
      break;
  }
  if (this->startup_command_pending_) {
    ESP_LOGD(TAG, "Startup command queued until the first valid heater status frame");
  }

  if (this->wifi_light_) {
    this->set_timeout("wifi_light_start", STATUS_REQUEST_START_DELAY_MS, [this]() {
      this->set_interval("wifi_light", WIFI_LIGHT_STEP_MS, [this]() { this->update_wifi_light_(); });
    });
  }

  if (this->status_request_interval_ > 0) {
    this->set_timeout("status_request_start", STATUS_REQUEST_START_DELAY_MS, [this]() {
      this->send_status_request_();
      this->set_interval("status_request", this->status_request_interval_, [this]() {
        // Commands close together can upset the heater's controller: skip this request when a
        // command went out just before it.
        if (millis() - this->last_command_time_ >= STATUS_REQUEST_COMMAND_GAP_MS) {
          this->send_status_request_();
        }
      });
    });
  }
}

RestoreMode RestoreModeSelect::load() {
  static constexpr uint32_t PREFERENCE_VERSION = 0x4D5A0201UL;
  this->preference_ = this->make_entity_preference<uint8_t>(PREFERENCE_VERSION);
  uint8_t selected = static_cast<uint8_t>(NO_RESTORE);
  if (!this->preference_.load(&selected) || selected > static_cast<uint8_t>(ALWAYS_ON)) {
    selected = static_cast<uint8_t>(NO_RESTORE);
    ESP_LOGD(TAG, "Using default restore mode: NO_RESTORE");
  } else {
    ESP_LOGD(TAG, "Loaded restore mode selection index %u", static_cast<unsigned>(selected));
  }
  this->publish_state(selected);
  return static_cast<RestoreMode>(selected);
}

void RestoreModeSelect::control(size_t index) {
  if (index > static_cast<size_t>(ALWAYS_ON) || this->parent_ == nullptr) {
    ESP_LOGW(TAG, "Ignoring invalid restore mode selection index %u", static_cast<unsigned>(index));
    return;
  }
  const auto mode = static_cast<RestoreMode>(index);
  const uint8_t stored = static_cast<uint8_t>(mode);
  this->preference_.save(&stored);
  if (global_preferences != nullptr && !global_preferences->sync()) {
    ESP_LOGW(TAG, "Could not immediately persist restore mode selection");
  }
  this->publish_state(index);
  this->parent_->set_restore_mode(mode);
}

void MillPanelHeaterGen2::dump_config() {
  ESP_LOGCONFIG(TAG, "MillPanelHeaterGen2:");
  LOG_CLIMATE("", "MillPanelHeaterGen2 Climate", this);
  LOG_SENSOR("  ", "Estimated Power", this->power_sensor_);
  LOG_BINARY_SENSOR("  ", "Manual Mode", this->manual_mode_sensor_);
  ESP_LOGCONFIG(TAG, "  WiFi light: %s", YESNO(this->wifi_light_));
  if (this->status_request_interval_ > 0) {
    ESP_LOGCONFIG(TAG, "  Status request interval: %u ms", static_cast<unsigned>(this->status_request_interval_));
  }
  if (this->power_sensor_ != nullptr) {
    ESP_LOGCONFIG(TAG, "  Rated power: %.0f W", this->rated_power_);
  }
}

void MillPanelHeaterGen2::loop() {
  this->receive_byte_();

  if (!this->new_data_) {
    return;
  }
  this->new_data_ = false;

  if (this->received_length_ <= COMMAND_TYPE_POS) {
    ESP_LOGD(TAG, "Ignoring short frame: payload has %u bytes; command type is unavailable",
             static_cast<unsigned>(this->received_length_));
    return;
  }

  if (this->received_data_[COMMAND_TYPE_POS] == WIFI_MODE_CHANGED_COMMAND_TYPE &&
      this->received_data_[WIFI_MODE_CHANGED_VALUE_POS] == 0x00) {
    // The frame does not say which way. Right after a "connected" light sequence it is that sequence
    // switching WiFi on; otherwise the WiFi button was pressed. Status frames carry the actual state.
    const bool after_wifi_light = this->wifi_light_connected_played_ &&
                                  millis() - this->wifi_light_connected_played_time_ < WIFI_LIGHT_MODE_CHANGE_MS;
    this->set_manual_mode_(after_wifi_light ? false : !this->manual_mode_);
    return;
  }

  if (this->received_data_[COMMAND_TYPE_POS] != STATUS_COMMAND_TYPE) {
    ESP_LOGV(TAG, "Ignoring frame: type 0x%02X is not status type 0x%02X", this->received_data_[COMMAND_TYPE_POS],
             STATUS_COMMAND_TYPE);
    return;
  }

  const size_t declared_length = this->received_data_[FRAME_LENGTH_POS];
  const bool extended = declared_length == EXTENDED_STATUS_FRAME_LENGTH;
  if ((declared_length != STATUS_FRAME_LENGTH && !extended) ||
      this->received_length_ != declared_length - FRAME_OVERHEAD_SIZE) {
    ESP_LOGW(TAG, "Rejecting C9 status frame: declared length=%u, payload length=%u; expected %u or %u",
             static_cast<unsigned>(declared_length), static_cast<unsigned>(this->received_length_),
             static_cast<unsigned>(STATUS_FRAME_LENGTH), static_cast<unsigned>(EXTENDED_STATUS_FRAME_LENGTH));
    return;
  }

  const uint8_t expected_checksum = this->received_data_[this->received_length_ - 1];
  const uint8_t calculated_checksum = checksum(this->received_data_.data(), this->received_length_ - 1);
  if (expected_checksum != calculated_checksum) {
    ESP_LOGW(TAG, "Rejecting C9 status frame: checksum 0x%02X does not match calculated checksum 0x%02X",
             expected_checksum, calculated_checksum);
    return;
  }

  const uint8_t raw_target_temperature = this->received_data_[extended ? EXTENDED_TARGET_TEMP_POS : TARGET_TEMP_POS];
  const uint16_t raw_current_temperature =
      extended ? encode_uint16(this->received_data_[EXTENDED_CURRENT_TEMP_HIGH_POS],
                               this->received_data_[EXTENDED_CURRENT_TEMP_LOW_POS])
               : this->received_data_[CURRENT_TEMP_POS];
  const uint8_t raw_mode = this->received_data_[extended ? EXTENDED_MODE_POS : MODE_POS];
  const uint8_t raw_action = this->received_data_[extended ? EXTENDED_ACTION_POS : ACTION_POS];
  // After its controller resets, the oil heater reports target 0 until it receives a new one.
  const bool target_lost = extended && raw_target_temperature == LOST_TARGET_TEMPERATURE;
  if (!target_lost &&
      (raw_target_temperature < MIN_TARGET_TEMPERATURE || raw_target_temperature > MAX_TARGET_TEMPERATURE)) {
    ESP_LOGW(TAG, "Rejecting C9 status frame: target temperature %u is outside supported range %u-%u",
             static_cast<unsigned>(raw_target_temperature), static_cast<unsigned>(MIN_TARGET_TEMPERATURE),
             static_cast<unsigned>(MAX_TARGET_TEMPERATURE));
    return;
  }
  if (raw_mode != PROTOCOL_MODE_OFF && raw_mode != PROTOCOL_MODE_HEAT) {
    ESP_LOGW(TAG, "Rejecting C9 status frame: unsupported mode value 0x%02X", raw_mode);
    return;
  }
  if (raw_action != PROTOCOL_ACTION_IDLE && raw_action != PROTOCOL_ACTION_HEATING) {
    ESP_LOGW(TAG, "Rejecting C9 status frame: unsupported action value 0x%02X", static_cast<unsigned>(raw_action));
    return;
  }

  this->status_clear_warning();
  // In manual mode the heater only reports changes and never answers, so silence is expected.
  const bool manual_mode = extended && this->received_data_[EXTENDED_MANUAL_MODE_POS] != 0;
  this->set_manual_mode_(manual_mode);
  if (manual_mode) {
    this->cancel_timeout("communication_timeout");
  } else {
    this->reset_communication_timeout_();
  }

  const bool known_target_valid = std::isfinite(this->target_temperature) &&
                                  this->target_temperature >= MIN_TARGET_TEMPERATURE &&
                                  this->target_temperature <= MAX_TARGET_TEMPERATURE;
  const auto known_target = known_target_valid ? static_cast<uint8_t>(roundf(this->target_temperature)) : uint8_t{0};
  if (!target_lost) {
    this->target_temperature = raw_target_temperature;
  }
  this->current_temperature = extended ? raw_current_temperature / 10.0f : raw_current_temperature;

  if (raw_mode == PROTOCOL_MODE_OFF) {
    this->mode = climate::CLIMATE_MODE_OFF;
    this->action = climate::CLIMATE_ACTION_OFF;
  } else {
    this->mode = climate::CLIMATE_MODE_HEAT;
    this->action = raw_action == PROTOCOL_ACTION_IDLE ? climate::CLIMATE_ACTION_IDLE : climate::CLIMATE_ACTION_HEATING;
  }

  ESP_LOGD(TAG, "C9 status: target=%.1f C, current=%.1f C (raw=%u), mode=%s, action=%s", this->target_temperature,
           this->current_temperature, static_cast<unsigned>(raw_current_temperature),
           LOG_STR_ARG(climate::climate_mode_to_string(this->mode)),
           LOG_STR_ARG(climate::climate_action_to_string(this->action)));
  this->publish_state();

  bool target_sent = false;
  if (target_lost && raw_mode == PROTOCOL_MODE_HEAT && !this->target_restore_sent_ && known_target != 0) {
    // Restored once per loss and only while on: while off, the target goes out with the next power-on
    // command (see control()).
    ESP_LOGI(TAG, "Heater lost its target; restoring %u C", static_cast<unsigned>(known_target));
    this->send_temperature_command_(known_target);
    this->target_restore_sent_ = true;
    target_sent = true;
  } else if (!target_lost) {
    this->target_restore_sent_ = false;
  }

  if (this->target_followup_pending_) {
    // First status after a 0x52 or a WiFi light sequence. Both put a heater that is on back in its
    // just-switched-on state, where it runs its element until it receives a temperature command.
    this->target_followup_pending_ = false;
    const uint8_t target = target_lost ? known_target : raw_target_temperature;
    if (raw_mode == PROTOCOL_MODE_HEAT && !target_sent) {
      if (target != 0) {
        this->send_temperature_command_(target);
      } else {
        // On after a power cut, which cleared the heater's target, and no target known here either.
        ESP_LOGW(TAG, "Heater is on without a target; switching it off");
        this->send_power_command_(PROTOCOL_MODE_OFF);
      }
    }
  }

  if (this->startup_command_pending_ && !this->startup_command_in_flight_) {
    const bool mode_matches =
        !this->startup_mode_.has_value() ||
        (this->mode == *this->startup_mode_);
    const bool temperature_matches =
        !this->startup_target_temperature_.has_value() ||
        (raw_target_temperature == static_cast<uint8_t>(roundf(*this->startup_target_temperature_)));

    if (mode_matches && temperature_matches) {
      this->startup_command_pending_ = false;
      ESP_LOGI(TAG, "Startup restore confirmed by heater status");
    } else if (this->startup_command_attempts_ >= MAX_STARTUP_COMMAND_ATTEMPTS) {
      this->startup_command_pending_ = false;
      ESP_LOGW(TAG, "Startup restore was not confirmed after %u command attempts; accepting heater-reported state",
               static_cast<unsigned>(this->startup_command_attempts_));
    } else if (!this->startup_command_scheduled_) {
      this->startup_command_scheduled_ = true;
      ESP_LOGI(TAG, "Scheduling startup restore command after heater status frame");
      this->set_timeout("startup_restore_command", STARTUP_COMMAND_DELAY_MS, [this]() {
        this->startup_command_scheduled_ = false;
        if (!this->startup_command_pending_) {
          return;
        }

        auto call = this->make_call();
        if (this->startup_mode_.has_value()) {
          call.set_mode(*this->startup_mode_);
        }
        if (this->startup_target_temperature_.has_value()) {
          call.set_target_temperature(*this->startup_target_temperature_);
        }
        this->startup_command_attempts_++;
        this->startup_command_in_flight_ = true;
        ESP_LOGI(TAG, "Sending startup restore command (attempt %u/%u); waiting for heater confirmation",
                 static_cast<unsigned>(this->startup_command_attempts_),
                 static_cast<unsigned>(MAX_STARTUP_COMMAND_ATTEMPTS));
        call.perform();
        this->set_timeout("startup_restore_verify", STARTUP_COMMAND_SETTLE_MS, [this]() {
          this->startup_command_in_flight_ = false;
        });
      });
    }
  }
  // Keep periodic power samples: integration sensors use each source update as an integration timestamp.
  this->publish_power_state_();
}

void MillPanelHeaterGen2::publish_power_state_() {
  if (this->power_sensor_ == nullptr) {
    return;
  }

  const float power = this->action == climate::CLIMATE_ACTION_HEATING ? this->rated_power_ : 0.0f;
  this->power_sensor_->publish_state(power);
}

void MillPanelHeaterGen2::set_manual_mode_(bool manual_mode) {
  if (manual_mode && !this->manual_mode_) {
    ESP_LOGI(TAG, "WiFi switched off at the heater: it follows its own dial and ignores commands");
    // Its silence is expected now.
    this->cancel_timeout("communication_timeout");
  } else if (!manual_mode && this->manual_mode_) {
    ESP_LOGI(TAG, "WiFi switched on again at the heater");
    // Show the WiFi light state again; no light sequence went out while in manual mode.
    this->wifi_light_shown_valid_ = false;
  }
  this->manual_mode_ = manual_mode;
  if (this->manual_mode_sensor_ != nullptr) {
    this->manual_mode_sensor_->publish_state(manual_mode);
  }
}

void MillPanelHeaterGen2::reset_communication_timeout_() {
  this->set_timeout("communication_timeout", COMMUNICATION_TIMEOUT_MS, [this]() {
    ESP_LOGW(TAG, "Communication timeout: no C9 frame received for %u seconds",
             static_cast<unsigned>(COMMUNICATION_TIMEOUT_MS / 1000));
    this->status_set_warning("Communication timeout");
    this->current_temperature = NAN;
    this->target_temperature = NAN;
    this->publish_state();
    if (this->power_sensor_ != nullptr) {
      this->power_sensor_->publish_state(NAN);
    }
  });
}

void MillPanelHeaterGen2::receive_byte_() {
  if (this->available() == 0) {
    return;
  }

  uint8_t byte;
  if (!this->read_byte(&byte)) {
    return;
  }

  ESP_LOGVV(TAG, "RX byte: byte=0x%02X, receive_in_progress=%s, buffer_length=%u", byte,
            YESNO(this->receive_in_progress_), static_cast<unsigned>(this->received_length_));

  const uint32_t now = millis();
  if (this->receive_in_progress_ && now - this->last_receive_byte_time_ > RECEIVE_TIMEOUT_MS) {
    ESP_LOGD(TAG, "Discarding incomplete frame after receive timeout: payload_length=%u, expected_payload_length=%u",
             static_cast<unsigned>(this->received_length_), static_cast<unsigned>(this->expected_payload_length_));
    this->reset_receive_state_();
  }

  if (this->skip_remaining_ > 0) {
    this->skip_remaining_--;
    return;
  }

  if (!this->receive_in_progress_) {
    if (byte == START_MARKER) {
      this->start_receive_frame_();
    }
    return;
  }

  this->last_receive_byte_time_ = now;

  if (this->expected_payload_length_ != 0 && this->received_length_ == this->expected_payload_length_) {
    if (byte != END_MARKER) {
      ESP_LOGD(TAG, "Rejecting frame with invalid final byte 0x%02X", byte);
      this->log_frame_("Rejecting frame with invalid final byte", byte);
      this->reset_receive_state_();
      if (byte == START_MARKER) {
        this->start_receive_frame_();
      }
      return;
    }

    this->log_frame_("Received length-complete frame", byte);
    this->receive_in_progress_ = false;
    this->new_data_ = true;
    return;
  }

  if (this->received_length_ >= this->received_data_.size()) {
    this->log_frame_("Rejecting overlong frame", byte);
    ESP_LOGW(TAG, "Rejecting frame: payload exceeds %u-byte receive buffer; overflow byte is 0x%02X",
             static_cast<unsigned>(this->received_data_.size()), byte);
    this->reset_receive_state_();
    return;
  }

  this->received_data_[this->received_length_++] = byte;

  if (this->received_length_ == FRAME_LENGTH_POS + 1) {
    const size_t declared_frame_length = this->received_data_[FRAME_LENGTH_POS];
    if (declared_frame_length < MIN_FRAME_LENGTH) {
      ESP_LOGW(TAG, "Rejecting frame with invalid declared length %u", static_cast<unsigned>(declared_frame_length));
      this->reset_receive_state_();
      return;
    }
    if (declared_frame_length > this->received_data_.size() + FRAME_OVERHEAD_SIZE) {
      // Oil heaters answer the first short light command after they boot with a 133-byte frame.
      // Skip it whole, so bytes inside it cannot be taken for the start of a frame.
      ESP_LOGD(TAG, "Skipping %u-byte frame", static_cast<unsigned>(declared_frame_length));
      this->skip_remaining_ = declared_frame_length - this->received_length_ - 1;
      this->reset_receive_state_();
      return;
    }
    this->expected_payload_length_ = declared_frame_length - FRAME_OVERHEAD_SIZE;
  }
}

void MillPanelHeaterGen2::reset_receive_state_() {
  this->received_length_ = 0;
  this->expected_payload_length_ = 0;
  this->receive_in_progress_ = false;
  this->new_data_ = false;
}

void MillPanelHeaterGen2::start_receive_frame_() {
  this->received_length_ = 0;
  this->expected_payload_length_ = 0;
  this->receive_in_progress_ = true;
  this->new_data_ = false;
  this->last_receive_byte_time_ = millis();
}

void MillPanelHeaterGen2::log_frame_(const char *message, uint8_t last_byte) const {
  std::array<uint8_t, RECEIVE_BUFFER_SIZE + 2> frame{};
  char hex_buffer[format_hex_pretty_size(RECEIVE_BUFFER_SIZE + 2)];
  size_t frame_length = 0;
  frame[frame_length++] = START_MARKER;
  for (size_t i = 0; i < this->received_length_; i++) {
    frame[frame_length++] = this->received_data_[i];
  }
  frame[frame_length++] = last_byte;

  if (this->received_length_ > COMMAND_TYPE_POS) {
    ESP_LOGD(TAG, "%s: bytes=%s, length=%u, payload_length=%u, type=0x%02X, last_byte=0x%02X", message,
             format_hex_pretty_to(hex_buffer, frame.data(), frame_length, '.'), static_cast<unsigned>(frame_length),
             static_cast<unsigned>(this->received_length_), this->received_data_[COMMAND_TYPE_POS], last_byte);
  } else {
    ESP_LOGD(TAG, "%s: bytes=%s, length=%u, payload_length=%u, type=unavailable, last_byte=0x%02X", message,
             format_hex_pretty_to(hex_buffer, frame.data(), frame_length, '.'), static_cast<unsigned>(frame_length),
             static_cast<unsigned>(this->received_length_), last_byte);
  }
}

climate::ClimateTraits MillPanelHeaterGen2::traits() {
  climate::ClimateTraits traits;
  traits.set_visual_target_temperature_step(1);
  traits.set_visual_current_temperature_step(1);
  traits.set_visual_min_temperature(MIN_TARGET_TEMPERATURE);
  traits.set_visual_max_temperature(MAX_TARGET_TEMPERATURE);
  traits.add_feature_flags(climate::CLIMATE_SUPPORTS_CURRENT_TEMPERATURE | climate::CLIMATE_SUPPORTS_ACTION);
  traits.set_supported_modes({
      climate::CLIMATE_MODE_OFF,
      climate::CLIMATE_MODE_HEAT,
  });
  return traits;
}

void MillPanelHeaterGen2::control(const climate::ClimateCall &call) {
  const auto requested_mode = call.get_mode();
  const auto requested_target_temperature = call.get_target_temperature();
  ESP_LOGD(TAG, "control() called: mode_set=%s, target_temperature_set=%s", YESNO(requested_mode.has_value()),
           YESNO(requested_target_temperature.has_value()));
  if (requested_mode.has_value()) {
    ESP_LOGD(TAG, "control() requested mode=%s", LOG_STR_ARG(climate::climate_mode_to_string(*requested_mode)));
  }
  if (this->manual_mode_) {
    ESP_LOGW(TAG, "Heater is in manual mode and ignores commands until WiFi is switched on at the heater");
  }
  if (requested_target_temperature.has_value()) {
    ESP_LOGD(TAG, "control() requested target_temperature=%.1f", *requested_target_temperature);
  }

  const bool target_temperature_is_valid =
      !requested_target_temperature.has_value() ||
      (std::isfinite(*requested_target_temperature) && *requested_target_temperature >= MIN_TARGET_TEMPERATURE &&
       *requested_target_temperature <= MAX_TARGET_TEMPERATURE);
  if (!target_temperature_is_valid) {
    ESP_LOGW(TAG, "Ignoring target temperature %.1f: supported range is %u-%u C", *requested_target_temperature,
             static_cast<unsigned>(MIN_TARGET_TEMPERATURE), static_cast<unsigned>(MAX_TARGET_TEMPERATURE));
  }

  bool state_changed = false;
  bool mode_command_sent = false;
  bool power_on_command_sent = false;
  if (requested_mode.has_value()) {
    switch (*requested_mode) {
      case climate::CLIMATE_MODE_OFF:
        this->send_power_command_(PROTOCOL_MODE_OFF);
        mode_command_sent = true;
        this->mode = climate::CLIMATE_MODE_OFF;
        this->action = climate::CLIMATE_ACTION_OFF;
        state_changed = true;
        ESP_LOGD(TAG, "Mode command sent; awaiting C9 status confirmation");
        break;
      case climate::CLIMATE_MODE_HEAT:
        this->send_power_command_(PROTOCOL_MODE_HEAT);
        mode_command_sent = true;
        power_on_command_sent = true;
        this->mode = climate::CLIMATE_MODE_HEAT;
        this->action = climate::CLIMATE_ACTION_IDLE;
        state_changed = true;
        ESP_LOGD(TAG, "Mode command sent; awaiting C9 status confirmation");
        break;
      default:
        ESP_LOGW(TAG, "Ignoring unsupported mode request");
        break;
    }
  }

  if (requested_target_temperature.has_value() && target_temperature_is_valid) {
    const auto temperature = static_cast<uint8_t>(roundf(*requested_target_temperature));
    if (mode_command_sent) {
      ESP_LOGD(TAG, "Deferring temperature command by %u ms after mode command",
               static_cast<unsigned>(TEMPERATURE_COMMAND_DELAY_MS));
      this->set_timeout("deferred_temperature_command", TEMPERATURE_COMMAND_DELAY_MS,
                        [this, temperature]() { this->send_temperature_command_(temperature); });
    } else {
      this->send_temperature_command_(temperature);
    }
    this->target_temperature = temperature;
    state_changed = true;
    ESP_LOGD(TAG, "Temperature command sent; awaiting C9 status confirmation");
  } else if (power_on_command_sent && std::isfinite(this->target_temperature) &&
             this->target_temperature >= MIN_TARGET_TEMPERATURE && this->target_temperature <= MAX_TARGET_TEMPERATURE) {
    // Without a temperature command after power-on, the heater runs its element regardless of the
    // target (see loop()). Send the current target.
    const auto temperature = static_cast<uint8_t>(roundf(this->target_temperature));
    ESP_LOGD(TAG, "Sending the current target %u C after the power-on command", static_cast<unsigned>(temperature));
    this->set_timeout("deferred_temperature_command", TEMPERATURE_COMMAND_DELAY_MS,
                      [this, temperature]() { this->send_temperature_command_(temperature); });
  }

  // Persist the requested climate state immediately. A hard power loss can occur before the
  // heater's next status frame or ESPHome's normal preference sync.
  if (state_changed) {
    this->publish_state();
    if (global_preferences != nullptr && !global_preferences->sync()) {
      ESP_LOGW(TAG, "Could not immediately persist requested climate state");
    }
  }
}

void MillPanelHeaterGen2::send_power_command_(uint8_t mode_value) {
  static constexpr std::array<uint8_t, COMMAND_PAYLOAD_SIZE> PAYLOAD{
      0x00, 0x10, 0x06, 0x00, 0x47, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  };
  this->send_command_(PAYLOAD, POWER_COMMAND_VALUE_POS, mode_value);
}

void MillPanelHeaterGen2::send_temperature_command_(uint8_t temperature) {
  static constexpr std::array<uint8_t, COMMAND_PAYLOAD_SIZE> PAYLOAD{
      0x00, 0x10, 0x22, 0x00, 0x46, 0x01, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00,
  };
  this->send_command_(PAYLOAD, TEMPERATURE_COMMAND_VALUE_POS, temperature);
}

void MillPanelHeaterGen2::send_status_request_() {
  // The heater answers every long command with a status frame. While it is on, repeat its target:
  // any other command makes a heater that is on run its element until it receives a target.
  // In manual mode only the target goes out too: 0x52 is a WiFi light command, and those switch the
  // heater's WiFi back on.
  const bool target_known = std::isfinite(this->target_temperature) &&
                            this->target_temperature >= MIN_TARGET_TEMPERATURE &&
                            this->target_temperature <= MAX_TARGET_TEMPERATURE;
  if ((this->mode == climate::CLIMATE_MODE_HEAT || this->manual_mode_) && target_known) {
    this->send_temperature_command_(static_cast<uint8_t>(roundf(this->target_temperature)));
    return;
  }
  if (this->manual_mode_) {
    return;
  }
  // Otherwise the command for the heater's WiFi light, repeating the light state the component
  // shows: "connected" unless wifi_light says otherwise. The reply decides what follows.
  this->target_followup_pending_ = true;
  static constexpr std::array<uint8_t, COMMAND_PAYLOAD_SIZE> PAYLOAD{
      0x00, 0x10, 0x01, 0x00, 0x52, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
  };
  const bool connected = !this->wifi_light_ || !this->wifi_light_shown_valid_ || this->wifi_light_shown_connected_;
  this->send_command_(PAYLOAD, STATUS_REQUEST_VALUE_POS, connected ? 0x01 : 0x00);
}

bool MillPanelHeaterGen2::wifi_light_connected_() const {
#ifdef USE_NETWORK
  return network::is_connected() && remote_is_connected();
#else
  return false;
#endif
}

void MillPanelHeaterGen2::update_wifi_light_() {
  if (this->wifi_light_steps_ == nullptr) {
    if (this->manual_mode_) {
      // A light sequence would switch the heater's WiFi back on.
      return;
    }
    const bool connected = this->wifi_light_connected_();
    if (this->wifi_light_shown_valid_ && connected == this->wifi_light_shown_connected_) {
      return;
    }
    ESP_LOGD(TAG, "WiFi light: %s", connected ? "connected" : "not connected");
    this->wifi_light_shown_valid_ = true;
    this->wifi_light_shown_connected_ = connected;
    this->wifi_light_steps_ = connected ? WIFI_LIGHT_CONNECTED : WIFI_LIGHT_NOT_CONNECTED;
    this->wifi_light_step_count_ = connected ? std::size(WIFI_LIGHT_CONNECTED) : std::size(WIFI_LIGHT_NOT_CONNECTED);
    this->wifi_light_step_index_ = 0;
  }

  const WifiLightStep &step = this->wifi_light_steps_[this->wifi_light_step_index_++];
  if (step.is_short) {
    this->send_short_command_(step.command);
  } else {
    std::array<uint8_t, COMMAND_PAYLOAD_SIZE> payload{
        0x00, 0x10, 0x01, 0x00, step.command, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    };
    this->send_command_(payload, STATUS_REQUEST_VALUE_POS, step.value);
  }

  if (this->wifi_light_step_index_ >= this->wifi_light_step_count_) {
    if (this->wifi_light_steps_ == WIFI_LIGHT_CONNECTED) {
      this->wifi_light_connected_played_ = true;
      this->wifi_light_connected_played_time_ = millis();
    }
    this->wifi_light_steps_ = nullptr;
    // What follows depends on whether the heater is on; let its next status frame decide, since the
    // component may not have heard from it yet.
    this->target_followup_pending_ = true;
  }
}

void MillPanelHeaterGen2::send_short_command_(uint8_t command) {
  // 5A 00 0A 01 00 <command> <check word> <checksum> 5B; the check word is fixed per command.
  std::array<uint8_t, 10> frame{START_MARKER, 0x00, 0x0A, 0x01, 0x00, command, 0x00, 0x00, 0x00, END_MARKER};
  frame[6] = static_cast<uint8_t>(0xF0 | (command - 0x02));
  frame[7] = static_cast<uint8_t>(((command - 0x02) << 4) | 0x0F);
  frame[8] = checksum(frame.data() + 1, 7);
  char hex_buffer[format_hex_pretty_size(frame.size())];
  ESP_LOGD(TAG, "TX frame: bytes=%s, length=%u",
           format_hex_pretty_to(hex_buffer, frame.data(), frame.size(), '.'), static_cast<unsigned>(frame.size()));
  this->write_array(frame);
  this->last_command_time_ = millis();
}

void MillPanelHeaterGen2::send_command_(std::array<uint8_t, COMMAND_PAYLOAD_SIZE> payload, size_t value_position,
                                        uint8_t value) {
  ESP_LOGV(TAG, "Sending serial command");
  payload[value_position] = value;

  std::array<uint8_t, COMMAND_PAYLOAD_SIZE + 3> frame{};
  frame[0] = START_MARKER;
  for (size_t i = 0; i < payload.size(); i++) {
    frame[i + 1] = payload[i];
  }
  frame[COMMAND_PAYLOAD_SIZE + 1] = checksum(payload.data(), payload.size());
  frame[COMMAND_PAYLOAD_SIZE + 2] = END_MARKER;
  char hex_buffer[format_hex_pretty_size(frame.size())];
  ESP_LOGD(TAG, "TX frame: bytes=%s, length=%u",
           format_hex_pretty_to(hex_buffer, frame.data(), frame.size(), '.'), static_cast<unsigned>(frame.size()));
  this->write_array(frame);
  this->last_command_time_ = millis();
}

uint8_t MillPanelHeaterGen2::checksum(const uint8_t *data, size_t length) {
  uint8_t checksum = 0;
  for (size_t i = 0; i < length; i++) {
    checksum += data[i];
  }
  return checksum;
}

}  // namespace esphome::mill_panelheater_gen2
