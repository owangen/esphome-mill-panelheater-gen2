#include "common.h"

#include <cmath>
#include <new>

#include "esphome/core/application.h"
#include "esphome/core/hal.h"

namespace esphome::mill_panelheater_gen2::testing {

class MillPanelHeaterGen2TestEnvironment final : public ::testing::Environment {
 public:
  void SetUp() override { new (&App) Application(); }
  void TearDown() override { App.~Application(); }
};

[[maybe_unused]] const auto *const TEST_ENVIRONMENT =
    ::testing::AddGlobalTestEnvironment(new MillPanelHeaterGen2TestEnvironment());

TEST(MillPanelHeaterGen2Test, InitialClimateStateIsUnknownUntilFirstStatusFrame) {
  TestableMillPanelHeaterGen2 heater;

  EXPECT_TRUE(std::isnan(heater.target_temperature));
  EXPECT_TRUE(std::isnan(heater.current_temperature));
  EXPECT_EQ(heater.mode, climate::CLIMATE_MODE_OFF);
  EXPECT_EQ(heater.action, climate::CLIMATE_ACTION_OFF);
}

TEST(MillPanelHeaterGen2Test, NoRestoreDoesNotSendCommandsOnSetup) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);

  heater.setup();

  EXPECT_TRUE(uart.tx.empty());
}

TEST(MillPanelHeaterGen2Test, AlwaysOffWaitsForFirstValidStatusFrame) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.set_restore_mode(ALWAYS_OFF);

  heater.setup();
  EXPECT_TRUE(uart.tx.empty());

  uart.rx = {
      0x5A, 0x00, 0x11, 0x00, 0x00, 0xC9, 0x00, 0x05, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0xF4, 0x5B,
  };
  while (uart.available() != 0) {
    heater.loop();
  }

  const std::vector<uint8_t> expected{
      0x5A, 0x00, 0x10, 0x06, 0x00, 0x47, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5D, 0x5B,
  };
  EXPECT_EQ(uart.tx, expected);
}

TEST(MillPanelHeaterGen2Test, AlwaysOnWaitsForFirstValidStatusFrame) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.set_restore_mode(ALWAYS_ON);

  heater.setup();
  EXPECT_TRUE(uart.tx.empty());

  uart.rx = {
      0x5A, 0x00, 0x11, 0x00, 0x00, 0xC9, 0x00, 0x05, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0xF4, 0x5B,
  };
  while (uart.available() != 0) {
    heater.loop();
  }

  const std::vector<uint8_t> expected{
      0x5A, 0x00, 0x10, 0x06, 0x00, 0x47, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5E, 0x5B,
  };
  EXPECT_EQ(uart.tx, expected);
}

TEST(MillPanelHeaterGen2Test, SendsPowerOnFrame) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);

  heater.send_power_command(0x01);

  const std::vector<uint8_t> expected{
      0x5A, 0x00, 0x10, 0x06, 0x00, 0x47, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5E, 0x5B,
  };
  EXPECT_EQ(uart.tx, expected);
}

TEST(MillPanelHeaterGen2Test, SendsTemperatureSixDegreeFrame) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);

  heater.send_temperature_command(0x06);

  const std::vector<uint8_t> expected{
      0x5A, 0x00, 0x10, 0x22, 0x00, 0x46, 0x01, 0x00, 0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7F, 0x5B,
  };
  EXPECT_EQ(uart.tx, expected);
}

TEST(MillPanelHeaterGen2Test, TemperatureControlWaitsForStatusConfirmation) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.target_temperature = 10.0f;
  heater.current_temperature = 21.0f;
  heater.mode = climate::CLIMATE_MODE_HEAT;
  heater.action = climate::CLIMATE_ACTION_IDLE;

  auto call = heater.make_call();
  call.set_target_temperature(11.0f);
  heater.control(call);

  const std::vector<uint8_t> expected{
      0x5A, 0x00, 0x10, 0x22, 0x00, 0x46, 0x01, 0x00, 0x0B, 0x00, 0x00, 0x00, 0x00, 0x00, 0x84, 0x5B,
  };
  EXPECT_EQ(uart.tx, expected);
  EXPECT_FLOAT_EQ(heater.target_temperature, 10.0f);
  EXPECT_FLOAT_EQ(heater.current_temperature, 21.0f);
  EXPECT_EQ(heater.mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(heater.action, climate::CLIMATE_ACTION_IDLE);
}

TEST(MillPanelHeaterGen2Test, TemperatureControlAcceptsSupportedRangeEndpoints) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);

  auto minimum_call = heater.make_call();
  minimum_call.set_target_temperature(5.0f);
  heater.control(minimum_call);

  auto maximum_call = heater.make_call();
  maximum_call.set_target_temperature(35.0f);
  heater.control(maximum_call);

  const std::vector<uint8_t> expected{
      0x5A, 0x00, 0x10, 0x22, 0x00, 0x46, 0x01, 0x00, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x7E, 0x5B,
      0x5A, 0x00, 0x10, 0x22, 0x00, 0x46, 0x01, 0x00, 0x23, 0x00, 0x00, 0x00, 0x00, 0x00, 0x9C, 0x5B,
  };
  EXPECT_EQ(uart.tx, expected);
}

TEST(MillPanelHeaterGen2Test, TemperatureControlRoundsToWholeDegreeProtocolStep) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);

  auto call = heater.make_call();
  call.set_target_temperature(11.6f);
  heater.control(call);

  const std::vector<uint8_t> expected{
      0x5A, 0x00, 0x10, 0x22, 0x00, 0x46, 0x01, 0x00, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x85, 0x5B,
  };
  EXPECT_EQ(uart.tx, expected);
}

TEST(MillPanelHeaterGen2Test, TemperatureControlRejectsValuesOutsideSupportedRange) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);

  auto below_minimum_call = heater.make_call();
  below_minimum_call.set_target_temperature(4.0f);
  heater.control(below_minimum_call);

  auto above_maximum_call = heater.make_call();
  above_maximum_call.set_target_temperature(36.0f);
  heater.control(above_maximum_call);

  EXPECT_TRUE(uart.tx.empty());
}

TEST(MillPanelHeaterGen2Test, PowerOffControlWaitsForStatusConfirmation) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.target_temperature = 11.0f;
  heater.current_temperature = 21.0f;
  heater.mode = climate::CLIMATE_MODE_HEAT;
  heater.action = climate::CLIMATE_ACTION_IDLE;

  auto call = heater.make_call();
  call.set_mode(climate::CLIMATE_MODE_OFF);
  heater.control(call);

  const std::vector<uint8_t> expected{
      0x5A, 0x00, 0x10, 0x06, 0x00, 0x47, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5D, 0x5B,
  };
  EXPECT_EQ(uart.tx, expected);
  EXPECT_FLOAT_EQ(heater.target_temperature, 11.0f);
  EXPECT_FLOAT_EQ(heater.current_temperature, 21.0f);
  EXPECT_EQ(heater.mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(heater.action, climate::CLIMATE_ACTION_IDLE);
}

TEST(MillPanelHeaterGen2Test, PowerOnControlWaitsForStatusConfirmation) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.target_temperature = 11.0f;
  heater.current_temperature = 21.0f;
  heater.mode = climate::CLIMATE_MODE_OFF;
  heater.action = climate::CLIMATE_ACTION_OFF;

  auto call = heater.make_call();
  call.set_mode(climate::CLIMATE_MODE_HEAT);
  heater.control(call);

  const std::vector<uint8_t> expected{
      0x5A, 0x00, 0x10, 0x06, 0x00, 0x47, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5E, 0x5B,
  };
  EXPECT_EQ(uart.tx, expected);
  EXPECT_FLOAT_EQ(heater.target_temperature, 11.0f);
  EXPECT_FLOAT_EQ(heater.current_temperature, 21.0f);
  EXPECT_EQ(heater.mode, climate::CLIMATE_MODE_OFF);
  EXPECT_EQ(heater.action, climate::CLIMATE_ACTION_OFF);
}

TEST(MillPanelHeaterGen2Test, CombinedControlSendsModeBeforeTemperatureAndWaitsForStatusConfirmation) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.target_temperature = 11.0f;
  heater.current_temperature = 21.0f;
  heater.mode = climate::CLIMATE_MODE_OFF;
  heater.action = climate::CLIMATE_ACTION_OFF;

  auto call = heater.make_call();
  call.set_mode(climate::CLIMATE_MODE_HEAT);
  call.set_target_temperature(12.0f);
  heater.control(call);

  const std::vector<uint8_t> expected{
      0x5A, 0x00, 0x10, 0x06, 0x00, 0x47, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5E, 0x5B,
      0x5A, 0x00, 0x10, 0x22, 0x00, 0x46, 0x01, 0x00, 0x0C, 0x00, 0x00, 0x00, 0x00, 0x00, 0x85, 0x5B,
  };
  EXPECT_EQ(uart.tx, expected);
  EXPECT_FLOAT_EQ(heater.target_temperature, 11.0f);
  EXPECT_FLOAT_EQ(heater.current_temperature, 21.0f);
  EXPECT_EQ(heater.mode, climate::CLIMATE_MODE_OFF);
  EXPECT_EQ(heater.action, climate::CLIMATE_ACTION_OFF);
}

TEST(MillPanelHeaterGen2Test, UpdatesStateFromStatusFrame) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.target_temperature = 22.0f;
  uart.rx = {
      0x5A, 0x00, 0x11, 0x00, 0x00, 0xC9, 0x00, 0x05, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0xF4, 0x5B,
  };

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_FLOAT_EQ(heater.target_temperature, 5.0f);
  EXPECT_FLOAT_EQ(heater.current_temperature, 20.0f);
  EXPECT_EQ(heater.mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(heater.action, climate::CLIMATE_ACTION_IDLE);
}

TEST(MillPanelHeaterGen2Test, AcceptsZeroCurrentTemperature) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.current_temperature = 20.0f;
  uart.rx = {
      0x5A, 0x00, 0x11, 0x00, 0x00, 0xC9, 0x00, 0x05, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0xE0, 0x5B,
  };

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_FLOAT_EQ(heater.current_temperature, 0.0f);
}

TEST(MillPanelHeaterGen2Test, ParsesTenDegreeTargetAsData) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.target_temperature = 22.0f;
  uart.rx = {
      0x5A, 0x00, 0x11, 0x00, 0x00, 0xC9, 0x00, 0x0A, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0xF9, 0x5B,
  };

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_FLOAT_EQ(heater.target_temperature, 10.0f);
  EXPECT_FLOAT_EQ(heater.current_temperature, 20.0f);
  EXPECT_EQ(heater.mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(heater.action, climate::CLIMATE_ACTION_IDLE);
}

TEST(MillPanelHeaterGen2Test, AcceptsMaximumTargetTemperatureFromStatusFrame) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.target_temperature = 22.0f;
  uart.rx = {
      0x5A, 0x00, 0x11, 0x00, 0x00, 0xC9, 0x00, 0x23, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x12, 0x5B,
  };

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_FLOAT_EQ(heater.target_temperature, 35.0f);
  EXPECT_FLOAT_EQ(heater.current_temperature, 20.0f);
}

TEST(MillPanelHeaterGen2Test, RejectsTargetTemperatureOutsideSupportedRange) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.target_temperature = 22.0f;
  heater.current_temperature = 21.0f;
  uart.rx = {
      0x5A, 0x00, 0x11, 0x00, 0x00, 0xC9, 0x00, 0x04, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0xF3, 0x5B,
      0x5A, 0x00, 0x11, 0x00, 0x00, 0xC9, 0x00, 0x24, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x13, 0x5B,
  };

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_FLOAT_EQ(heater.target_temperature, 22.0f);
  EXPECT_FLOAT_EQ(heater.current_temperature, 21.0f);
}

TEST(MillPanelHeaterGen2Test, RejectsUnsupportedActionValue) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.target_temperature = 22.0f;
  heater.current_temperature = 21.0f;
  heater.mode = climate::CLIMATE_MODE_OFF;
  heater.action = climate::CLIMATE_ACTION_OFF;
  uart.rx = {
      0x5A, 0x00, 0x11, 0x00, 0x00, 0xC9, 0x00, 0x0A, 0x14, 0x00, 0x01, 0x00, 0x02, 0x00, 0x00, 0xFB, 0x5B,
  };

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_FLOAT_EQ(heater.target_temperature, 22.0f);
  EXPECT_FLOAT_EQ(heater.current_temperature, 21.0f);
  EXPECT_EQ(heater.mode, climate::CLIMATE_MODE_OFF);
  EXPECT_EQ(heater.action, climate::CLIMATE_ACTION_OFF);
}

TEST(MillPanelHeaterGen2Test, AcceptsHeatingActionValue) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.mode = climate::CLIMATE_MODE_OFF;
  heater.action = climate::CLIMATE_ACTION_OFF;
  uart.rx = {
      0x5A, 0x00, 0x11, 0x00, 0x00, 0xC9, 0x00, 0x0A, 0x14, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0xFA, 0x5B,
  };

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_EQ(heater.mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(heater.action, climate::CLIMATE_ACTION_HEATING);
}

TEST(MillPanelHeaterGen2Test, PublishesPowerForEveryStatusFrame) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  sensor::Sensor power_sensor;
  std::vector<float> published_power;
  heater.set_uart_parent(&uart);
  heater.set_power_sensor(&power_sensor);
  heater.set_rated_power(900.0f);
  power_sensor.add_on_state_callback([&published_power](float value) { published_power.push_back(value); });
  uart.rx = {
      0x5A, 0x00, 0x11, 0x00, 0x00, 0xC9, 0x00, 0x0A, 0x14, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0xFA, 0x5B,
      0x5A, 0x00, 0x11, 0x00, 0x00, 0xC9, 0x00, 0x0A, 0x14, 0x00, 0x01, 0x00, 0x01, 0x00, 0x00, 0xFA, 0x5B,
  };

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_THAT(published_power, ::testing::ElementsAre(900.0f, 900.0f));
}

TEST(MillPanelHeaterGen2Test, RejectsInvalidChecksum) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.target_temperature = 22.0f;
  heater.current_temperature = 21.0f;
  uart.rx = {
      0x5A, 0x00, 0x11, 0x00, 0x00, 0xC9, 0x00, 0x05, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0xF5, 0x5B,
  };

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_FLOAT_EQ(heater.target_temperature, 22.0f);
  EXPECT_FLOAT_EQ(heater.current_temperature, 21.0f);
}

TEST(MillPanelHeaterGen2Test, RejectsLineFeedAsFrameTerminator) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.target_temperature = 22.0f;
  heater.current_temperature = 21.0f;
  uart.rx = {
      0x5A, 0x00, 0x11, 0x00, 0x00, 0xC9, 0x00, 0x05, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0xF4, 0x0A,
  };

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_FLOAT_EQ(heater.target_temperature, 22.0f);
  EXPECT_FLOAT_EQ(heater.current_temperature, 21.0f);
}

TEST(MillPanelHeaterGen2Test, RecoversFromIncompleteWifiButtonSequence) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.target_temperature = 22.0f;
  heater.current_temperature = 21.0f;
  uart.rx = {0x5A, 0x00, 0x0A};

  while (uart.available() != 0) {
    heater.loop();
  }

  delay(101);  // NOLINT
  const std::vector<uint8_t> status_frame{
      0x5A, 0x00, 0x11, 0x00, 0x00, 0xC9, 0x00, 0x05, 0x14, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0xF4, 0x5B,
  };
  uart.rx.insert(uart.rx.end(), status_frame.begin(), status_frame.end());

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_FLOAT_EQ(heater.target_temperature, 5.0f);
  EXPECT_FLOAT_EQ(heater.current_temperature, 20.0f);
}

TEST(MillPanelHeaterGen2Test, KeepsOffModeAndActionConsistent) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.mode = climate::CLIMATE_MODE_HEAT;
  heater.action = climate::CLIMATE_ACTION_HEATING;
  uart.rx = {
      0x5A, 0x00, 0x11, 0x00, 0x00, 0xC9, 0x00, 0x05, 0x14, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xF3, 0x5B,
  };

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_EQ(heater.mode, climate::CLIMATE_MODE_OFF);
  EXPECT_EQ(heater.action, climate::CLIMATE_ACTION_OFF);
}

// Frames captured from a Mill AB-H1500 WiFi oil heater, which sends an 18-byte status frame.
TEST(MillPanelHeaterGen2Test, ParsesExtendedStatusFrameWhenOff) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.mode = climate::CLIMATE_MODE_HEAT;
  heater.action = climate::CLIMATE_ACTION_HEATING;
  uart.rx = {
      0x5A, 0x00, 0x12, 0x00, 0x00, 0xC9, 0x00, 0xBE, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x12, 0x00, 0xAD, 0x5B,
  };

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_FLOAT_EQ(heater.target_temperature, 18.0f);
  EXPECT_FLOAT_EQ(heater.current_temperature, 19.0f);
  EXPECT_EQ(heater.mode, climate::CLIMATE_MODE_OFF);
  EXPECT_EQ(heater.action, climate::CLIMATE_ACTION_OFF);
}

TEST(MillPanelHeaterGen2Test, ParsesExtendedStatusFrameWhenHeating) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  uart.rx = {
      0x5A, 0x00, 0x12, 0x00, 0x00, 0xC9, 0x00, 0xBE, 0x00, 0x00, 0x02, 0x00, 0x01, 0x01, 0x12, 0x00, 0xAF, 0x5B,
  };

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_FLOAT_EQ(heater.target_temperature, 18.0f);
  EXPECT_EQ(heater.mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_EQ(heater.action, climate::CLIMATE_ACTION_HEATING);
}

TEST(MillPanelHeaterGen2Test, ParsesExtendedCurrentTemperatureInTenths) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  // 0x0103 = 259 tenths: both temperature bytes are used.
  uart.rx = {
      0x5A, 0x00, 0x12, 0x00, 0x00, 0xC9, 0x00, 0x03, 0x01, 0x00, 0x02, 0x00, 0x01, 0x00, 0x16, 0x00, 0xF8, 0x5B,
  };

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_FLOAT_EQ(heater.current_temperature, 25.9f);
  EXPECT_FLOAT_EQ(heater.target_temperature, 22.0f);
  EXPECT_EQ(heater.action, climate::CLIMATE_ACTION_IDLE);
}

TEST(MillPanelHeaterGen2Test, RejectsExtendedStatusFrameWithInvalidChecksum) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.target_temperature = 21.0f;
  std::vector<uint8_t> status_frame{
      0x5A, 0x00, 0x12, 0x00, 0x00, 0xC9, 0x00, 0xBE, 0x00, 0x00, 0x02, 0x00, 0x01, 0x00, 0x12, 0x00, 0xAE, 0x5B,
  };
  status_frame[16] ^= 0x01;
  uart.rx = status_frame;

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_FLOAT_EQ(heater.target_temperature, 21.0f);
}

TEST(MillPanelHeaterGen2Test, PowerOnControlAlsoSendsCurrentTarget) {
  reset_application();
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.target_temperature = 18.0f;
  heater.mode = climate::CLIMATE_MODE_OFF;

  auto call = heater.make_call();
  call.set_mode(climate::CLIMATE_MODE_HEAT);
  heater.control(call);
  delay(301);  // NOLINT
  App.scheduler.call(millis());
  reset_application();

  const std::vector<uint8_t> expected{
      0x5A, 0x00, 0x10, 0x06, 0x00, 0x47, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5E, 0x5B,
      0x5A, 0x00, 0x10, 0x22, 0x00, 0x46, 0x01, 0x00, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x8B, 0x5B,
  };
  EXPECT_EQ(uart.tx, expected);
}

TEST(MillPanelHeaterGen2Test, DoesNotResendTargetWhileAlreadyOn) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.mode = climate::CLIMATE_MODE_HEAT;
  heater.action = climate::CLIMATE_ACTION_IDLE;
  uart.rx = {
      0x5A, 0x00, 0x12, 0x00, 0x00, 0xC9, 0x00, 0xBE, 0x00, 0x00, 0x02, 0x00, 0x01, 0x00, 0x12, 0x00, 0xAE, 0x5B,
  };

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_TRUE(uart.tx.empty());
}

TEST(MillPanelHeaterGen2Test, RestoresLostTargetOnceWhileOn) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.target_temperature = 21.0f;
  heater.mode = climate::CLIMATE_MODE_HEAT;
  heater.action = climate::CLIMATE_ACTION_IDLE;
  // Target 0: the heater's controller has reset.
  const std::vector<uint8_t> lost_target_frame{
      0x5A, 0x00, 0x12, 0x00, 0x00, 0xC9, 0x00, 0xBE, 0x00, 0x00, 0x02, 0x00, 0x01, 0x01, 0x00, 0x00, 0x9D, 0x5B,
  };
  uart.rx = lost_target_frame;
  uart.rx.insert(uart.rx.end(), lost_target_frame.begin(), lost_target_frame.end());

  while (uart.available() != 0) {
    heater.loop();
  }

  const std::vector<uint8_t> expected{
      0x5A, 0x00, 0x10, 0x22, 0x00, 0x46, 0x01, 0x00, 0x15, 0x00, 0x00, 0x00, 0x00, 0x00, 0x8E, 0x5B,
  };
  EXPECT_EQ(uart.tx, expected);
  EXPECT_FLOAT_EQ(heater.target_temperature, 21.0f);
}

TEST(MillPanelHeaterGen2Test, DoesNotRestoreLostTargetWhileOff) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.target_temperature = 21.0f;
  heater.mode = climate::CLIMATE_MODE_OFF;
  heater.action = climate::CLIMATE_ACTION_OFF;
  uart.rx = {
      0x5A, 0x00, 0x12, 0x00, 0x00, 0xC9, 0x00, 0xBE, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x9B, 0x5B,
  };

  while (uart.available() != 0) {
    heater.loop();
  }
  EXPECT_TRUE(uart.tx.empty());
  EXPECT_FLOAT_EQ(heater.target_temperature, 21.0f);

}

// Plays one whole WiFi light sequence and forgets what it sent.
static void play_wifi_light_sequence(TestableMillPanelHeaterGen2 &heater, MockUARTComponent &uart) {
  for (int step = 0; step < 4; step++) {
    heater.update_wifi_light();
  }
  uart.tx.clear();
}

static void feed(TestableMillPanelHeaterGen2 &heater, MockUARTComponent &uart, const std::vector<uint8_t> &frame) {
  uart.rx = frame;
  uart.rx_position = 0;
  while (uart.available() != 0) {
    heater.loop();
  }
}

TEST(MillPanelHeaterGen2Test, SendsStatusRequestFrame) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);

  heater.send_status_request();

  const std::vector<uint8_t> expected{
      0x5A, 0x00, 0x10, 0x01, 0x00, 0x52, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x64, 0x5B,
  };
  EXPECT_EQ(uart.tx, expected);
}

TEST(MillPanelHeaterGen2Test, StatusRequestRepeatsTargetWhileOn) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.mode = climate::CLIMATE_MODE_HEAT;
  heater.target_temperature = 18.0f;

  heater.send_status_request();

  const std::vector<uint8_t> expected{0x5A, 0x00, 0x10, 0x22, 0x00, 0x46, 0x01, 0x00, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x8B, 0x5B};
  EXPECT_EQ(uart.tx, expected);
}

TEST(MillPanelHeaterGen2Test, SendsTargetAfterStatusRequestFindsHeaterOn) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.send_status_request();
  uart.tx.clear();

  // The component had not heard from the heater yet; the reply says it is on.
  feed(heater, uart, {0x5A, 0x00, 0x12, 0x00, 0x00, 0xC9, 0x00, 0xBE, 0x00, 0x00, 0x02, 0x00, 0x01, 0x00, 0x12, 0x00, 0xAE, 0x5B});

  const std::vector<uint8_t> expected{0x5A, 0x00, 0x10, 0x22, 0x00, 0x46, 0x01, 0x00, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x8B, 0x5B};
  EXPECT_EQ(uart.tx, expected);
}

TEST(MillPanelHeaterGen2Test, SendsShortWifiLightFrames) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);

  heater.send_short_command(0x02);
  heater.send_short_command(0x05);

  // Captured from the original WiFi module.
  const std::vector<uint8_t> expected{
      0x5A, 0x00, 0x0A, 0x01, 0x00, 0x02, 0xF0, 0x0F, 0x0C, 0x5B,
      0x5A, 0x00, 0x0A, 0x01, 0x00, 0x05, 0xF3, 0x3F, 0x42, 0x5B,
  };
  EXPECT_EQ(uart.tx, expected);
}

TEST(MillPanelHeaterGen2Test, SkipsOverlongFrameAndParsesTheNextOne) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  // A 133-byte frame, as the oil heater sends after the first short light command, with start
  // markers inside it; then a status frame.
  uart.rx = {
      0x5A, 0x00, 0x85, 0x01, 0x00, 0x07, 0x5A, 0x25, 0x4A, 0x6F, 0x94, 0xB9, 0xDE, 0x5A, 0x28, 0x4D, 0x72, 0x97, 0xBC, 0xE1, 0x5A, 0x2B, 0x50, 0x75, 0x9A, 0xBF, 0xE4, 0x5A, 0x2E, 0x53, 0x78, 0x9D, 0xC2, 0xE7, 0x5A, 0x31, 0x56, 0x7B, 0xA0, 0xC5, 0xEA, 0x5A, 0x34, 0x59, 0x7E, 0xA3, 0xC8, 0xED, 0x5A, 0x37, 0x5C, 0x81, 0xA6, 0xCB, 0xF0, 0x5A, 0x3A, 0x5F, 0x84, 0xA9, 0xCE, 0xF3, 0x5A, 0x3D, 0x62, 0x87, 0xAC, 0xD1, 0xF6, 0x5A, 0x40, 0x65, 0x8A, 0xAF, 0xD4, 0xF9, 0x5A, 0x43, 0x68, 0x8D, 0xB2, 0xD7, 0xFC, 0x5A, 0x46, 0x6B, 0x90, 0xB5, 0xDA, 0xFF, 0x5A, 0x49, 0x6E, 0x93, 0xB8, 0xDD, 0x02, 0x5A, 0x4C, 0x71, 0x96, 0xBB, 0xE0, 0x05, 0x5A, 0x4F, 0x74, 0x99, 0xBE, 0xE3, 0x08, 0x5A, 0x52, 0x77, 0x9C, 0xC1, 0xE6, 0x0B, 0x5A, 0x55, 0x7A, 0x9F, 0xC4, 0xE9, 0x0E, 0x5A, 0x58, 0x7D, 0xA2, 0xC7, 0xEC, 0x11, 0x5A,
      0x5A, 0x00, 0x12, 0x00, 0x00, 0xC9, 0x00, 0xBE, 0x00, 0x00, 0x02, 0x00, 0x01, 0x00, 0x12, 0x00, 0xAE, 0x5B,
  };

  while (uart.available() != 0) {
    heater.loop();
  }

  EXPECT_FLOAT_EQ(heater.target_temperature, 18.0f);
  EXPECT_FLOAT_EQ(heater.current_temperature, 19.0f);
  EXPECT_EQ(heater.mode, climate::CLIMATE_MODE_HEAT);
}

TEST(MillPanelHeaterGen2Test, SendsTargetAfterWifiLightSequenceWhenOn) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.set_wifi_light(true);
  play_wifi_light_sequence(heater, uart);

  // The component had not heard from the heater yet; the status after the sequence says it is on.
  feed(heater, uart, {0x5A, 0x00, 0x12, 0x00, 0x00, 0xC9, 0x00, 0xBE, 0x00, 0x00, 0x02, 0x00, 0x01, 0x01, 0x12, 0x00, 0xAF, 0x5B});

  const std::vector<uint8_t> expected{0x5A, 0x00, 0x10, 0x22, 0x00, 0x46, 0x01, 0x00, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x8B, 0x5B};
  EXPECT_EQ(uart.tx, expected);

  // Only once per sequence.
  uart.tx.clear();
  feed(heater, uart, {0x5A, 0x00, 0x12, 0x00, 0x00, 0xC9, 0x00, 0xBE, 0x00, 0x00, 0x02, 0x00, 0x01, 0x00, 0x12, 0x00, 0xAE, 0x5B});
  EXPECT_TRUE(uart.tx.empty());
}

TEST(MillPanelHeaterGen2Test, SwitchesOffHeaterLeftOnWithoutTargetAfterWifiLightSequence) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.set_wifi_light(true);
  play_wifi_light_sequence(heater, uart);

  // On with target 0 after a power cut, and the component has no target either.
  feed(heater, uart, {0x5A, 0x00, 0x12, 0x00, 0x00, 0xC9, 0x00, 0xBE, 0x00, 0x00, 0x02, 0x00, 0x01, 0x01, 0x00, 0x00, 0x9D, 0x5B});

  const std::vector<uint8_t> expected{
      0x5A, 0x00, 0x10, 0x06, 0x00, 0x47, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x5D, 0x5B,
  };
  EXPECT_EQ(uart.tx, expected);
}

TEST(MillPanelHeaterGen2Test, SendsNothingAfterWifiLightSequenceWhenOff) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.set_wifi_light(true);
  play_wifi_light_sequence(heater, uart);

  feed(heater, uart, {0x5A, 0x00, 0x12, 0x00, 0x00, 0xC9, 0x00, 0xBE, 0x00, 0x00, 0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x9B, 0x5B});

  EXPECT_TRUE(uart.tx.empty());
}

TEST(MillPanelHeaterGen2Test, ReportsManualMode) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  binary_sensor::BinarySensor manual_mode;
  heater.set_uart_parent(&uart);
  heater.set_manual_mode_sensor(&manual_mode);

  // WiFi switched off at the heater, captured from an AB-H1500 WiFi.
  feed(heater, uart, {0x5A, 0x00, 0x10, 0x04, 0x00, 0xCB, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xDF, 0x5B});
  EXPECT_TRUE(manual_mode.state);

  // Status frames sent in manual mode carry the manual mode flag in byte 11.
  feed(heater, uart,
       {0x5A, 0x00, 0x12, 0x00, 0x00, 0xC9, 0x00, 0xA0, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x12, 0x00, 0x90, 0x5B});
  EXPECT_EQ(heater.mode, climate::CLIMATE_MODE_HEAT);
  EXPECT_TRUE(manual_mode.state);

  // Switched back on: the flag is cleared.
  feed(heater, uart,
       {0x5A, 0x00, 0x12, 0x00, 0x00, 0xC9, 0x00, 0xAA, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x12, 0x00, 0x99, 0x5B});
  EXPECT_FALSE(manual_mode.state);
}

TEST(MillPanelHeaterGen2Test, WifiModeChangeAfterNotConnectedLightIsManualMode) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  binary_sensor::BinarySensor manual_mode;
  heater.set_uart_parent(&uart);
  heater.set_manual_mode_sensor(&manual_mode);
  heater.set_wifi_light(true);
  // Without a network the test plays the "not connected" sequence; that one does not switch WiFi on.
  play_wifi_light_sequence(heater, uart);

  feed(heater, uart, {0x5A, 0x00, 0x10, 0x08, 0x00, 0xCB, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xE3, 0x5B});
  EXPECT_TRUE(manual_mode.state);
}

TEST(MillPanelHeaterGen2Test, SendsNoWifiLightCommandsInManualMode) {
  MockUARTComponent uart;
  TestableMillPanelHeaterGen2 heater;
  heater.set_uart_parent(&uart);
  heater.set_wifi_light(true);
  feed(heater, uart, {0x5A, 0x00, 0x10, 0x04, 0x00, 0xCB, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xDF, 0x5B});

  heater.update_wifi_light();
  heater.send_status_request();
  EXPECT_TRUE(uart.tx.empty());

  // With a known target, the request repeats it, even while the heater is off.
  heater.target_temperature = 18.0f;
  heater.send_status_request();
  const std::vector<uint8_t> expected{
      0x5A, 0x00, 0x10, 0x22, 0x00, 0x46, 0x01, 0x00, 0x12, 0x00, 0x00, 0x00, 0x00, 0x00, 0x8B, 0x5B,
  };
  EXPECT_EQ(uart.tx, expected);
}

}  // namespace esphome::mill_panelheater_gen2::testing
