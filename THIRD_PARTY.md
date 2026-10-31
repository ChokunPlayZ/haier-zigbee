# Upstream references

Original project code is covered by the top-level [MIT license](LICENSE). This
does not change any third-party license or grant rights to upstream reference
material. Release bundles preserve the notices described below.

- `components/haier_protocol/upstream/`: unmodified `src/` and MIT license from
  [paveldn/HaierProtocol](https://github.com/paveldn/HaierProtocol), commit
  `d3334a1be24da142dd7fb68c6d2abfd628bfaded`.
  Its MIT notice is also included at `licenses/HaierProtocol/LICENSE` in firmware bundles.
- UART initialization, packet fields, and command mappings follow
  [paveldn/haier-esphome](https://github.com/paveldn/haier-esphome), commit
  `d747bed1d070503c203b21a384480444df2b8b85`. No ESPHome runtime is used.
  This includes preset, airflow, cleaning, extended telemetry, alarm descriptions,
  and single-parameter command mappings. See `docs/parity.md` for deliberate
  behavioral differences, a corrected defrost-temperature field mapping, and the
  Eco control based on the documented hOn `energy_saving_status` field.
  The pinned reference tree has no standalone license file. Confirm the provenance
  and redistribution rights of any adapted code before publishing; protocol facts
  and attribution alone are not a license grant.
- Espressif `esp-zigbee-lib` 2.0.5 is fetched by the ESP-IDF Component Manager;
  its own license terms apply. This project uses the native 2.x API, not the
  legacy 1.x compatibility layer.
- ESP-IDF 6.1 includes Apache-2.0 code and components under other licenses.
  The bundle packager copies the SDK's root license and available license/notice
  files from selected ESP-IDF and managed component directories. Review applicable
  binary redistribution terms before publishing; the project MIT license does
  not supersede them.
- `zigbee-herdsman-converters` 26.115.1 and its transitive dependencies are used
  only by host-side converter tests, pinned by `tests/package-lock.json`. They are
  not bundled into the firmware or copied into release ZIPs; Zigbee2MQTT provides
  its own converter runtime.
