# First installation: flashing to a working Zigbee AC

Follow these steps in order to install the firmware, configure the adapter, and
control your Haier AC through **Zigbee2MQTT**. Pairing is done on USB power before
connecting the AC. Home Assistant is optional. Shell examples use macOS/Linux
unless a Windows alternative is shown.

**This firmware is experimental.** These are setup and verification instructions,
not a claim that your board, AC or coordinator has been hardware-validated.
For an existing working installation, use the
[configuration-preserving update instructions](flashing.md#update-without-losing-configuration-web-flash-tool)
instead of starting over.

## 1. Gather the hardware and software

- A supported board with at least **2 MB flash**: ESP32-C5, ESP32-C6 or ESP32-H2.
  ESP32-H21, ESP32-H4 and ESP32-S31 are preview targets; check the exact silicon
  revision and [firmware compatibility notes](flashing.md#choose-and-verify).
- A USB **data** cable connected to the board's **native USB Serial/JTAG** port.
  If the board has two USB ports, check its schematic to identify the native port.
- A serial terminal such as minicom, and either desktop Chrome/Edge for web
  flashing or Python 3.10+ for CLI flashing.
- An existing Zigbee coordinator, MQTT broker and working Zigbee2MQTT installation.
  This adapter is a **router**, not the coordinator; do not select its USB port as
  Zigbee2MQTT's coordinator serial port.
- Your AC's confirmed module-port pinout, UART voltage and protocol (**hOn** or
  **SmartAir2**), plus your board's schematic and suitable UART wiring/level shifting.

Read the [wiring warnings](../README.md#wiring--read-before-connecting) first.
The AC's USB-shaped connector carries **UART, not USB**: never connect it to a
computer. Keep the adapter completely disconnected from the AC through step 7.

**Checkpoint:** you know the actual MCU, two safe GPIOs for ESP TX/RX, the AC
protocol, and how the adapter will be powered without connecting two 5 V supplies.
There is no universal GPIO pair or connector pinout for every board and AC.

## 2. Download and verify the firmware bundle

1. Open the project's [releases](https://github.com/ChokunPlayZ/haier-zigbee/releases)
   and select a release with a bundle for your actual chip.
2. Download **both** `ckl-haier-zigbee-VERSION-TARGET.zip` and its matching
   `.zip.sha256` file. For example, use the `esp32c6` bundle for an ESP32-C6.
   Replace `VERSION` and `TARGET` with the values in the downloaded filenames.
   A first installation needs the complete bundle; the `-app.bin` alone is an update.
3. Verify the archive from the download directory:

   ```sh
   # macOS; replace VERSION with the downloaded version
   shasum -a 256 -c ckl-haier-zigbee-VERSION-esp32c6.zip.sha256
   # Linux: use sha256sum -c with the same checksum filename instead
   ```

4. Extract the ZIP into a new directory. Open a terminal in the extracted
   directory containing `flash_args` and check the files:

   ```sh
   shasum -a 256 -c SHA256SUMS
   # Linux: sha256sum -c SHA256SUMS
   ```

On Windows, compare the archive's SHA-256 from `Get-FileHash -Algorithm SHA256`
with the matching checksum file. Obtain the firmware and checksums from a trusted
source; a checksum detects corruption, not who published a file.

If no suitable release bundle is available, follow
[Build and flash](../README.md#build-and-flash) with ESP-IDF **6.1**, then continue
at step 4 using the converter from the same source checkout.

**Checkpoint:** all checksums match, and the bundle's `manifest.json` identifies
the target you intend to flash. Do not mix files from different bundles.

## 3. Flash the board over native USB

Connect only the board's native USB port to the computer. Close serial terminals
and any other application using that port. Choose **one** flashing method.

### Option A: web flash tool

1. In desktop Chrome or Edge, open the project's
   [ESP32/8266 Flash Tool](https://t.ckl.moe/esp-flasher) and connect to the board.
2. Confirm that the detected chip matches the bundle. Never override a chip or
   silicon-revision mismatch with `--force`.
3. Use **Add Binary File** to create three rows using files from the extracted ZIP:

   | File | Flash offset |
   | --- | --- |
   | `bootloader/bootloader.bin` | Use the MCU-specific offset below |
   | `partition_table/partition-table.bin` | `0x8000` |
   | `ckl_haier_zigbee.bin` | `0x20000` |

   | MCU | Bootloader offset |
   | --- | --- |
   | ESP32-C5 | `0x2000` |
   | ESP32-C6 | `0x0` |
   | ESP32-H2 | `0x0` |
   | ESP32-H21 (preview) | `0x0` |
   | ESP32-H4 (preview) | `0x2000` |
   | ESP32-S31 (preview) | `0x2000` |

4. Read the bundle's `flash_args` and use its **flash mode, frequency and size**.
   Leave **Erase entire flash before writing** unchecked and do not use
   **Erase Flash**. Do not add `manifest.json`, the ELF, or any NVS/PHY image.
5. Flash and wait for completion, then disconnect the browser's serial connection.
   Reset the board into normal boot if it does not restart automatically.

If the tool cannot detect your chip/revision or apply the bundle's settings, use
Option B. Browser support may lag behind preview silicon.

### Option B: esptool CLI

Use the ESP-IDF 6.1 Python environment, or create a dedicated environment with the
project's pinned esptool version. These commands are for macOS/Linux:

```sh
python3 -m venv /tmp/haier-flash-venv
. /tmp/haier-flash-venv/bin/activate
python -m pip install esptool==5.4.0
python -m serial.tools.list_ports -v
```

On Windows, create the environment with `py -m venv haier-flash-venv`, activate it
with `haier-flash-venv\Scripts\Activate.ps1` in PowerShell, and use a port such as
`COM5`. See Espressif's [installation guide](https://docs.espressif.com/projects/esptool/en/latest/esp32/installation.html)
for environment setup.

From the extracted directory containing `flash_args`, flash all three images:

```sh
python -m esptool --chip esp32c6 --port /dev/cu.usbmodemXXXX --no-stub write-flash @flash_args
```

Replace `esp32c6` with your bundle's target and the port with your board's port
(usually `/dev/cu.usbmodem…` on macOS, `/dev/ttyACM0` on Linux, or `COM5` on Windows).
In PowerShell, quote the last argument as `'@flash_args'` so it is passed literally.
`flash_args` supplies the matching offsets and settings. Do not run a full-chip
erase or write the application at address zero.

If connection fails, follow your board's download-mode instructions. On boards
with BOOT and RESET buttons this commonly means holding BOOT, pressing/releasing
RESET, then releasing BOOT. Retry flashing, then press RESET without BOOT to run
the firmware. The port may change after a reset; check the port list again.

**Checkpoint:** flashing completes without errors and the board boots normally.

## 4. Open the console and save the UART configuration

Open minicom on the native USB serial port:

```sh
minicom -D /dev/cu.usbmodemXXXX -b 115200
```

Use your actual port, **8N1**, hardware and software flow control **off**, and
local echo **off**. Alternatively, the CLI environment above provides a terminal:

```sh
python -m serial.tools.miniterm /dev/cu.usbmodemXXXX 115200
```

Exit miniterm with **Ctrl+]**, or minicom with **Ctrl+A**, then **X**. Only one
program can use the port at a time; disconnect the web flasher first.

Press Enter for `ckhaier>`. Enter the following **in the device console**, one
command at a time, not in your computer's shell:

```text
version
config
zigbee status
```

Check that `version` shows the expected firmware and chip. For a release bundle,
compare its ELF SHA256 with the `ckl_haier_zigbee.elf` entry in `SHA256SUMS`.
A fresh device should show UART pins `TX=-1 RX=-1`, and Zigbee `Ready: yes` with
`Joined: no` once initialization finishes.

Configure the GPIOs chosen from your board's schematic:

```text
uart <TX_GPIO> <RX_GPIO> 9600
protocol hon
reboot
```

Replace the placeholders with **numeric ESP GPIO numbers**; do not type the angle
brackets. The first number is **ESP TX**, the second **ESP RX**. Use
`protocol smartair2` instead if that is your confirmed AC protocol.
Protocol selection is explicit; there is no automatic detection.

After reboot, reconnect the terminal if necessary and run `config` again.
Configuration commands save to NVS but apply only after `reboot`. Keep the default
model **`CKL-Haier-Zigbee`** for this walkthrough; use a Zigbee2MQTT friendly name
to identify the room later. Custom model IDs also need converter changes.

**Checkpoint:** the saved GPIOs/protocol are correct after reboot.
`ac status` will still show `UART: offline / not configured` and no confirmed
status while the AC is disconnected; this is expected at this stage.

## 5. Install the Zigbee2MQTT converter before pairing

On the machine running Zigbee2MQTT:

1. Locate Zigbee2MQTT's **data directory**, the directory containing its actual
   `configuration.yaml`. For Docker, use the persistent host directory mounted
   as its data directory; for an add-on, check the configured data path.
2. Create `external_converters/` there if needed. Copy the complete
   **`zigbee2mqtt/ckl-haier.mjs` from your firmware bundle** into it, retaining the
   filename `ckl-haier.mjs`.
3. Merge this setting into Zigbee2MQTT's existing configuration (not Home
   Assistant's main configuration). Keep any existing `advanced` keys:

   ```yaml
   advanced:
     enable_external_js: true
   ```

4. Restart Zigbee2MQTT. Check its startup logs for the converter and confirm that
   loading finishes without `Failed to load` or `Invalid external converter`.

Only enable external JavaScript you trust; converters execute code on the
Zigbee2MQTT host. The directory and loading mechanism are documented in
[Zigbee2MQTT's external-converter guide](https://www.zigbee2mqtt.io/advanced/more/external_converters.html).
This converter is API-tested with zigbee-herdsman-converters **26.108.1** and
**26.115.1**; on-air behavior still needs hardware validation.

**Checkpoint:** Zigbee2MQTT starts normally with `ckl-haier.mjs` loaded and no
subsequent converter error. A `.mjs.invalid` file does not count as loaded.

## 6. Pair the adapter while it is still USB-powered

1. Keep the board in radio range of your existing coordinator.
2. In Zigbee2MQTT, enable **Permit join**. See its
   [joining instructions](https://www.zigbee2mqtt.io/guide/usage/pairing_devices.html)
   if you need help locating that control.
3. In the adapter's USB console, run:

   ```text
   zigbee status
   zigbee join
   ```

4. Wait for the firmware's `Joined PAN ... on channel ...` log and for
   Zigbee2MQTT to complete the device interview. Run `zigbee status` again.
5. In Zigbee2MQTT, confirm the device uses the CKLabs Haier converter, rename its
   **friendly name** to something such as `Bedroom AC`, and run **Reconfigure**.
6. Disable **Permit join** after pairing.

A factory-new adapter waits for `zigbee join`; it does not pair just because it
boots. If pairing fails, enable permit-join again and explicitly retry
`zigbee join`. If `Joined: yes` already appears, it has saved network credentials;
do not keep sending join or reset it as part of normal setup.

**Checkpoint:** `zigbee status` shows `Ready: yes`, `Joined: yes`, and the network
PAN/channel/address. Zigbee2MQTT completes its interview and reconfiguration.
**AC online remains false until the AC is connected**; pairing alone does not
prove UART communication works.

## 7. Choose the controls you want

For initial setup, keep the default **basic** profile. In the device's Zigbee2MQTT
**Settings (specific)**, use:

```yaml
feature_profile: basic
room_temperature: false
climate_entity: false
```

These are **device options**, not firmware console commands or new top-level
configuration keys. To edit YAML instead, merge them under this device's existing
IEEE-address entry in `devices:` as shown in the
[profile reference](zigbee.md#basic-and-full-profiles). Restart Zigbee2MQTT after
changing the profile/options and reconfigure the device to refresh reporting and
Home Assistant discovery.

Basic provides separate mode, target and fan controls without requiring a room
temperature sensor. Choose `feature_profile: full` if you need heating and the
extra diagnostics. Enable `room_temperature` only if your AC reports a real
measurement. Set `temperature_step: 1` for a whole-degree-only unit; the default
is `0.5`, but hOn single-parameter control always requires whole degrees.

**Checkpoint:** the device's **Exposes** page has AC power, mode, target
temperature, fan speed and AC online. Optional controls depend on protocol and
capability masks; an absent room-temperature sensor does not prevent control.

## 8. Power down, wire the AC, and install the adapter

1. Exit the serial terminal and unplug the board from the computer.
2. Disconnect the AC from mains power before touching the module port.
3. Wire the confirmed signals, with any required level shifting:

   | AC module-port signal | ESP connection |
   | --- | --- |
   | AC TX | The ESP RX GPIO saved in step 4 |
   | AC RX | The ESP TX GPIO saved in step 4 |
   | Ground | ESP ground |
   | Verified power supply | The board's appropriate supply input, per its schematic |

4. Check polarity, logic levels and wiring. ESP GPIOs are **3.3 V only**. Do not
   assume the USB-shaped AC port follows USB wiring, and do not feed 5 V into a
   3.3 V pin. Secure the board so it cannot short against the appliance.
5. Restore AC power using the single supply arrangement you verified in step 1.
   Keep PC USB disconnected unless your setup has suitable power isolation.

For USB diagnostics while connected to the AC, first establish a wiring/power
arrangement that avoids joining the PC's 5 V supply to the AC's 5 V supply.
Do not simply plug both in. Refer back to the
[wiring warnings](../README.md#wiring--read-before-connecting).

**Checkpoint:** the adapter starts on its installed supply and restores its
Zigbee network without another `zigbee join`. Leave it powered during normal use;
it acts as a router for the Zigbee network.

## 9. Verify that live AC status reaches Zigbee2MQTT

Allow the UART handshake and several polls to complete; the default poll interval
is 5 seconds, with transport cooldowns and retries. On the device's Zigbee2MQTT
page, check **AC online** (`ac_online`) becomes **true** and mode/target reflect
the actual appliance state. When safe to operate the AC, use the infrared remote
to change the target by one degree and confirm that Zigbee2MQTT subsequently
reports that change.

If a safely connected USB console is available, use:

```text
ac poll
ac status
ac raw
```

Wait for the poll response before reading status. Expect `UART: online`, a
`Last confirmed:` line whose mode/target match the AC, and a nonempty raw status
packet. The status sequence should advance as valid status packets arrive.
An unsupported room-temperature measurement is not required for this check.

**Checkpoint:** the adapter receives real AC status and reports remote-control
changes over Zigbee. `Joined: yes` and **AC online** test different connections.
Do not proceed to control testing while AC online is false.

## 10. Test control and confirm it survives a restart

When it is safe to operate the AC, use Zigbee2MQTT's **Exposes** page and wait for
the appliance and reported state after **each** action:

1. Select **Cool**, or set **AC power** to ON (ON selects Cool).
2. Set the target to **24 °C**, then to **23 °C**. Use whole degrees for this test.
   Confirm the actual AC target and reported target change in both directions.
3. Select **low** fan speed, then another speed your AC supports.
4. If supported, try one swing axis and confirm the physical vane response.
5. Select **Off**, or set **AC power** to OFF, and verify the unit powers off.
6. Restart the adapter using a safe power cycle or the safely connected console's
   `reboot`. Verify it rejoins the existing network and AC online returns after
   polling resumes. Model/UART/protocol/network settings persist; appliance
   power/climate settings are not restored or sent automatically on boot.

An accepted write or the console message `Queued` only means the request was
queued. The resulting **AC-confirmed state and physical response** establish that
control works. Firmware rejects controls before its first valid status or after
30 seconds without one. Avoid using cleaning actions or expert raw frames as
setup tests.

**Setup is complete when:** the converter loads, interview/reconfiguration
finishes, AC online stays true, both Zigbee commands and IR-remote changes are
reflected correctly, and the adapter reconnects after restart without re-pairing.

## Optional: show the AC in Home Assistant or HomeKit

Once Zigbee2MQTT control works, enable its MQTT discovery by merging:

```yaml
homeassistant:
  enabled: true
```

Enable Home Assistant's MQTT integration on the same broker, restart Zigbee2MQTT
if required, and find the AC under that integration's devices. See the official
[Home Assistant integration instructions](https://www.zigbee2mqtt.io/guide/usage/integrations/home_assistant.html).

The basic defaults create separate controls. For a climate card, set the device
option `climate_entity: true`, restart Zigbee2MQTT, and reconfigure. Without an
actual room sensor, the current-temperature placeholder stays unknown; it is not
a prerequisite for power or target control.

For HomeKit through Home Assistant's HomeKit Bridge, enable the climate entity,
include that `climate.*` entity in the bridge, and use `temperature_step: 1` for a
whole-degree AC. See the [profile/HomeKit details](zigbee.md#basic-and-full-profiles).

## Troubleshooting by failed checkpoint

| Symptom | Next action |
| --- | --- |
| No serial port or cannot connect to flash | Check the data cable and native USB port, close other serial clients, and follow the board's download-mode instructions. Check OS serial permissions/drivers if needed. |
| Wrong chip or silicon revision reported | Stop and obtain the matching bundle. Do not force another target. |
| Flash completes but no console prompt | Reset without holding BOOT, check whether the port changed, disconnect the flasher, and disable terminal flow control. Confirm all three first-install images used the correct offsets. |
| `Error: ESP_ERR_INVALID_ARG` when saving UART settings | Use numeric, distinct, safe GPIOs; ESP TX must support output. Native USB pins are rejected. Refer to the board schematic. |
| `zigbee join` returns `ESP_ERR_INVALID_STATE` | Check `zigbee status`. Wait for `Ready: yes`; reboot if initialization failed. `Joined: yes` means join is unnecessary. |
| Pairing fails or interview never completes | Enable permit-join, keep the board in range, check coordinator logs, and explicitly retry `zigbee join` if still unjoined. |
| Paired but unsupported/generated definition or `.mjs.invalid` | Check the converter directory, `enable_external_js`, exact filename and startup errors. Keep the default model or add your custom model to `zigbeeModel`. Restart and reconfigure; see [converter troubleshooting](zigbee.md#loading-the-external-converter). |
| AC online is false / `No confirmed AC status yet` | Confirm installed power, crossed TX/RX, common ground, voltage levels, saved GPIOs, protocol and reboot. Inspect `ac status`, `ac raw` and UART logs using a safe console connection. A missing room sensor alone does not mean UART is offline. |
| hOn packets rejected or repeated handshake/status errors | Confirm hOn versus SmartAir2 first. For units rejecting extended polls, try `options big-data off` and reboot. Change `hon-layout` only from a known layout for your appliance; see [protocol options](../README.md#protocol-options). |
| Status works but writes fail or controls are read-only | Check fresh AC status, supported features/masks and `config`. `monitor` mode deliberately disables writes. A hOn unit rejecting group control may need `options control single`, reboot and Z2M reconfigure; use whole-degree targets. |
| Lowering the target fails with `INVALID_VALUE` | Update firmware using the [setpoint fix instructions](zigbee.md#setpoint-decreases-rejected-with-invalid_value); no network reset is needed. |
| Heating is missing, or no HA climate card appears | Basic omits heating and defaults to separate controls. Use `feature_profile: full` for heating or `climate_entity: true` for a card, then restart Z2M and reconfigure. |

If intentionally moving the adapter to a different Zigbee network, use
`zigbee reset YES` to forget only its Zigbee credentials and reboot, then repeat
pairing on the new coordinator. It retains model/UART settings. This is a network
reset, not a routine troubleshooting or firmware-update step; do not erase the
whole flash to fix a converter or UART configuration issue.
