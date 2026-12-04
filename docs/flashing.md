# Flashing and updating release firmware

**Experimental firmware:** use only after reading the [wiring warnings](../README.md#wiring--read-before-connecting).
Disconnect the adapter from the AC during flashing. The development board's native
USB port is not the AC's USB-shaped UART connector.

For a first installation, follow the [complete setup walkthrough](getting-started.md)
for flashing, UART configuration, Zigbee2MQTT pairing, AC wiring and control checks.
This page also covers preserving an existing installation during updates.

## Choose and verify

1. Use the release's download table to select firmware for the **actual chip** on your board:
   `esp32c5`, `esp32c6`, `esp32h2`, `esp32h21`, `esp32h4` or `esp32s31`.
   **H21, H4 and S31 are preview targets**; check the exact board and silicon
   revision, not just the product name. The H21 default selects MP silicon, not beta.
   Do not force an image onto a different target. The default partition map needs
   at least 2 MB flash. No other ESP32 variants are supported with the pinned SDK.
   The default C5 build requires silicon revision **v1.0–v1.99**
   (C6/H21/H4/S31: **v0.0–v0.99**, H2: **v0.0–v1.99**). Let esptool check
   compatibility; never bypass its target/revision checks with `--force`.
2. Choose the file for your installation:
   - **Blank module:** `ckl-haier-zigbee-VERSION-TARGET-factory.bin` at **`0x0`**.
   - **App-only update with the same partition map:**
     `ckl-haier-zigbee-VERSION-TARGET-app.bin` at **`0x20000`**.
   - **Split-image install or refresh:** `ckl-haier-zigbee-VERSION-TARGET.zip`.
     The bundle also contains the Zigbee2MQTT converter.

   Download the matching `.sha256` file and verify it. For example:

   ```sh
   # macOS (Linux: sha256sum -c instead)
   shasum -a 256 -c ckl-haier-zigbee-VERSION-esp32c5-factory.bin.sha256
   ```

3. If using a bundle, extract into a new directory, open a terminal **in that
   directory**, and verify the contents with `shasum -a 256 -c SHA256SUMS`
   (Linux: `sha256sum -c SHA256SUMS`).
   Checksums detect corruption; obtain the archive and checksum from a trusted source.

## Flash a blank module

The factory image combines the bootloader, partition table and app at the offsets
for your MCU. Flash it as a **single file at `0x0`** on every supported target.
Its padding overwrites the NVS and PHY regions, including saved configuration and
Zigbee pairing when present. Use the app-only or split-image instructions below
for an existing installation whose settings you want to keep.

In the [web flash tool](https://t.ckl.moe/esp-flasher), connect to the board,
confirm the detected MCU, and add the factory image at **`0x0`**. Under
**Flash Options**, keep the default flash mode and frequency and leave
**Erase entire flash before writing** unchecked. If your release predates factory
images, use the [split-image instructions](#flash-with-esptool).

## Update without losing configuration (web flash tool)

This applies only to an existing installation of **this project with the same
partition map**, not firmware from another project. Compare the old and new
`partitions.csv` and read migration notes first. Updates do not restore appliance
power/climate state; the settings preserved here are the adapter's saved config
and network credentials.

1. In the USB console, record `version`, `config` and `zigbee status`. Consider a
   [backup](#optional-backup-before-updating) before changing a working adapter.
2. Close serial monitors and connect only the board's native USB port, with the
   adapter disconnected from the AC.
3. Open **[ESP32/8266 Flash Tool](https://t.ckl.moe/esp-flasher)** in desktop
   Chrome or Edge with Web Serial support and connect to your board. Confirm the
   detected chip is the exact MCU used by your downloaded image.
4. Select **only** `ckl-haier-zigbee-VERSION-TARGET-app.bin` and set **Offset** to
   **`0x20000`**, not the tool's default `0x0000`. Open **Flash Options** and leave
   **Erase entire flash before writing** **unchecked**. Do **not** click
   **Erase Flash**. Keep the existing flash mode/frequency for an app-only update.
5. Flash, reboot, and check `version`, `config` and `zigbee status`. With the same
   partition map this writes only the application partition, preserving NVS/PHY,
   model, UART/protocol settings and Zigbee pairing. No re-pairing or reset is
   needed for a routine update.

Browser/esptool-js support can lag behind preview silicon. If the tool cannot
connect to or correctly detect your chip/revision, use the pinned CLI below;
do not force another target. If a release requires new bootloader firmware,
follow its migration notes and use the matching split-image bundle instead.

## Flash with esptool

Use the ESP-IDF **6.1** Python environment, which includes a compatible esptool.
Alternatively, create a Python virtual environment and install `esptool==5.4.0`.
Close minicom/serial monitors first. Connect only the board's native USB port.

For a **blank module** (replace the chip, serial port and filename):

```sh
python -m esptool --chip esp32c5 --port /dev/cu.usbmodemXXXX --no-stub write-flash 0x0 ckl-haier-zigbee-VERSION-esp32c5-factory.bin
```

For an **app-only update** (replace the chip, serial port and filename):

```sh
python -m esptool --chip esp32c5 --port /dev/cu.usbmodemXXXX --no-stub write-flash 0x20000 ckl-haier-zigbee-VERSION-esp32c5-app.bin
```

For a **split-image install or refresh**, run from the extracted bundle directory
(replace the chip and serial port):

```sh
python -m esptool --chip esp32c5 --port /dev/cu.usbmodemXXXX --no-stub write-flash @flash_args
# Replace esp32c5 with the bundle's target; Linux ports are typically /dev/ttyACM0
```

`flash_args` contains the target-specific offsets and flash settings from ESP-IDF.
In PowerShell, quote the last argument as `'@flash_args'`.
Do not combine files from different builds or flash the application binary at
address zero.

To flash the split bundle in the web flash tool, extract it and use
**Add Binary File** to supply these three files as separate rows. Keep full-chip
erase disabled; use the mode/frequency/size from the bundle's `flash_args` rather
than guessing board defaults. Use the CLI if the browser tool cannot apply them.

| MCU | `bootloader/bootloader.bin` | `partition_table/partition-table.bin` | `ckl_haier_zigbee.bin` |
| --- | --- | --- | --- |
| ESP32-C5 | `0x2000` | `0x8000` | `0x20000` |
| ESP32-C6 | `0x0` | `0x8000` | `0x20000` |
| ESP32-H2 | `0x0` | `0x8000` | `0x20000` |
| ESP32-H21 (preview) | `0x0` | `0x8000` | `0x20000` |
| ESP32-H4 (preview) | `0x2000` | `0x8000` | `0x20000` |
| ESP32-S31 (preview) | `0x2000` | `0x8000` | `0x20000` |

### Existing installations

With this project's unchanged partition layout, split-image flashing leaves NVS
and PHY data intact. **Do not use `erase_flash` / `erase-flash`** for routine updates.
This does not guarantee compatibility with partitions from another project or
future releases: compare `partitions.csv` and read the relevant migration notes.
An incompatible existing NVS layout may need an explicit, separately planned reset.
Never erase a paired adapter without planning to restore its configuration and
re-pair it. Older firmware may not understand newer saved configuration.

### Optional backup before updating

Using the same esptool environment and serial port, this reads the current 2 MB
layout without erasing or writing the device:

```sh
python -m esptool --chip esp32c5 --port /dev/cu.usbmodemXXXX --no-stub read-flash 0x0 0x200000 haier-backup.bin
```

Keep the backup private: it includes network credentials and is for **this same
device**, not for cloning adapters. If your installed partition map differs,
back up its actual flash size/layout instead. Do not restore a full-flash backup
as part of a normal update; recovery, encrypted flash and layout changes require
their own plan.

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
