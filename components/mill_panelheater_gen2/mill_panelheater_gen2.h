#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/climate/climate.h"
#include "esphome/components/sensor/sensor.h"
#include "esphome/components/select/select.h"
#include "esphome/components/uart/uart.h"
#include "esphome/core/component.h"

namespace esphome::mill_panelheater_gen2 {

enum RestoreMode : uint8_t {
  NO_RESTORE,
  RESTORE,
  ALWAYS_OFF,
  ALWAYS_ON,
};

class MillPanelHeaterGen2;

class RestoreModeSelect : public select::Select {
 public:
  void set_parent(MillPanelHeaterGen2 *parent) { this->parent_ = parent; }
  RestoreMode load();

 protected:
  void control(size_t index) override;

 private:
  MillPanelHeaterGen2 *parent_{nullptr};
  ESPPreferenceObject preference_;
};

class MillPanelHeaterGen2 : public climate::Climate, public Component, public uart::UARTDevice {
 public:
  void setup() override;
  void loop() override;
  void control(const climate::ClimateCall &call) override;
  void dump_config() override;

  void set_restore_mode(RestoreMode restore_mode) { this->restore_mode_ = restore_mode; }
  void set_restore_mode_select(RestoreModeSelect *restore_mode_select) { this->restore_mode_select_ = restore_mode_select; }
  void set_power_sensor(sensor::Sensor *power_sensor) { this->power_sensor_ = power_sensor; }
  void set_manual_mode_sensor(binary_sensor::BinarySensor *sensor) { this->manual_mode_sensor_ = sensor; }
  void set_rated_power(float rated_power) { this->rated_power_ = rated_power; }
  void set_status_request_interval(uint32_t interval) { this->status_request_interval_ = interval; }
  void set_wifi_light(bool wifi_light) { this->wifi_light_ = wifi_light; }

  // One step of a WiFi light sequence: a long command with a value, or a short command.
  struct WifiLightStep {
    bool is_short;
    uint8_t command;
    uint8_t value;
  };

 protected:
  climate::ClimateTraits traits() override;

  void send_power_command_(uint8_t mode_value);
  void send_temperature_command_(uint8_t temperature);
  void send_status_request_();
  void send_short_command_(uint8_t command);
  void update_wifi_light_();
  bool wifi_light_connected_() const;

 private:
  static constexpr size_t RECEIVE_BUFFER_SIZE = 16;
  static constexpr size_t COMMAND_PAYLOAD_SIZE = 13;

  void receive_byte_();
  void log_frame_(const char *message, uint8_t last_byte) const;
  void reset_receive_state_();
  void start_receive_frame_();
  void publish_power_state_();
  void set_manual_mode_(bool manual_mode);
  void reset_communication_timeout_();
  void send_command_(std::array<uint8_t, COMMAND_PAYLOAD_SIZE> payload, size_t value_position, uint8_t value);
  static uint8_t checksum(const uint8_t *data, size_t length);

  static constexpr size_t FRAME_LENGTH_POS = 1;
  static constexpr size_t COMMAND_TYPE_POS = 4;
  static constexpr size_t TARGET_TEMP_POS = 6;
  static constexpr size_t CURRENT_TEMP_POS = 7;
  static constexpr size_t MODE_POS = 9;
  static constexpr size_t ACTION_POS = 11;
  static constexpr size_t POWER_COMMAND_VALUE_POS = 5;
  static constexpr size_t TEMPERATURE_COMMAND_VALUE_POS = 7;
  static constexpr size_t STATUS_REQUEST_VALUE_POS = 5;

  static constexpr uint8_t START_MARKER = 0x5A;
  static constexpr uint8_t END_MARKER = 0x5B;
  static constexpr uint8_t STATUS_COMMAND_TYPE = 0xC9;
  // Oil heaters send 0xCB 0x00 when their WiFi mode changes: switched off with the WiFi button, or
  // switched on again by the button or by the "connected" WiFi light sequence.
  static constexpr uint8_t WIFI_MODE_CHANGED_COMMAND_TYPE = 0xCB;
  static constexpr size_t WIFI_MODE_CHANGED_VALUE_POS = 5;
  // A WiFi mode change this soon after a "connected" light sequence is that sequence switching WiFi on.
  static constexpr uint32_t WIFI_LIGHT_MODE_CHANGE_MS = 5000;
  static constexpr uint8_t MIN_TARGET_TEMPERATURE = 5;
  static constexpr uint8_t MAX_TARGET_TEMPERATURE = 35;
  static constexpr uint8_t PROTOCOL_MODE_OFF = 0x00;
  static constexpr uint8_t PROTOCOL_MODE_HEAT = 0x01;
  static constexpr uint8_t PROTOCOL_ACTION_IDLE = 0x00;
  static constexpr uint8_t PROTOCOL_ACTION_HEATING = 0x01;

  static constexpr size_t FRAME_OVERHEAD_SIZE = 2;
  static constexpr size_t MIN_FRAME_LENGTH = 4;
  static constexpr size_t STATUS_FRAME_LENGTH = 17;
  // Mill oil heaters (AB-H1500 WiFi) send an 18-byte status frame with a different layout: room
  // temperature in tenths of a degree (little-endian), then power level, busy flag, mode, action
  // and target.
  static constexpr size_t EXTENDED_STATUS_FRAME_LENGTH = 18;
  static constexpr size_t EXTENDED_CURRENT_TEMP_LOW_POS = 6;
  static constexpr size_t EXTENDED_CURRENT_TEMP_HIGH_POS = 7;
  static constexpr size_t EXTENDED_MODE_POS = 11;
  static constexpr size_t EXTENDED_ACTION_POS = 12;
  static constexpr size_t EXTENDED_TARGET_TEMP_POS = 13;
  // Byte 11 of an 18-byte status frame: set while WiFi is switched off at the heater (manual mode).
  static constexpr size_t EXTENDED_MANUAL_MODE_POS = 10;
  // Target reported by an 18-byte status frame after the heater's controller has reset.
  static constexpr uint8_t LOST_TARGET_TEMPERATURE = 0;
  static constexpr uint32_t RECEIVE_TIMEOUT_MS = 100;
  static constexpr uint32_t COMMUNICATION_TIMEOUT_MS = 150000;

  std::array<uint8_t, RECEIVE_BUFFER_SIZE> received_data_{};
  size_t received_length_{0};
  size_t expected_payload_length_{0};
  uint32_t last_receive_byte_time_{0};
  bool receive_in_progress_{false};
  bool new_data_{false};
  bool target_restore_sent_{false};
  uint32_t status_request_interval_{0};
  // The heater's controller resets if it receives frames while it starts up.
  static constexpr uint32_t STATUS_REQUEST_START_DELAY_MS = 5000;
  static constexpr uint32_t STATUS_REQUEST_COMMAND_GAP_MS = 1000;
  uint32_t last_command_time_{0};
  static constexpr uint32_t WIFI_LIGHT_STEP_MS = 250;
  bool wifi_light_{false};
  bool wifi_light_shown_valid_{false};
  bool wifi_light_shown_connected_{false};
  // Set after a 0x52 or a short light command: the next status frame decides what follows.
  bool target_followup_pending_{false};
  const WifiLightStep *wifi_light_steps_{nullptr};
  size_t wifi_light_step_count_{0};
  size_t wifi_light_step_index_{0};
  // Bytes left of a frame too long for the receive buffer, skipped unread.
  size_t skip_remaining_{0};

  sensor::Sensor *power_sensor_{nullptr};
  binary_sensor::BinarySensor *manual_mode_sensor_{nullptr};
  bool manual_mode_{false};
  bool wifi_light_connected_played_{false};
  uint32_t wifi_light_connected_played_time_{0};
  float rated_power_{0.0f};
  RestoreMode restore_mode_{NO_RESTORE};
  RestoreModeSelect *restore_mode_select_{nullptr};
  bool startup_command_pending_{false};
  bool startup_command_scheduled_{false};
  bool startup_command_in_flight_{false};
  uint8_t startup_command_attempts_{0};
  static constexpr uint8_t MAX_STARTUP_COMMAND_ATTEMPTS = 3;
  static constexpr uint32_t STARTUP_COMMAND_DELAY_MS = 500;
  static constexpr uint32_t STARTUP_COMMAND_SETTLE_MS = 1500;
  static constexpr uint32_t TEMPERATURE_COMMAND_DELAY_MS = 300;
  optional<climate::ClimateMode> startup_mode_;
  optional<float> startup_target_temperature_;
};

}  // namespace esphome::mill_panelheater_gen2
