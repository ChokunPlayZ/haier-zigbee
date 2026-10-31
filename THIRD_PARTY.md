# Upstream references

- `components/haier_protocol/upstream/`: unmodified `src/` and MIT license from
  [paveldn/HaierProtocol](https://github.com/paveldn/HaierProtocol), commit
  `d3334a1be24da142dd7fb68c6d2abfd628bfaded`.
- UART initialization, packet fields, and command mappings follow
  [paveldn/haier-esphome](https://github.com/paveldn/haier-esphome), commit
  `d747bed1d070503c203b21a384480444df2b8b85`. No ESPHome runtime is used.
  This includes preset, airflow, cleaning, extended telemetry, alarm descriptions,
  and single-parameter command mappings. See `docs/parity.md` for deliberate
  behavioral differences, a corrected defrost-temperature field mapping, and the
  Eco control based on the documented hOn `energy_saving_status` field.
- Espressif `esp-zigbee-lib` 2.0.5 is fetched by the ESP-IDF Component Manager;
  its own license terms apply. This project uses the native 2.x API, not the
  legacy 1.x compatibility layer.
