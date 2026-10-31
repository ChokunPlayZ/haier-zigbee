# Haier feature parity

Reference: `paveldn/haier-esphome` commit
`d747bed1d070503c203b21a384480444df2b8b85`. “Supported” means implemented and
host-tested, **not verified on every appliance or on physical Zigbee hardware**.
Protocol support never guarantees that a particular AC implements a feature.

The Zigbee2MQTT converter defaults to a **basic** Cool/Dry/Fan-only profile with fan speed,
independent swing axes and vane positions, Turbo/sleep presets, display light,
quiet, beeper, self-clean and
Eco where supported. Select `feature_profile: full` for heating, additional
controls and telemetry. Protocol/capability restrictions apply in both profiles.
See [basic/full profile setup](zigbee.md#basic-and-full-profiles).

| Upstream Haier feature | hOn | SmartAir2 | Native interface |
| --- | --- | --- | --- |
| Power on/off/toggle; climate modes | Yes | Yes | Standard thermostat, console; toggle in private cluster |
| Single target temperature, 16–30 °C | 0.5 °C group / 1 °C single | 0.5 °C | Standard heating/cooling attributes, console |
| Fan speeds and swing | Yes | Yes | Standard fan/private swing, console |
| Separate fan-only/climate speeds | Yes | Yes | Remembered from confirmed status during the current session |
| Display and health switches/actions | Yes | Yes | Private cluster, console |
| Presets | None, away, boost, sleep | None, away, boost, comfort | Private cluster, console |
| Quiet switch | Yes | No upstream support | Private cluster, console |
| Eco energy-saving flag | Group only | No known mapping | Private cluster, console; uses documented hOn `control[9]` bit 6 (zero-based), not away |
| Independent up/down and side-to-side swing switches | Yes | Yes | Private cluster, console; merge against confirmed state at execution |
| Beeper preference | Yes | No upstream support | Private cluster, console; local, applied to every control packet |
| Fixed vertical/horizontal airflow | Yes | No upstream support | Private cluster, console; remembered positions restored when disabling swing |
| Self-clean button/status | Yes | No upstream support | Private cluster, console |
| 56 °C steri-clean button/status | Group only, like upstream | No upstream support | Private cluster, console |
| Humidity and outdoor temperature | Yes | No upstream sensor support | Private cluster, console |
| Indoor coil, outdoor coil/defrost/in-air/out-air temperatures | Yes | No upstream support | Private cluster, console |
| Power, compressor frequency/current, expansion valve opening | Yes | No upstream support | Private cluster, console |
| Outdoor fan, defrost, compressor, indoor fan, four-way valve, electric heating diagnostics | Yes, including unavailable states | No upstream support | Private cluster, console |
| Cleaning status, appliance name, protocol version | Yes | No upstream support | Private cluster, console; software/hardware versions also exposed |
| Active alarms/count, alarm start/end | Yes, 64-bit bitmap; upstream's 51 descriptions | No upstream support | Private cluster, console logs, native events |
| Raw status callback | Yes | Yes | `AC_EVENT_STATUS`, private raw-status attribute, console |
| Custom message action | Yes | Yes | `ac_send_custom`, console with `YES`, private Zigbee command with acknowledgement |
| Reset protocol action | Yes | Yes | Private cluster, console; leaves network and saved settings intact |
| Monitor-only mode | Yes | Also supported here | Appliance writes rejected; polling/acknowledgements remain enabled |
| Single-parameter control | Yes | Not applicable | `options control single`, serial `0x5Dxx` plan |
| Alternative swing encoding | Not applicable | Yes | `options alternative-swing on` |
| Layout header/control/sensors sizes | Yes | Fixed upstream layout | `hon-layout H C S`; bounded to 32/64/64 bytes |
| Answer timeout; supported modes/swings/presets | Yes | Yes | Persistent `options`, capabilities advertised over Zigbee |

## Deliberate differences

- **No ESPHome runtime, YAML/lambda interpreter, native API, MQTT client, Wi-Fi,
  cloud, or ESPHome OTA.** Zigbee coordinators and ESP-IDF events replace these
  integration mechanisms. ESPHome example counters, restart switches, and generic
  ESPHome components are not Haier-protocol capabilities.
- Upstream's optional Wi-Fi signal/network-status reporting is inapplicable:
  this adapter has no Wi-Fi connection. It uses controller-device polling and
  does not invent a Wi-Fi RSSI or claim cloud connectivity. Zigbee LQI belongs
  to the coordinator, not the AC's Wi-Fi diagnostic field.
- Controls, cleaning, and requested climate state are **never replayed on boot**.
  Fixed vane positions/fan preferences are learned again from confirmed status;
  beeper defaults to enabled at boot. Unlike upstream preference restoration,
  display/health settings are not automatically reasserted after remote changes.
  Remote changes remain authoritative. This preserves the project's existing
  no-unsolicited-controls policy.
- Unsupported combinations fail rather than being rounded, silently ignored,
  or reported as successful: e.g. half-degree single-parameter setpoints,
  SmartAir2 sleep, hOn comfort, heating-only away in another mode, or steri-clean
  with single-parameter control. A queued command can become inapplicable before
  execution; it is rechecked against the then-confirmed packet and logged if rejected.
- Single-parameter mode includes the documented sleep parameter `0x1B`, which
  upstream's group implementation uses but its single-parameter queue omits.
- Eco extends upstream's public controls using its documented
  `energy_saving_status` flag. No single-parameter ID or SmartAir2 mapping is
  assumed. Actual appliance behavior still needs bench validation.
- Extended defrost temperature uses the actual defrost field. Upstream currently
  accidentally reads the outdoor coil field twice; that defect is not reproduced.
- Extended data is retained across normal status replies but expires after 60 s;
  no status for 30 s makes UART measurements unavailable and discards queued writes.
  A failed control/custom reply invalidates the control snapshot and queued writes
  until another valid status. No control or cleaning packet is automatically retried.
- Temperature presentation remains Celsius; protocol Fahrenheit/remote-lock and
  other undocumented fields are not exposed by upstream's public Haier controls
  either. Unknown persistent control bytes are retained, while one-shot cleaning
  and cleaning-time-reset bits are explicitly stripped from unrelated commands.

## Native automations

`main/ac_service.h` declares event base `AC_EVENTS` on the default ESP-IDF event
loop. Register with `esp_event_handler_register()` before starting the AC service
if startup notifications matter:

```c
static void on_ac(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (id == AC_EVENT_ALARM_START || id == AC_EVENT_ALARM_END) {
        const ac_alarm_event_t *alarm = data; // code and description
        // Queue application work here; do not retain this pointer.
    } else if (id == AC_EVENT_STATUS || id == AC_EVENT_CUSTOM_REPLY) {
        const ac_packet_event_t *packet = data; // frame_type, size, data[]
        // Payload excludes transport header/checksum/CRC; includes subcommand.
    }
}
```

Events copy their data and never block the UART task. A saturated event queue can
drop notifications (status-event drops are logged); current state, raw status,
alarm bitmap, and sequence counters remain available through the getters/private
cluster for resynchronization. Event consumers must keep handlers short. Initial
active alarms generate start events; reconnects may reannounce them. Zigbee alarm
bitmap/sequence reports permit coordinator-side automations; this is not an
exactly-once alarm event delivery service.

## Bench-validation checklist

1. Validate wiring, voltage, protocol, handshake/CRC, and actual packet layout.
2. Confirm remote-originated changes, unknown/offline values, and queue discard
   after UART loss; reconnect must not power on or replay cleaning.
3. Test ordinary group controls first. Use single control only if the AC needs it.
4. Verify optional presets, vane positions, beeper/quiet, and every diagnostic on
   the actual model. Disable extended polling if unsupported.
5. Test cleaning only under safe physical conditions and confirm end-of-cycle
   shutdown. Do not test arbitrary custom messages without understanding them.
6. Pair/reconfigure the coordinator; confirm standard/private reads, rejected
   writes, reporting, dynamic converter capabilities, and controller restarts.
