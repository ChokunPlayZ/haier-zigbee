# Changelog

## 0.1.2 — experimental pre-release

- Added single-file factory images and SHA-256 checksums for all six MCU targets.
  Flash the matching factory image at `0x0` on a blank module.
- Matched the firmware version to the release tag and added a diagnostic that
  prints the expected and actual tags when they differ.

## 0.1.0 — experimental pre-release

First release candidate for bench testing, not a hardware-qualified production release.

### Included

- Native ESP-IDF 6.1 firmware for ESP32-C5, ESP32-C6 and ESP32-H2, with a USB console,
  persistent configuration and explicit Zigbee joining as a mains-powered router.
- Isolated CMake build profiles for all six native Zigbee targets, including
  ESP32-H21, ESP32-H4 and ESP32-S31 as preview hardware. Existing IDF 5.5.4 build
  directories are retained separately.
- hOn and SmartAir2 UART transports, confirmed-state climate controls, capability
  restrictions, diagnostics and safe offline/monitor-only behavior.
- Standard thermostat/fan clusters and a private cluster for supported Haier features.
- Zigbee2MQTT converter with basic/full profiles, independent swing axes, Eco,
  optional climate entities and whole-degree/HomeKit setpoint rounding.
- Bidirectional single-target thermostat validation, including setpoint decreases.
- Sanitized host tests, locked converter tests and six-target CI builds.
- Target-specific firmware bundles with split images, debug ELF, converter,
  documentation, third-party notices, a build manifest and SHA-256 checksums.
- Automatic GitHub release attachments for all six MCU profiles, with app-only
  update images, checksums, a download table and configuration-preserving web/CLI
  flashing instructions. Reruns retain hand-written release notes.

### Limitations

- Builds and host/mock tests do not establish electrical, UART or coordinator
  compatibility. No hardware qualification is claimed for any target.
- UART GPIOs are disabled by default. Verify the exact AC pinout and voltage;
  the AC's USB-shaped connector is **not USB**.
- OTA updates are not implemented. Flash via native USB Serial/JTAG.
- Features depend on the appliance protocol, layout and control method.
- ZHA requires a quirk for private-cluster features; Zigbee2MQTT needs the bundled
  external converter. Coordinator discovery/reporting still needs bench testing.

See [the release checklist](docs/releasing.md) before publishing.
