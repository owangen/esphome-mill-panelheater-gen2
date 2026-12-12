# ESPHome Mill Panel Heater Gen2

An external ESPHome component for Mill panel heaters that use the second-generation UART protocol.

This component was developed by reverse-engineering the serial traffic of a Mill Gen2 panel heater. The protocol is undocumented by the manufacturer, so compatibility with other models or firmware versions is not guaranteed.

## Installation

Add the repository as an external component in your ESPHome configuration:

```yaml
external_components:
  - source:
      type: git
      url: https://github.com/owangen/esphome-mill-panelheater-gen2
      ref: main
    components: [mill_panelheater_gen2]
```

Pin the `ref` to a release tag or commit when reproducible builds are important.

## UART requirements

The component requires a two-way UART connection and validates these settings:

- 9600 baud
- 8 data bits
- No parity
- 1 stop bit
- Both RX and TX connected

Example:

```yaml
uart:
  id: uart_bus
  tx_pin: GPIO17  # Change for your board
  rx_pin: GPIO16  # Change for your board
  baud_rate: 9600
  data_bits: 8
  parity: NONE
  stop_bits: 1
```

The GPIO pins and any required level shifting or isolation depend on the heater and ESP board. Verify the electrical interface before connecting anything.

## Minimal configuration

```yaml
external_components:
  - source:
      type: git
      url: https://github.com/owangen/esphome-mill-panelheater-gen2
      ref: main
    components: [mill_panelheater_gen2]

uart:
  id: uart_bus
  tx_pin: GPIO17
  rx_pin: GPIO16
  baud_rate: 9600
  data_bits: 8
  parity: NONE
  stop_bits: 1

climate:
  - platform: mill_panelheater_gen2
    name: Mill Panel Heater
    uart_id: uart_bus
```

The component creates a Home Assistant select entity named **Mill Panel Heater Restore Mode**. It defaults to `NO_RESTORE`, and the selected policy is stored on the ESP device.

For ESP8266 devices, ESPHome stores preferences in RTC memory by default, which is cleared when power is lost. To make both the selected restore policy and the climate state survive a power outage, enable flash-backed preferences:

```yaml
esp8266:
  board: d1_mini  # Use the board configured for your device
  restore_from_flash: true
```

Add `restore_from_flash: true` to the existing `esp8266:` block; do not add a second block. Flash-backed preferences have finite write endurance. This component forces a sync when the restore policy or climate mode/target is changed, so avoid automations that repeatedly send the same climate command at high frequency.

- `NO_RESTORE`: Do not send a startup command.
- `RESTORE`: Restore the last saved climate mode and target temperature, when available.
- `ALWAYS_OFF`: Send an off command after the first valid heater status frame.
- `ALWAYS_ON`: Send a heat-mode command after the first valid heater status frame; the heater retains its configured target temperature.

Startup commands wait until the heater has sent a valid status frame, so the UART link is known to be active. Climate commands are saved immediately as the desired state; the following UART status frames report the heater-confirmed state. This preserves a just-requested mode or temperature even if power is lost before the next heater update. If `RESTORE` has no saved climate state, no startup command is sent.

## Estimated power sensor

The heater protocol reports whether the heater is heating, but it does not provide a measured wattage. To expose an estimated power sensor, configure both `rated_power` and `power`:

```yaml
climate:
  - platform: mill_panelheater_gen2
    name: Mill Panel Heater
    uart_id: uart_bus
    rated_power: 900
    power:
      name: Mill Panel Heater Estimated Power
```

The sensor publishes `rated_power` while the reported action is heating and `0 W` while idle or off. It is an estimate, not an electrical measurement. Do not use it for protection, billing, or safety functions.

## Mill oil heaters

Mill oil heaters such as the AB-H1500 WiFi use the same commands but send an 18-byte status frame, which the component recognises by its length. They only send a status when something changes, so with a steady room temperature the communication timeout would trigger. Set `status_request_interval` to have the component ask for a status at that interval:

```yaml
climate:
  - platform: mill_panelheater_gen2
    name: Mill Oil Heater
    uart_id: uart_bus
    status_request_interval: 5s
    wifi_light: true
```

The first request goes out 5 seconds after boot, because the heater's controller resets when it receives frames while it is starting up. The heater answers every command with a status frame. While it is on, the request repeats its target: any other command makes a heater that is on run its element until it receives a target. Otherwise the request is the command for the heater's WiFi light (`0x52`); if the reply shows the heater on, its target follows. Panel heaters don't need this option.

Pressing the WiFi button once on the heater switches WiFi off: the heater then follows its own dial, ignores commands and only reports changes until the button is pressed again. It announces the change with a `0xCB 0x00` frame and sets byte 11 of its status frame while it lasts. The optional `manual_mode` binary sensor shows it. While it lasts, the component does not treat the heater's silence as a communication timeout and sends no WiFi light commands, because the "connected" light sequence switches the heater's WiFi back on. That sequence also plays after the ESP restarts, so a restart ends manual mode:

```yaml
    manual_mode:
      name: Mill Oil Heater Manual Mode
```

With the WiFi module replaced, the heater's WiFi light stays red. Set `wifi_light: true` to have the component drive it: connected while the network and Home Assistant (or another API client) are connected, not connected otherwise. It uses the light sequences of the original module.

## Supported features

- Climate modes: `OFF` and `HEAT`
- Target temperature control from 5 °C through 35 °C
- Current temperature reporting
- Heating/idle/off climate action reporting
- Power-on and power-off commands; a power-on command is always followed by a temperature command (see below)
- Estimated power sensor using a configured rated power
- Communication timeout warning when no valid status frame is received for 150 seconds

## Known limitations

- Temperatures are handled at one-degree protocol resolution. The 18-byte status frame carries the room temperature in tenths of a degree, but the AB-H1500 WiFi only reports whole degrees in it.
- The power sensor is estimated from the configured rated power; there is no real-time power measurement.
- The implementation supports the observed Gen2 protocol frames only. Other Mill models, hardware revisions, or firmware versions may use different frames.
- Commands are sent and the component waits for a status frame to confirm the resulting state.
- This is not a safety controller and does not provide a hardware disconnect or independent over-temperature protection.

## Reverse-engineering notes

The following observations are based on captured traffic and are not an official Mill protocol specification:

- Serial settings are 9600 8N1.
- Frames start with `0x5A` and end with `0x5B`.
- The declared frame length is carried in the frame and is used to delimit reception.
- Status frames use command type `0xC9` and are 17 bytes including framing.
- Mill oil heaters (seen on an AB-H1500 WiFi) send an 18-byte status frame instead, with a different layout: room temperature in tenths of a degree at bytes 7-8 (little-endian), power level at byte 10, mode at byte 12, action at byte 13 and target at byte 14 (counting the `0x5A` start byte as byte 0). The component tells the two apart by the declared length.
- Status data contains target temperature, current temperature, mode, and action fields.
- Power and temperature commands use observed payload types `0x06` and `0x22` respectively.
- The checksum is the 8-bit sum of the command/status payload bytes before the checksum field.

After a power-on command, the AB-H1500 WiFi runs its element regardless of the target until it receives a temperature command, even one that repeats the current target. The component therefore follows every power-on command with the target. Repeating an unchanged target is harmless on heaters that don't need it.

After a power cut, the AB-H1500 WiFi comes back in its previous state but reports target 0 until it receives a temperature command. The component keeps showing the last known target and sends it once while the heater is on.

The implementation rejects invalid lengths, unsupported status values, invalid checksums, and an incorrect frame terminator. The test suite documents the observed frames in executable form.

## Tests

The existing ESPHome tests are retained under `tests/components/mill_panelheater_gen2`. They cover command framing, status parsing, checksum and terminator validation, recovery from incomplete frames, temperature limits, state confirmation, and estimated-power updates. They are intended to run with ESPHome's native component test harness.

## Electrical safety warning

Mill panel heaters are mains-powered appliances. Do not connect an ESP GPIO, USB-UART adapter, or other low-voltage electronics to mains wiring or heater terminals. Only connect to a confirmed low-voltage serial interface using the correct voltage levels, isolation, and wiring for the specific heater. Disconnect mains power before opening the appliance. Installation and modification should be performed by a qualified electrician or suitably competent person. You are responsible for safe installation, damage prevention, and compliance with local electrical rules.

## License

This project is provided under the MIT License. See [LICENSE](LICENSE).
