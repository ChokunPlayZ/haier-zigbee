# Zigbee interface

For first-time setup, use the [step-by-step installation guide](getting-started.md)
to flash, configure UART, load the converter, pair, and verify actual AC control.

Endpoint **1**, HA profile `0x0104`, thermostat device `0x0301`; mains-powered
router. Standard thermostat `0x0201` and fan `0x0202` remain usable without a
custom integration. Extra features use private cluster **`0xFC00`**, with ordinary
ZCL frames and **no manufacturer-specific frame flag/code**. `CKLabs` is the
Basic manufacturer string, not an allocated CSA manufacturer ID.

Use `zigbee2mqtt/ckl-haier.mjs` for Zigbee2MQTT, or implement the following in a
ZHA quirk/other coordinator. The external converter is API-tested with
`zigbee-herdsman-converters` **26.108.1** and **26.115.1**, including external
definition preparation and device matching; on-air behavior still needs testing.
For custom model identifiers, edit the converter's `zigbeeModel` list.

## Loading the external converter

Place the complete `ckl-haier.mjs` in `external_converters/` alongside Z2M's
`configuration.yaml`. If external JavaScript is disabled, enable this trusted
converter by merging the following into the existing configuration, then restart:

```yaml
advanced:
  enable_external_js: true
```

External JavaScript can execute arbitrary code; enable only converters you trust.
The device's actual Zigbee model ID must match `zigbeeModel`; its friendly name
(such as `Bedroom AC`) is unrelated. After restarting, reconfigure the device.

If the log says `Loaded external converter` followed by `Failed to load` or
`Invalid external converter`, loading did **not** complete. Z2M may rename the
file to `ckl-haier.mjs.invalid` and use another/generated definition instead.
Replace it with the corrected file named **`ckl-haier.mjs`**, restart Z2M, and
reconfigure. No firmware flash, factory reset, or re-pairing is needed for a
converter-loading error.

Older copies of this converter failed with `device?.getEndpoint is not a function`
because ZHC supplies a dummy device during definition preparation. The corrected
converter uses default exposes until a live endpoint is available. A generated
thermostat definition may subsequently fail on optional attributes such as
`runningState`; this converter deliberately configures only the implemented
standard thermostat attributes.

## Setpoint decreases rejected with `INVALID_VALUE`

If Z2M logs a valid write such as `occupiedCoolingSetpoint: 2200` (22 °C) but the
device replies `INVALID_VALUE`, update and flash the firmware. Older firmware
used the SDK's two-setpoint thermostat validator while mirroring the AC's single
target into both heating and cooling attributes. That validator rejects a cooling
target below the heating target (and a heating target above the cooling target),
before the command reaches UART. Setting the deadband to zero alone cannot fix it.

The firmware now validates each alias independently within 16–30 °C in 0.5 °C
steps; hOn single control still requires whole degrees. Both attributes continue
to report only the confirmed AC target. No converter workaround, factory reset,
or re-pairing is needed. Thermostat control uses attribute writes; weekly schedules
and cluster-specific setpoint commands are not implemented.

## Basic and full profiles

The converter defaults to **`feature_profile: basic`** for everyday cooling/drying/fan-only
controls without optional sensors. The profile is a Z2M device option, but the new
independent swing attributes and Eco control **also require updated firmware**.
Build/flash the firmware, replace the converter, restart Z2M, and reconfigure the
device to refresh reporting and Home Assistant discovery. No network reset is needed.

Basic exposes:

- Separate controls for **Off/Cool/Dry/Fan-only**, target temperature (16–30 °C), and
  **fan speed** (`low`, `medium`, `high`, `auto`; `off` powers off the AC).
  Fan-only is `system_mode: fan_only`, not a fan speed. Entering it uses the last
  confirmed manual fan-only speed (medium initially); auto fan is unavailable in
  this mode. Fan-only support already exists in firmware: exposing it in basic
  only needs the updated converter, a Z2M restart and device reconfigure.
- Independent **Up/down swing** (`swing_vertical`) and **Side-to-side swing**
  (`swing_horizontal`) switches. Each changes only its own axis; the firmware
  preserves the other axis using the latest confirmed UART status, including
  when both switches are queued before either is confirmed. Capability masks
  restrict valid combinations; off/both-only units get a combined selector instead.
- Independent **Up/down position** (`vertical_airflow`) and **Side-to-side position**
  (`horizontal_airflow`) selectors, on hOn. These complement the swing switches,
  not replace them. A fixed position stops swing on that axis only; `auto` starts
  it (`auto_special` also enables vertical swing). The other axis is unchanged.
  Disabling swing restores the last confirmed fixed position from this session.
  Actual supported angles depend on the AC; these are named positions, not degrees.
  Position control is already implemented in firmware, so adding it to basic only
  requires updating the converter, restarting Z2M and reconfiguring.
- **Turbo / sleep** through `preset: none|boost|sleep` (`boost` means Turbo;
  sleep is hOn-only). Turbo and sleep are mutually exclusive presets, not fan
  speeds. Non-empty presets require power on; `none` clears them. Heating-only away and
  SmartAir2 comfort remain in full.
- **Quiet**, **self-clean** (one-shot action), and **cleaning status**, on hOn.
  Self-clean accepts only `true`, is never restored, and may run for a prolonged
  period: trigger only when safe. Quiet is unavailable in fan-only mode.
- **AC beeper** (`beeper`), on hOn: enables/disables command-feedback beeps.
  This is a local preference applied to every control packet, not an AC-reported
  setting; it defaults to enabled after adapter reboot. Both group and single
  control support it. Adding it to basic only requires updating the converter,
  restarting Z2M and reconfiguring; existing firmware already implements it.
- **Eco**, using hOn's energy-saving status flag (`control[9]`, bit 6; zero-based).
  Only hOn **group** control is supported: no single-parameter command is known.
  This is not the heating-only away preset or an invented temperature offset.
- **AC display light** (`display`): switches the AC unit's LED/temperature display,
  not an adapter LED or a room light.
- **AC power** (`ac_power`): **ON selects Cool and powers on; OFF powers off**.
  This is distinct from the full profile's **Power consumption** (`power`, watts),
  which is a read-only measurement and cannot turn the AC on.
- **AC online**, a diagnostic for the AC UART connection, not Zigbee network availability.

Set the device options in Z2M's **Settings (specific)**, or merge into its entry
in `configuration.yaml`:

```yaml
devices:
  '0x00124b0000000001':
    friendly_name: Bedroom AC
    feature_profile: basic
    room_temperature: false
    climate_entity: false
```

Use your device's IEEE address and keep its existing settings. Features still
depend on the appliance; the converter does not make unsupported hardware capable.
`swing_axis: vertical|horizontal|both` is retained only for old `swing_mode: on`
MQTT requests (default vertical). New automations should use the two axis switches.
Combined `swing_mode` now reports **off/vertical/horizontal/both**, not off/on;
climate cards use that selector and also retain the independent switches.

**No room-temperature report is needed for any basic control.** The basic
profile uses separate mode/target/fan controls and swing switches rather
than a climate entity, so it creates no unknown room-temperature entity at all.
It never substitutes a fake measurement or gates commands on room temperature.
Set `room_temperature: true` only when the AC actually reports a valid measurement;
this explicitly opts into a room-temperature sensor.

If you prefer a climate card, set **`climate_entity: true`**. Z2M's HA climate
discovery currently requires a `local_temperature` feature and automatically
creates a sensor from it. Without an actual room sensor, that feature stays
unpolled and `null`; HA may show `—` and an unknown room-temperature entity.
Power, target, and swing still work independently. The default separate-control
presentation avoids this Z2M limitation without inventing data.

For **HomeKit**, enable the climate entity and include the resulting `climate.*`
entity in Home Assistant's **HomeKit Bridge**. For a basic AC that supports only
whole-degree targets, set these options under its existing Z2M device entry (or
in **Settings (specific)**):

```yaml
feature_profile: basic
climate_entity: true
room_temperature: false
temperature_step: 1
```

**`temperature_step`** accepts `0.5` (default) or `1` and applies to both separate
target controls and basic/full climate entities. With `1`, Z2M/HA advertise a
whole-degree step. HomeKit may still request fractional Celsius values; the
converter rounds them to the nearest whole degree before writing either setpoint
(`24.25 → 24`, `24.5 → 25`). The original request must be a finite number within
16–30 °C; out-of-range values are rejected, not clamped or rounded into range.
Reported AC state is never rounded or optimistically replaced by the request.

hOn single-parameter control always advertises/requires whole degrees, even with
`temperature_step: 0.5`. Only an explicit `temperature_step: 1` enables rounding;
without it, existing strict step validation is unchanged. Replace the converter,
restart Z2M, and reconfigure to update HA discovery. No firmware flash is needed.
Without a real room-temperature sensor, HomeKit may display a placeholder/default
current temperature; this is not an actual measurement.

Choose **`feature_profile: full`** to add heating, auto mode, health,
steri-clean and expert diagnostics. Room-temperature
reporting defaults to enabled in full, but can still be disabled explicitly.
Restart Z2M after changing profile, then reconfigure so
reporting matches the chosen options. No re-pairing or firmware flashing is needed.

For basic units rejecting extended UART requests, the existing USB console can
disable them and restrict appliance modes too:

```text
options big-data off
options modes 393
options presets 13
reboot
```

`393` enables Off/Cool/Dry/Fan-only; `13` enables none/boost/sleep (sleep is hOn-only).
If previously configured with `options modes 265`, fan-only remains disabled until
you include its bit (`128`) in the firmware mask and reboot/reconfigure.
For an off/cool-only unit without presets, use `options modes 9` and
`options presets 1` instead. This changes saved firmware
configuration but does not erase the Zigbee network. It is separate from the Z2M
profile. Full protocol support remains available by restoring the other masks.

If **AC online is false**, hiding unsupported sensors is not enough: the firmware
has no recent valid UART status and deliberately rejects writes rather than
constructing unsafe packets. Check `ac status`, `ac raw`, and startup/UART logs in
the USB console; verify protocol, wiring, and packet layout. A missing room sensor
does not by itself mean the whole control status is missing. Do not bypass this
fresh-status requirement or fabricate room temperature to make controls appear online.

Private reports are decoded under herdsman's registered name `cklHaier` (or numeric
ID before registration). Older converter copies omitted cluster/attribute names
and matched only the numeric ID, preventing correct routing/caching even when
the firmware sent valid reports. The updated converter supplies complete names
and handles both forms.

## Standard clusters

- Thermostat: local temperature, system mode, occupied heating/cooling setpoints,
  absolute/configurable 16–30 °C limits. Mode values:
  `0=off, 1=auto, 3=cool, 4=heat, 7=fan-only, 8=dry`.
- Both target attributes map to the **same** AC setpoint; there is no deadband or
  independent heat/cool pair. Converter exposes one setpoint and listens to both.
- Fan: `0=off (powers AC off), 1=low, 2=medium, 3=high, 5=auto`.
  Fan-speed writes alone never power the AC on. Auto fan is rejected in fan-only.
- Standard climate attributes are read-only in monitor mode.

## Private attributes

All are readable/reportable. **RW** values queue controls, not AC confirmation;
UART feedback replaces them. **Action** attributes accept only boolean `true`
and reset to `false` on publication. No control attribute is NVS-persisted.
Writes fail while UART is offline, in monitor mode, or for unsupported values.

| ID | Name | ZCL type / units | Access |
| --- | --- | --- | --- |
| `0000` | Protocol | enum8: 0=hOn, 1=SmartAir2 | R |
| `0001` | UART online | bool; confirmed status within 30 s | R |
| `0002` | Supported modes | bitmap16; bit positions = ZCL mode values | R |
| `0003` | Supported swings | bitmap8; bits 0–3 | R |
| `0004` | Supported presets | bitmap8; bits 0–4, filtered by protocol | R |
| `0005` | Control method | enum8: 0=group, 1=single, 2=monitor | R |
| `0010` | Swing | enum8: 0=off, 1=vertical, 2=horizontal, 3=both | RW |
| `0011` | Display | bool | RW |
| `0012` | Health | bool | RW |
| `0013` | Preset | enum8: 0=none, 1=away, 2=boost, 3=sleep, 4=comfort | RW |
| `0014` | Quiet | bool, hOn only | RW |
| `0015` | Beeper preference | bool, hOn only; local command feedback setting | RW |
| `0016` | Vertical airflow | enum8; hOn wire values below | RW |
| `0017` | Horizontal airflow | enum8; hOn wire values below | RW |
| `0018` | Cleaning status | enum8: 0=none, 1=self, 2=steri | R |
| `0019` | Start self-clean | bool, hOn only | Action |
| `001A` | Start steri-clean | bool, hOn group only | Action |
| `001B` | Power toggle | bool | Action |
| `001C` | Reset UART protocol | bool; allowed in monitor/offline too | Action |
| `001D` | Up/down swing | bool; preserves side-to-side axis | RW |
| `001E` | Side-to-side swing | bool; preserves up/down axis | RW |
| `001F` | Eco | bool; hOn group only, energy-saving flag | RW |
| `0020` | Humidity | uint16, 0.01 % | R |
| `0021` | Outdoor temperature | int16, 0.01 °C | R |
| `0022` | HVAC error code | uint8 | R |
| `0030` | Indoor coil temperature | int16, 0.01 °C | R |
| `0031` | Outdoor coil temperature | int16, 0.01 °C | R |
| `0032` | Outdoor defrost temperature | int16, 0.01 °C | R |
| `0033` | Outdoor in-air temperature | int16, 0.01 °C | R |
| `0034` | Outdoor out-air temperature | int16, 0.01 °C | R |
| `0035` | Power | uint16, W | R |
| `0036` | Compressor frequency | uint16, Hz | R |
| `0037` | Compressor current | uint16, 0.1 A | R |
| `0038` | Expansion valve opening | uint16, 0–4095 = 0–100 % | R |
| `0040` | Outdoor fan status | enum8: 0=off, 1=on, 2=unavailable | R |
| `0041` | Defrost status | same | R |
| `0042` | Compressor status | same | R |
| `0043` | Indoor fan status | same | R |
| `0044` | Four-way valve status | same | R |
| `0045` | Indoor electric heating status | same | R |
| `0050` | Active alarm count | uint8, `FF`=unavailable | R |
| `0051` | Active alarms | bitmap64, alarm code N = bit N | R |
| `0052` | Alarm-change sequence | uint32, wraps | R |
| `0053` | Received valid-status sequence | uint32, wraps | R |
| `0060` | Appliance name | character string, ≤8 bytes | R |
| `0061` | Protocol version | character string, ≤8 bytes | R |
| `0062` | Software version | character string, ≤8 bytes | R |
| `0063` | Hardware version | character string, ≤8 bytes | R |
| `0064` | Last valid raw status | octet string, ≤240 bytes, includes subcommand | R |
| `0065` | Last custom-reply frame type | uint8 | R |
| `0066` | Last custom-reply payload | octet string, ≤240 bytes | R |
| `0067` | Custom-reply sequence | uint32, wraps | R |

IDs are hexadecimal. Types use standard ZCL encodings and little-endian numeric
values. This includes the alarm bitmap: raw UART byte 7 bit 0 becomes ZCL bit 0.
An unknown alarm count invalidates the retained bitmap; do not interpret it as
currently confirmed when offline. Version/name attributes retain the last learned
values. SmartAir2 has no upstream extended sensors/alarms/metadata; those values
remain unavailable/uninitialized. hOn-only writable attributes are omitted on
SmartAir2; steri-clean and Eco are omitted in single mode. All other controls become
read-only in monitor mode (except protocol reset).

Unavailable measured temperatures use `0x8000`, uint16 sensors `0xFFFF`, uint8
error/count `0xFF`, binary diagnostics `2`. Alarm snapshots expire after 120 s
without an alarm reply/report. Last confirmed climate control values
are retained offline; consult UART-online. Extended telemetry expires after 60 s.
All sequences reset on reboot; they indicate snapshots, not durable event logs.

Vertical values: `1=health-up, 2=max-up, 3=health-down, 4=up, 6=center, 8=down,
10=max-down, 12=auto, 14=auto-special`. Horizontal: `0=center, 3=max-left, 4=left,
5=right, 6=max-right, 7=auto`. Non-auto positions are remembered during the current
session and reused when disabling swing. `auto-special` also counts as vertical
swing. Actual supported angles depend on the AC.

## Private commands

Client-to-server, cluster-specific commands on `0xFC00`:

- **`00` Poll**, no payload. Queues an immediate status request; also allowed
  offline/monitor-only. Protocol handshake/cooldown may delay actual transmission.
- **`01` Custom message**, payload `A5 FRAME_TYPE LENGTH DATA...`. `DATA` is a
  ZCL octet string: 1-byte length followed by up to 240 bytes of raw Haier payload,
  including any subcommand. `A5` is a required acknowledgement marker, not an
  authentication mechanism. Standard Zigbee network security still applies.
  Requires online UART and non-monitor mode. A successful ZCL default response
  only means queued; watch custom-reply sequence/type/payload or native events.

**Custom UART commands are expert-only and can modify or damage appliance
settings.** They are not retried. A valid status must be received again before
ordinary controls. Converter example (a status query, not a destructive command):

```json
{"custom_message":"01:4d01:YES"}
```

Basic MQTT examples: `{"ac_power":"ON"}`, `{"system_mode":"dry"}`, `{"system_mode":"fan_only"}`,
`{"occupied_cooling_setpoint":24}`, `{"fan_mode":"medium"}`,
`{"swing_vertical":true,"swing_horizontal":false}`, `{"preset":"boost"}`,
`{"preset":"sleep"}`, `{"quiet":true}`, `{"eco":true}`, `{"display":false}`,
`{"self_clean":true}` (protocol restrictions above apply).

Basic position examples: `{"vertical_airflow":"up"}`, `{"horizontal_airflow":"left"}`.
These can be combined, e.g. `{"vertical_airflow":"down","horizontal_airflow":"center"}`.

Full-profile MQTT examples: `{"steri_clean":true}`,
`{"reset_protocol":true}`, `{"poll":true}`.

## Reporting and coordination

The supplied converter binds thermostat/fan/private clusters, reads capabilities
and the initial mode/target/fan, and configures the selected profile's reporting.
Basic includes everyday control/cleaning feedback but does not read or configure
room-temperature (unless opted in) or advanced sensors. Full adds optional
attributes. Private reports use a 1 s minimum and 300 s maximum interval.
Raw status/custom payloads and per-status sequence reporting are **opt-in** to
avoid flooding the network or requiring fragmented reports. GET remains available;
after custom-reply sequence changes, GET the reply type and payload. Private
cluster reports reflect the firmware's 1-second publication task, not every UART
packet/event. Configure raw reporting explicitly only if your coordinator handles
large attributes correctly.

Changing protocol, capability masks, or control method can alter the attribute
set and converter exposes. Reboot firmware and reconfigure/re-interview the device;
some coordinators may require removal/re-pairing. Model changes additionally
require updating any matching external-converter model list.
