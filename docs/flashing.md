# Flashing a release bundle

**Experimental firmware:** use only after reading the [wiring warnings](../README.md#wiring--read-before-connecting).
Disconnect the adapter from the AC during flashing. The development board's native
USB port is not the AC's USB-shaped UART connector.

## Choose and verify

1. Select `ckl-haier-zigbee-VERSION-TARGET.zip` for the **actual chip** on your board:
   `esp32c5`, `esp32c6`, `esp32h2`, `esp32h21`, `esp32h4` or `esp32s31`.
   **H21, H4 and S31 are preview targets**; check the exact board and silicon
   revision, not just the product name. The H21 default selects MP silicon, not beta.
   Do not force an image onto a different target. The default partition map needs
   at least 2 MB flash. No other ESP32 variants are supported with the pinned SDK.
   The default C5 build requires silicon revision **v1.0–v1.99**
   (C6/H21/H4/S31: **v0.0–v0.99**, H2: **v0.0–v1.99**). Let esptool check
   compatibility; never bypass its target/revision checks with `--force`.
2. Download the matching `.zip.sha256` file alongside the archive and verify it:

   ```sh
   # macOS (Linux: sha256sum -c instead)
   shasum -a 256 -c ckl-haier-zigbee-VERSION-esp32c5.zip.sha256
   ```

3. Extract into a new directory, open a terminal **in that directory**, and verify
   the contents with `shasum -a 256 -c SHA256SUMS` (Linux: `sha256sum -c SHA256SUMS`).
   Checksums detect corruption; obtain the archive and checksum from a trusted source.

## Flash

Use the ESP-IDF **6.1** Python environment, which includes a compatible esptool.
Alternatively, create a Python virtual environment and install `esptool==5.4.0`.
Close minicom/serial monitors first. Connect only the board's native USB port.

From the extracted bundle directory (replace the chip and serial port):

```sh
python -m esptool --chip esp32c5 --port /dev/cu.usbmodemXXXX --no-stub write-flash @flash_args
# Replace esp32c5 with the bundle's target; Linux ports are typically /dev/ttyACM0
```

`flash_args` contains the target-specific offsets and flash settings from ESP-IDF.
Do not combine files from different builds or flash the application binary at
address zero. No merged full-flash image is supplied: its padding could overwrite
NVS credentials and calibration data between firmware segments.

### Existing installations

With this project's unchanged partition layout, split-image flashing leaves NVS
and PHY data intact. **Do not use `erase_flash` / `erase-flash`** for routine updates.
This does not guarantee compatibility with partitions from another project or
future releases: compare `partitions.csv` and read the relevant migration notes.
An incompatible existing NVS layout may need an explicit, separately planned reset.
Never erase a paired adapter without planning to restore its configuration and
re-pair it. Older firmware may not understand newer saved configuration.

## Verify and configure

1. Open the console as described in the [README](../README.md#usb-console--minicom).
2. Run `version` and compare the firmware version, target and ELF SHA256 with the
   bundle. The ELF digest corresponds to `ckl_haier_zigbee.elf` in `SHA256SUMS`.
3. Run `config`. Fresh devices have UART GPIOs disabled; configure safe GPIOs and
   the correct protocol, then reboot before connecting to the AC.
4. Confirm `ac status` is reporting actual received state before sending controls.
5. Install the bundled `zigbee2mqtt/ckl-haier.mjs`, restart Zigbee2MQTT, enable
   permit-join and use `zigbee join`. Existing paired devices should rejoin without
   erasing their network. Reconfigure after updating firmware/converter features.

`manifest.json` records the source revision, dirty-source flag, ESP-IDF revision,
target and hashes. A `source_dirty: true` bundle is a local development build,
not a clean tagged release.
