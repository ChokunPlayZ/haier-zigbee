# CKLabs Haier Zigbee

Native **ESP-IDF 6.1** firmware for ESP32-C5, ESP32-C6 and ESP32-H2, with
preview profiles for ESP32-H21, ESP32-H4 and ESP32-S31,
connecting a Haier air conditioner's Wi-Fi-module **UART**
port to Zigbee. No Wi-Fi, cloud, Arduino, or ESPHome runtime is needed.

- Manufacturer: **CKLabs** (Zigbee Basic `0x0004`).
- Default model: **CKL-Haier-Zigbee** (Basic `0x0005`), changeable in the console.
- Interactive console over the chip's native **USB Serial/JTAG** connection.
- hOn and SmartAir2 transport from Pavlo Dudnytskyi's HaierProtocol; packet
  mappings based on [haier-esphome](https://github.com/paveldn/haier-esphome).
- Standard Zigbee Home Automation thermostat + fan-control server, endpoint 1;
  mains-powered **router**, not a coordinator. Join an existing HA/Zigbee network.

**Status:** experimental `0.1.2` pre-release; compile/host-test results are not hardware validation.
Verify the exact AC protocol, board wiring, and coordinator behavior on the bench.
The Haier controls, sensors, diagnostics, and protocol options from the pinned
`haier-esphome` reference are implemented; see the [parity matrix](docs/parity.md)
for protocol restrictions and intentional ESPHome/runtime differences.

Validated locally: all six profiles build and package with ESP-IDF 6.1, plus
host tests with address and undefined-behavior sanitizers enabled. Nothing was
flashed or hardware-qualified; preview SoCs need particular care with board/silicon revisions.

Version tags automatically publish release assets for all six chips: single-file
factory images for blank modules, app-only update images, split-image bundles and
SHA-256 checksums. Release notes include a download table and
[web flash tool](https://t.ckl.moe/esp-flasher) instructions. Bundles include the
Zigbee2MQTT converter and documentation. See [flashing/updating](docs/flashing.md),
the [changelog](CHANGELOG.md) and the [maintainer release checklist](docs/releasing.md).

## First-time setup

Follow the [step-by-step installation guide](docs/getting-started.md) from firmware
download and flashing through UART configuration, Zigbee2MQTT converter setup,
pairing, safe AC wiring, and confirmed control. Each stage has a checkpoint,
with troubleshooting and optional Home Assistant/HomeKit setup at the end.

## Wiring — read before connecting

The Haier connector that looks like USB **does not speak USB**. Never plug a
computer's USB cable into the AC's Wi-Fi port. The development board's real
USB-C/native USB port is a separate connection for flashing and the console.
If a board has two USB ports, use the native USB port, not the USB/UART bridge.

1. Disconnect AC power before wiring. Work only on the low-voltage module port;
   air conditioners contain hazardous mains voltages.
2. Confirm the connector pinout and UART voltage with your exact AC. ESP GPIOs
   are **3.3 V only**, not 5 V tolerant; level-shift if required.
3. AC TX → ESP RX, AC RX → ESP TX, and a common ground. A USB-shaped Haier port
   commonly uses D+ as AC TX and D− as AC RX, but **verify, don't assume**.
4. Choose GPIOs from your board's schematic: avoid flash, boot-strapping, LEDs,
   and other occupied pins. Native USB GPIOs are rejected by the console.
5. Do not connect AC 5 V and PC USB 5 V together without a suitable power-isolation
   design. During bench testing use a single safe supply and avoid backfeeding.

UART1 is dedicated to the AC. Default baud is **9600, 8N1**, with no flow control.
**Pins default to disabled (`-1`)**, so a first boot does not transmit on arbitrary
GPIOs. The console works without an attached AC or Zigbee coordinator.

## Build and flash

Install ESP-IDF **v6.1**, including the RISC-V toolchain for your target, and
CMake **3.22+**. Activate that version's environment using your installer's
activation script, or its `export.sh` as below. The Component Manager downloads
the pinned Zigbee library **2.0.5** on first build.

`CMakePresets.json` provides a profile for every native Zigbee chip supported by
this ESP-IDF version:

| Chip | Profile | Build directory | IDF status |
| --- | --- | --- | --- |
| ESP32-C5 | `esp32c5` | `build-idf6.1/esp32c5` | Supported |
| ESP32-C6 | `esp32c6` | `build-idf6.1/esp32c6` | Supported |
| ESP32-H2 | `esp32h2` | `build-idf6.1/esp32h2` | Supported |
| ESP32-H21 | `esp32h21` | `build-idf6.1/esp32h21` | Preview |
| ESP32-H4 | `esp32h4` | `build-idf6.1/esp32h4` | Preview |
| ESP32-S31 | `esp32s31` | `build-idf6.1/esp32s31` | Preview |

Each profile keeps its generated `sdkconfig`, dependency lock and build outputs
in its own directory. Existing root `sdkconfig` / `sdkconfig.h2` files are not used
or overwritten. All profiles use the shared `sdkconfig.defaults` (native radio,
router role, USB console and the same 2 MB partition layout). CI builds and
packages all six profiles. IDF 6.1 uses new build directories, leaving existing
5.5.4 outputs untouched; do not reuse old build directories or generated configs.

```sh
. "$IDF_PATH/export.sh"
cmake --list-presets
cmake --preset esp32c6
cmake --build --preset esp32c6
idf.py --preset esp32c6 -B build-idf6.1/esp32c6 -p /dev/cu.usbmodemXXXX flash
```

Replace `esp32c6` with another profile from the table to select its chip. Configure
before the first build; subsequent builds can use just `cmake --build --preset <target>`.
For `idf.py` actions (flash, monitor, menuconfig), always pass **both `--preset`
and `-B`** as above: IDF 6.1's preset reader does not resolve inherited build
directories or CMake path macros. CMake itself handles the shared profiles correctly.
To build every profile:

```sh
for target in esp32c5 esp32c6 esp32h2 esp32h21 esp32h4 esp32s31; do
    cmake --preset "$target" && cmake --build --preset "$target" || break
done
```

ESP32-H21, ESP32-H4 and ESP32-S31 have native IEEE 802.15.4 and USB Serial/JTAG
support in IDF 6.1, but remain **preview targets**, not production-qualified
hardware. When using `idf.py` with those profiles, add its `--preview` flag.
Zigbee 2.0.5 remains pinned; its upstream recommended baseline is still IDF
5.5.4, with IDF 6.0 support introduced in Zigbee 2.0.1. This project's IDF 6.1
builds do not replace hardware validation. Other ESP32 variants without a native
802.15.4 radio would need an
external radio and a different configuration, which this project does not support.

Default partition layout fits 2 MB flash. OTA updates are not implemented.
`sdkconfig.defaults` selects native USB Serial/JTAG as the primary console;
if using an existing sdkconfig, check that setting with the profile's `idf.py`
`menuconfig` action.

## USB console / minicom

```sh
minicom -D /dev/cu.usbmodemXXXX -b 115200
# Linux: typically /dev/ttyACM0
```

Disable **hardware and software flow control**, use 8N1, and leave local echo off.
USB does not use the baud-rate setting electrically. Press Enter to get the
`ckhaier>` prompt. `help` lists all commands (history and completion supported).
`version` shows the firmware version, chip, ESP-IDF version and ELF SHA256.
Don't run minicom and `idf.py monitor` against the same port at the same time.

First setup (replace the GPIO placeholders with real, safe GPIO numbers):

```text
config
uart <TX_GPIO> <RX_GPIO> 9600
protocol hon
reboot
ac status
ac poll
```

Use `protocol smartair2` instead for older SmartAir2 units. Protocol is selected
explicitly, not guessed. `uart off` disables AC communications after reboot.
If a hOn unit needs a different status layout: `hon-layout 0 10 22` sets the
header/control/sensors sizes. These are byte counts, as in the upstream project.

Climate commands (require a recent, confirmed UART status before writes):

```text
ac power on
ac power off
ac mode cool
ac mode heat
ac mode auto
ac mode dry
ac mode fan
ac temp 24.5
ac fan auto
ac fan low
ac fan medium
ac fan high
ac swing off
ac swing vertical
ac swing horizontal
ac swing both
ac swing-vertical on
ac swing-horizontal off
ac display off
ac health on
ac preset boost
ac preset none
ac quiet on
ac eco on
ac beeper off
ac vertical up
ac horizontal left
ac clean self
ac clean steri
ac power toggle
ac status
ac alarms
ac raw
ac reset
```

Setpoint range is **16–30 °C, in 0.5 °C steps** (whole degrees only with hOn
single-parameter control). Actual feature support depends
on the AC. Auto fan is not supported in fan-only mode; entering that mode selects
the last confirmed manual fan-only speed (medium initially). Fan-only and climate
fan speeds, and fixed airflow positions, are remembered separately during a session.
Use `options alternative-swing on` for SmartAir2 units needing alternative swing encoding.

Presets: hOn `none|away|boost|sleep`; SmartAir2 `none|away|boost|comfort`.
Away is heating-only. hOn boost and quiet are unavailable in fan-only mode;
non-empty presets require power on. Quiet, Eco, beeper, fixed airflow, cleaning,
and extended diagnostics are hOn-only. Eco uses the documented energy-saving flag
and requires group control; it is not the heating-only away preset. Cleaning
actions can run the appliance
for a prolonged period: trigger only when it is safe to do so. Self-clean and
steri-clean are distinct actions, not persistent switches. Steri-clean requires
group control. A confirmed cleaning-to-idle transition queues power off, as upstream
does; reconnecting to an idle AC never causes this action.

### Protocol options

```text
options control group
options control single
options control monitor
options alternative-swing on
options big-data off
options timeout 1000
options poll 5000
reboot
```

Set **one option per command**. Default control is `group`; `single` uses hOn
`0x5Dxx` parameter writes for units that reject group packets. `monitor` rejects
all appliance writes, including custom packets and cleaning, but still polls
and acknowledges received messages. SmartAir2 ignores `single` and uses its
normal group packet. Timeout range: 100–10000 ms; poll range: 2000–10000 ms.
The transport retains its 2-second cooldown; intervals are not hard deadlines.

`options modes MASK`, `options swings MASK`, and `options presets MASK` restrict
controls and Zigbee2MQTT presentation. Masks are **decimal**; mode bits use the
ZCL values above, swing bits are off/vertical/horizontal/both (0–3), and preset
bits are none/away/boost/sleep/comfort (0–4). Defaults: `411`, `15`, `31`.
Off/none bits must remain enabled. Protocol-inapplicable presets are filtered.
Settings migrate automatically from v1 without erasing identity, wiring, or Zigbee
credentials. No climate settings or cleaning actions are restored on startup.

### Sensors and diagnostics

`ac status` includes hOn humidity, outdoor temperature, power, compressor current
and frequency, five coil/air/defrost temperatures, expansion valve opening, and
six binary equipment diagnostics. Extended `0x4DFE` polling is enabled by default
on one in three status polls; turn `big-data` off if your AC rejects it. Missing
sensors are unavailable, not fabricated zero readings; extended readings expire
after 60 seconds. hOn alarm bitmaps are polled every 60 seconds and unsolicited
alarm starts/ends are logged with codes and descriptions. Appliance name and
protocol/software/hardware versions come from the hOn handshake.

`ac reset` restarts only the UART protocol handshake; it does not reboot or reset
Zigbee. `ac raw` shows the last confirmed raw status. For expert diagnostics only,
`ac custom 01 4d01 YES` queues a raw frame (type `01`, payload `4d01`); `-` sends
an empty payload. **Arbitrary custom frames can change or damage appliance
settings.** No automatic retries are performed. Replies are logged, and a new
valid status is required before further controls. Native automation events are
documented in [docs/parity.md](docs/parity.md).

Writes are **queued**, not confirmation that the AC applied a change. Read `ac
status` afterward. State comes only from received AC status, including changes
made using the infrared remote. No commands are accepted before the first valid
status or after 30 seconds without one. Controls are never restored automatically
on boot; stale queued controls are discarded on connection loss.

### Zigbee pairing and identity

```text
zigbee status
zigbee join
model "CKL-Haier-Bedroom"
reboot
```

Enable pairing/permit-join in the coordinator before `zigbee join`. A factory-new
adapter waits for this command; an already-paired adapter restores its network
on reboot. Failed pairing is retried explicitly with `zigbee join`.

Model names must be **1–32 printable ASCII bytes**. Names containing spaces need
quotes. Model, UART, protocol, and layout settings persist in NVS and apply after
`reboot`. Manufacturer is always `CKLabs`. Coordinators cache model identifiers:
after changing one, removing and re-pairing the device may be required. Any custom
Zigbee2MQTT fingerprint must also match the new model.

To forget **only Zigbee network settings** and reboot:

```text
zigbee reset YES
```

This retains the model and UART settings. No full-flash erase is performed at
startup; NVS errors are not silently repaired by deleting network credentials.

## Home Assistant and other coordinators

Endpoint **1**, HA profile `0x0104`, thermostat device `0x0301`:

| Server cluster | Attributes / controls |
| --- | --- |
| Basic `0x0000` | Manufacturer and configurable model |
| Identify `0x0003` | Standard Identify behavior; no board-specific identify LED |
| Thermostat `0x0201` | Local temperature, system mode, occupied heating/cooling setpoint, 16–30 °C limits |
| Fan Control `0x0202` | Off, low, medium, high, auto |

Temperatures are ZCL signed hundredths of a degree Celsius. `SystemMode` supports
off/auto/cool/heat/fan-only/dry. A Haier AC has **one target temperature**: heating
and cooling setpoint writes both change it; both attributes reflect the confirmed
target. This is not a two-setpoint/deadband thermostat. Fan Off powers off the AC;
fan-speed writes alone do not turn it on. Local temperature becomes unknown
(`0x8000`) when UART is offline; other values retain the last confirmed state.
If valid setpoint decreases fail with `INVALID_VALUE`, update the firmware to fix
the SDK's two-setpoint validation; see [troubleshooting](docs/zigbee.md#setpoint-decreases-rejected-with-invalid_value).

ZHA can use standard thermostat/fan clusters; actual discovery and supported-mode
presentation still need hardware testing. **Zigbee2MQTT normally needs a device
definition/external converter for a new model**; a model string alone does not
make it a supported device. This repository provides
[`zigbee2mqtt/ckl-haier.mjs`](zigbee2mqtt/ckl-haier.mjs): copy it to your
Zigbee2MQTT `data/external_converters/` directory, restart, and reconfigure the
device. Add any custom model name to its `zigbeeModel` list. The default **basic**
profile includes Off/Cool/Dry/Fan-only, one target temperature, fan speed, independent
**up/down** and **side-to-side** swing with separate vane-position selectors on both
axes (hOn), **Turbo** (`preset: boost`), sleep, quiet,
beeper, self-clean, Eco, and the **AC display light** (`display`, the unit's LED/temperature
display). Controls respect protocol/capability restrictions: quiet, beeper, sleep and
self-clean are hOn-only; Eco additionally requires group control. An explicit
**AC power** switch (ON → Cool; OFF → Off) and UART-online diagnostic are included.
No room-temperature sensor is required. Choose `feature_profile: full` in Z2M
**Settings (specific)** for heating, additional controls and advanced diagnostics.
**Update/flash firmware as well as the converter** for independent swing and Eco,
then restart Z2M and reconfigure the device. `swing_axis` only affects legacy
`swing_mode: on` requests; new automations should use `swing_vertical` and
`swing_horizontal`. `room_temperature` can be enabled only if your AC reports it.
`climate_entity: true` optionally uses a climate card instead of separate controls;
Z2M then adds a current-temperature placeholder, which stays unknown without a sensor.
For a basic whole-degree AC exported through HA's **HomeKit Bridge**, set these
options on the Z2M device and include its `climate.*` entity in the bridge:

```yaml
feature_profile: basic
climate_entity: true
room_temperature: false
temperature_step: 1
```

`temperature_step: 1` advertises whole-degree targets and rounds fractional requests
from HomeKit/MQTT to the nearest whole degree (`24.5 → 25`). The default is `0.5`;
hOn single-parameter control always requires whole degrees. Copy the updated
converter, restart Z2M, and reconfigure to refresh HA discovery; changing only this
temperature option needs no firmware flash. HomeKit may still offer fractional
values, but they are rounded before
being sent to the AC.
See [profile setup and troubleshooting](docs/zigbee.md#basic-and-full-profiles).

The converter configures reporting and reads mode/target immediately, rather than
waiting for a changed value. Both profiles bind the fan cluster. Exposes respect
protocol, control method, and capability masks. Reconfigure after changing these
settings. Coordinator behavior has not been hardware-validated. ZHA needs a quirk
for the extra features.

Private cluster **`0xFC00`** exposes display, health, swing (combined and per-axis),
presets, quiet, Eco, beeper,
airflow, cleaning actions/status, telemetry, alarms, metadata, raw packets, and
protocol reset. See the [Zigbee wire reference](docs/zigbee.md). No Zigbee
certification or manufacturer-code allocation is claimed.

## Tests

Host tests require CMake and a C++17 compiler, not ESP-IDF or connected hardware:

```sh
cmake -S tests -B build-host -DHAIER_SANITIZE=ON
cmake --build build-host
ctest --test-dir build-host --output-on-failure
```

Tests cover both protocol layouts, presets, airflow, cleaning trigger safety,
single-parameter plans, independent/queued swing axes, Eco flags, capability
filtering, extended sensors, alarms, metadata,
v1 configuration migration, bidirectional Zigbee setpoint validation/UART plans,
queue/failure/reconnection behavior, and upstream
transport byte-stuffing/checksum/CRC handling. Service tests use a deterministic
protocol/RTOS adapter; they are not hardware timing tests.

Converter tests use the real `zigbee-herdsman-converters` APIs and mock endpoints,
including external-definition preparation with dummy devices, device matching,
real ZCL frame parsing/custom-cluster routing, profiles, sensorless controls,
whole-degree setpoints, fractional-request rounding, and temperature validation
(validated with versions 26.108.1 and 26.115.1; the lockfile pins 26.115.1).
Use Node.js **24 LTS** (or the supported 22.x line, 22.2+):

```sh
npm ci --prefix tests --no-audit --no-fund
npm test --prefix tests
node --test tests/test_publish_release.cjs
```

Build profiles and release packaging have hardware-independent tests as well (Python 3.9+):

```sh
python3 -m unittest discover -s tests -p 'test_*.py' -v
```

## Source layout

- `main/ac_service.cpp`: UART owner task, handshake/polling, bounded command queue.
- `components/haier/`: platform-independent packet codec and shared climate types.
- `components/haier_protocol/upstream/`: pinned upstream transport and license.
- `main/zigbee_device.c`: native Zigbee 2.x stack, identity, climate attributes.
- `main/usb_console.c`: interactive USB commands.
- `main/app_config.c`: validated persistent configuration.

See [THIRD_PARTY.md](THIRD_PARTY.md) for source revisions and attribution.
Original project code is [MIT licensed](LICENSE); third-party code retains its own terms.
