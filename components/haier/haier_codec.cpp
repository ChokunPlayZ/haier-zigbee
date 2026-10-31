#include "haier_codec.hpp"
#include <cstring>

namespace haier {
namespace {
void set_bit(uint8_t &byte, uint8_t mask, bool on) {
    byte = on ? byte | mask : byte & ~mask;
}

bool decode_mode(haier_variant_t variant, uint8_t raw, ac_mode_t &mode) {
    if (raw == 0) mode = AC_AUTO;
    else if (raw == 1) mode = AC_COOL;
    else if (raw == (variant == HAIER_HON ? 4 : 2)) mode = AC_HEAT;
    else if (raw == (variant == HAIER_HON ? 6 : 3)) mode = AC_FAN;
    else if (raw == (variant == HAIER_HON ? 2 : 4)) mode = AC_DRY;
    else return false;
    return true;
}

uint8_t encode_mode(haier_variant_t variant, int mode) {
    switch (mode) {
    case AC_COOL: return 1;
    case AC_HEAT: return variant == HAIER_HON ? 4 : 2;
    case AC_FAN: return variant == HAIER_HON ? 6 : 3;
    case AC_DRY: return variant == HAIER_HON ? 2 : 4;
    default: return 0;
    }
}
uint16_t be16(const uint8_t *p) { return (uint16_t(p[0]) << 8) | p[1]; }
uint8_t binary(uint8_t value) { return value < 2 ? value : 2; }
bool valid_vertical(int value) {
    switch (value) {
    case 1: case 2: case 3: case 4: case 6: case 8: case 10: case 12: case 14: return true;
    default: return false;
    }
}
bool valid_horizontal(int value) { return value == 0 || (value >= 3 && value <= 7); }
ac_swing_t decode_swing(haier_variant_t variant, const uint8_t *p, bool alternative) {
    if (variant == HAIER_HON)
        return static_cast<ac_swing_t>(((p[1] & 15) == 12 || (p[1] & 15) == 14 ? 1 : 0) |
                                       ((p[7] & 7) == 7 ? 2 : 0));
    return alternative ? static_cast<ac_swing_t>(p[15]) : p[15] ? AC_SWING_BOTH : static_cast<ac_swing_t>(
        ((p[19] & 0x10) ? 1 : 0) | ((p[19] & 8) ? 2 : 0));
}
}

ac_command_t resolve_swing_command(const ac_command_t &c, ac_swing_t current) {
    if (c.kind != AC_CMD_SWING_VERTICAL && c.kind != AC_CMD_SWING_HORIZONTAL) return c;
    const int axis = c.kind == AC_CMD_SWING_VERTICAL ? 1 : 2;
    return {AC_CMD_SWING, c.value ? current | axis : current & ~axis};
}

bool valid_command(const ac_command_t &c) {
    switch (c.kind) {
    case AC_CMD_POLL: case AC_CMD_TOGGLE: case AC_CMD_RESET_PROTOCOL: return c.value == 0;
    case AC_CMD_SELF_CLEAN: case AC_CMD_STERI_CLEAN: return c.value == 1;
    case AC_CMD_POWER: case AC_CMD_DISPLAY: case AC_CMD_HEALTH: case AC_CMD_QUIET: case AC_CMD_BEEPER:
    case AC_CMD_SWING_VERTICAL: case AC_CMD_SWING_HORIZONTAL: case AC_CMD_ECO:
        return c.value == 0 || c.value == 1;
    case AC_CMD_MODE: return c.value == AC_OFF || c.value == AC_AUTO || c.value == AC_COOL ||
                            c.value == AC_HEAT || c.value == AC_FAN || c.value == AC_DRY;
    case AC_CMD_TEMPERATURE: return c.value >= 1600 && c.value <= 3000 && c.value % 50 == 0;
    case AC_CMD_FAN: return c.value == AC_FAN_AUTO || c.value == AC_FAN_LOW ||
                           c.value == AC_FAN_MEDIUM || c.value == AC_FAN_HIGH;
    case AC_CMD_SWING: return c.value >= AC_SWING_OFF && c.value <= AC_SWING_BOTH;
    case AC_CMD_PRESET: return c.value >= AC_PRESET_NONE && c.value <= AC_PRESET_COMFORT;
    case AC_CMD_VERTICAL: return valid_vertical(c.value);
    case AC_CMD_HORIZONTAL: return valid_horizontal(c.value);
    default: return false;
    }
}

bool supported_command(haier_variant_t variant, const ac_options_t &o, const ac_command_t &c) {
    if (!valid_command(c) || (variant != HAIER_HON && variant != HAIER_SMARTAIR2)) return false;
    if (c.kind == AC_CMD_POLL || c.kind == AC_CMD_RESET_PROTOCOL) return true;
    if (o.control_method == AC_CONTROL_MONITOR) return false;
    if (c.kind == AC_CMD_MODE && !(o.supported_modes & (1U << c.value))) return false;
    if (c.kind == AC_CMD_SWING && !(o.supported_swings & (1U << c.value))) return false;
    if (c.kind == AC_CMD_PRESET) {
        if (!(o.supported_presets & (1U << c.value))) return false;
        if (c.value == (variant == HAIER_HON ? AC_PRESET_COMFORT : AC_PRESET_SLEEP)) return false;
    }
    if (variant == HAIER_SMARTAIR2) {
        if (c.kind == AC_CMD_QUIET || c.kind == AC_CMD_BEEPER || c.kind == AC_CMD_VERTICAL ||
            c.kind == AC_CMD_HORIZONTAL || c.kind == AC_CMD_SELF_CLEAN || c.kind == AC_CMD_STERI_CLEAN ||
            c.kind == AC_CMD_ECO) return false;
    } else if (o.control_method == AC_CONTROL_SINGLE) {
        if (c.kind == AC_CMD_STERI_CLEAN || c.kind == AC_CMD_ECO ||
            (c.kind == AC_CMD_TEMPERATURE && c.value % 100)) return false;
    }
    return true;
}

bool decode_status(haier_variant_t variant, const Layout &layout, const uint8_t *data,
                   size_t size, ac_state_t &state, std::vector<uint8_t> &control, bool alternative_swing) {
    if (!data || size < 2) return false;
    // 6Dxx: user-data/control replies; 7Dxx: extended/big-data replies.
    if ((data[0] != 0x6D && data[0] != 0x7D) || data[1] != 1 ||
        (variant != HAIER_HON && variant != HAIER_SMARTAIR2)) return false;
    ac_state_t next{};
    const uint8_t *p = data + 2;
    size_t control_size;
    if (variant == HAIER_HON) {
        if (layout.control_size < 10 || layout.sensors_size < 18 || layout.header_size > 32 ||
            layout.control_size > 64 || layout.sensors_size > 64 ||
            size < 2 + layout.header_size + layout.control_size + layout.sensors_size) return false;
        p += layout.header_size;
        const uint8_t *s = p + layout.control_size;
        if (!decode_mode(variant, p[2] >> 5, next.mode) || p[0] > 14) return false;
        next.power = p[5] & 1;
        next.target_temperature = 1600 + p[0] * 100 + ((p[4] & 4) ? 50 : 0);
        next.room_temperature = s[0] * 50;
        switch (p[2] & 7) {
        case 1: next.fan = AC_FAN_HIGH; break;
        case 2: next.fan = AC_FAN_MEDIUM; break;
        case 3: next.fan = AC_FAN_LOW; break;
        case 5: next.fan = AC_FAN_AUTO; break;
        default: return false;
        }
        next.display = p[4] & 2;
        next.health = p[5] & 2;
        next.quiet = p[5] & 0x10;
        next.eco = p[9] & 0x40;
        next.preset = p[5] & 8 ? AC_PRESET_BOOST : p[5] & 0x20 ? AC_PRESET_SLEEP :
                      p[4] & 1 ? AC_PRESET_AWAY : AC_PRESET_NONE;
        next.cleaning = p[4] & 0x80 ? AC_CLEAN_STERI : p[9] & 0x10 ? AC_CLEAN_SELF : AC_CLEAN_NONE;
        next.vertical = p[1] & 15;
        next.horizontal = p[7] & 7;
        if (s[1] <= 100) { next.humidity = s[1]; next.sensors_valid |= AC_SENSOR_HUMIDITY; }
        // Zero is used as an unimplemented outdoor sensor by many units.
        if (s[2]) { next.outdoor_temperature = (int(s[2]) - 64) * 100; next.sensors_valid |= AC_SENSOR_OUTDOOR; }
        next.error = s[4];
        next.swing = decode_swing(variant, p, alternative_swing);
        control_size = layout.control_size;
        const size_t base_size = 2 + layout.header_size + layout.control_size + layout.sensors_size;
        if (data[0] == 0x7D) {
            if (size < base_size + 14) return false;
            const uint8_t *b = data + base_size;
            next.sensors_valid |= AC_SENSOR_BIG_DATA;
            next.power_watts = be16(b);
            next.indoor_coil_temperature = b[2] * 50 - 2000;
            next.outdoor_out_air_temperature = (int(b[3]) - 64) * 100;
            next.outdoor_coil_temperature = (int(b[4]) - 64) * 100;
            // Use the defrost field, not upstream's accidental duplicate of coil temperature.
            next.outdoor_in_air_temperature = (int(b[5]) - 64) * 100;
            next.outdoor_defrost_temperature = (int(b[6]) - 64) * 100;
            next.compressor_frequency = b[7];
            next.compressor_current_tenths = be16(b + 8);
            next.outdoor_fan = binary(b[10] & 3);
            next.defrost = binary((b[10] >> 2) & 3);
            next.compressor = binary(b[11] & 3);
            next.indoor_fan = binary((b[11] >> 2) & 3);
            next.four_way_valve = binary((b[11] >> 4) & 3);
            next.indoor_electric_heating = binary(b[11] >> 6);
            next.expansion_valve = be16(b + 12);
        }
    } else {
        if (size != 26 || !decode_mode(variant, p[11], next.mode) || p[23] > 14 || p[13] > 3) return false;
        next.power = p[17] & 1;
        next.target_temperature = 1600 + p[23] * 100 + ((p[17] & 0x20) ? 50 : 0);
        next.room_temperature = p[1] * 100;
        constexpr ac_fan_t fans[] = {AC_FAN_HIGH, AC_FAN_MEDIUM, AC_FAN_LOW, AC_FAN_AUTO};
        next.fan = fans[p[13]];
        next.display = !(p[19] & 0x20);
        next.health = p[17] & 8;
        next.preset = p[19] & 2 ? AC_PRESET_BOOST : p[19] & 4 ? AC_PRESET_COMFORT :
                      p[17] & 0x40 ? AC_PRESET_AWAY : AC_PRESET_NONE;
        if (alternative_swing && p[15] > 3) return false;
        next.swing = decode_swing(variant, p, alternative_swing);
        control_size = 24;
    }
    if (next.target_temperature > 3000) return false;
    if (!next.power) next.mode = AC_OFF;
    next.valid = next.online = true;
    state = next;
    control.assign(p, p + control_size);
    return true;
}

bool encode_control(haier_variant_t variant, const ac_command_t &c,
                     const std::vector<uint8_t> &control, std::vector<uint8_t> &out, const ControlOptions &options) {
    if (!valid_command(c) || c.kind == AC_CMD_POLL ||
        (variant != HAIER_HON && variant != HAIER_SMARTAIR2) ||
        (variant == HAIER_HON ? control.size() < 10 : control.size() != 24)) return false;
    std::vector<uint8_t> p = control;
    const bool hon = variant == HAIER_HON;
    if (!hon && (c.kind == AC_CMD_QUIET || c.kind == AC_CMD_BEEPER || c.kind == AC_CMD_VERTICAL ||
        c.kind == AC_CMD_HORIZONTAL || c.kind == AC_CMD_SELF_CLEAN || c.kind == AC_CMD_STERI_CLEAN ||
        c.kind == AC_CMD_ECO)) return false;
    const size_t power_byte = hon ? 5 : 17;
    const bool fan_only = hon ? (p[2] >> 5) == 6 : p[11] == 3;
    const bool heat = hon ? (p[2] >> 5) == 4 : p[11] == 2;
    if (hon) {
        // Upstream clears byte 4 before control; retain known persistent flags,
        // but do not replay the steri-clean trigger from a status packet.
        p[4] &= 0x3F;
        p[9] &= ~0x90; // self-clean and accumulated-cleaning-time reset are one-shot actions
        set_bit(p[5], 0x80, !options.beeper);
    } else p[5] = 0; // status marker 0x7f is not a command
    switch (c.kind) {
    case AC_CMD_POWER: set_bit(p[power_byte], 1, c.value); break;
    case AC_CMD_TOGGLE: p[power_byte] ^= 1; break;
    case AC_CMD_MODE:
        set_bit(p[power_byte], 1, c.value != AC_OFF);
        if (c.value != AC_OFF) {
            const uint8_t mode = encode_mode(variant, c.value);
            if (hon) p[2] = (p[2] & 0x1F) | (mode << 5);
            else p[11] = mode;
            const int fan = c.value == AC_FAN ? options.fan_only_speed : options.climate_speed;
            const uint8_t raw_fan = fan == AC_FAN_HIGH ? (hon ? 1 : 0) : fan == AC_FAN_LOW ? (hon ? 3 : 2) :
                                    fan == AC_FAN_AUTO && c.value != AC_FAN ? (hon ? 5 : 3) : (hon ? 2 : 1);
            if (hon) p[2] = (p[2] & ~7) | raw_fan;
            else p[13] = raw_fan;
        }
        break;
    case AC_CMD_TEMPERATURE:
        p[hon ? 0 : 23] = c.value / 100 - 16;
        set_bit(p[hon ? 4 : 17], hon ? 4 : 0x20, c.value % 100 != 0);
        break;
    case AC_CMD_FAN: {
        if (fan_only && c.value == AC_FAN_AUTO) return false;
        uint8_t raw = c.value == AC_FAN_HIGH ? (hon ? 1 : 0) :
                      c.value == AC_FAN_MEDIUM ? (hon ? 2 : 1) :
                      c.value == AC_FAN_LOW ? (hon ? 3 : 2) : (hon ? 5 : 3);
        if (hon) p[2] = (p[2] & ~7) | raw;
        else p[13] = raw;
        break;
    }
    case AC_CMD_DISPLAY: set_bit(p[hon ? 4 : 19], hon ? 2 : 0x20, hon ? c.value : !c.value); break;
    case AC_CMD_HEALTH: set_bit(p[power_byte], hon ? 2 : 8, c.value); break;
    case AC_CMD_SWING: case AC_CMD_SWING_VERTICAL: case AC_CMD_SWING_HORIZONTAL: {
        const int swing = resolve_swing_command(c, decode_swing(variant, p.data(), options.alternative_swing)).value;
        if (hon) {
            if (c.kind != AC_CMD_SWING_HORIZONTAL)
                p[1] = (p[1] & 0xF0) | ((swing & 1) ? 12 : options.vertical);
            if (c.kind != AC_CMD_SWING_VERTICAL)
                p[7] = (p[7] & ~7) | ((swing & 2) ? 7 : options.horizontal);
        } else {
            p[15] = options.alternative_swing ? swing : swing == AC_SWING_BOTH ? 1 : 0;
            p[19] &= ~0x19;
            if (!options.alternative_swing && swing != AC_SWING_OFF && swing != AC_SWING_BOTH)
                p[19] |= 1 | ((swing & 1) ? 0x10 : 0) | ((swing & 2) ? 8 : 0);
        }
        break;
    }
    case AC_CMD_PRESET:
        if (c.value == (hon ? AC_PRESET_COMFORT : AC_PRESET_SLEEP) ||
            (c.value != AC_PRESET_NONE && !(p[power_byte] & 1)) ||
            (c.value == AC_PRESET_AWAY && !heat) ||
            (hon && c.value == AC_PRESET_BOOST && fan_only)) return false;
        if (hon) {
            p[5] &= ~0x28;
            set_bit(p[4], 1, c.value == AC_PRESET_AWAY);
            set_bit(p[5], 8, c.value == AC_PRESET_BOOST);
            set_bit(p[5], 0x20, c.value == AC_PRESET_SLEEP);
        } else {
            p[19] &= ~6;
            set_bit(p[17], 0x40, c.value == AC_PRESET_AWAY);
            set_bit(p[19], 2, c.value == AC_PRESET_BOOST);
            set_bit(p[19], 4, c.value == AC_PRESET_COMFORT);
        }
        break;
    case AC_CMD_QUIET:
        if (c.value && (!(p[5] & 1) || fan_only)) return false;
        set_bit(p[5], 0x10, c.value);
        break;
    case AC_CMD_BEEPER: set_bit(p[5], 0x80, !c.value); break;
    case AC_CMD_ECO: set_bit(p[9], 0x40, c.value); break;
    case AC_CMD_VERTICAL: p[1] = (p[1] & 0xF0) | c.value; break;
    case AC_CMD_HORIZONTAL: p[7] = (p[7] & ~7) | c.value; break;
    case AC_CMD_SELF_CLEAN: case AC_CMD_STERI_CLEAN:
        if ((control[4] & 0x80) || (control[9] & 0x10)) return false;
        p[0] = 6;
        p[1] = (p[1] & 0xF0) | AC_VERTICAL_CENTER;
        p[7] &= ~7;
        p[2] = (p[2] & 0x1F) | (2 << 5); // dry, 22 C, centered vanes
        p[5] = (p[5] & ~0x38) | 1;
        p[4] &= ~5;
        set_bit(p[4], 0x80, c.kind == AC_CMD_STERI_CLEAN);
        p[9] &= ~0x20; // light off
        set_bit(p[9], 0x10, c.kind == AC_CMD_SELF_CLEAN);
        break;
    default: return false;
    }
    if (!(p[power_byte] & 1)) {
        if (hon) { p[5] &= ~0x38; p[4] &= ~1; }
        else { p[19] &= ~6; p[17] &= ~0x40; }
    }
    if (hon) {
        if ((p[2] >> 5) == 6) p[5] &= ~0x18; // no boost/quiet in fan-only
        if ((p[2] >> 5) != 4) p[4] &= ~1; // 10 C away is heating-only
    } else if (p[11] != 2) p[17] &= ~0x40;
    out = std::move(p);
    return true;
}

bool plan_control(haier_variant_t variant, ac_control_method_t method, const ac_command_t &c,
                  const std::vector<uint8_t> &control, std::vector<ControlPacket> &out,
                  const ControlOptions &options) {
    if (method != AC_CONTROL_GROUP && method != AC_CONTROL_SINGLE) return false;
    std::vector<uint8_t> packet;
    if (!encode_control(variant, c, control, packet, options)) return false;
    std::vector<ControlPacket> plan;
    if (variant != HAIER_HON || method == AC_CONTROL_GROUP) {
        plan.push_back({uint16_t(variant == HAIER_HON ? 0x6001 : 0x4D5F), std::move(packet)});
    } else {
        if (c.kind == AC_CMD_STERI_CLEAN || c.kind == AC_CMD_ECO ||
            (c.kind == AC_CMD_TEMPERATURE && c.value % 100)) return false;
        auto add = [&](uint8_t id, uint8_t value) { plan.push_back({uint16_t(0x5D00 | id), {0, value}}); };
        add(0x16, (packet[5] >> 7) & 1); // feedback preference must accompany every command
        switch (c.kind) {
        case AC_CMD_POWER: case AC_CMD_TOGGLE: add(1, packet[5] & 1); break;
        case AC_CMD_MODE:
            if (c.value != AC_OFF) { add(4, packet[2] >> 5); add(5, packet[2] & 7); }
            add(1, packet[5] & 1);
            break;
        case AC_CMD_TEMPERATURE: add(2, packet[0]); break;
        case AC_CMD_FAN: add(5, packet[2] & 7); break;
        case AC_CMD_DISPLAY: add(9, (packet[4] >> 1) & 1); break;
        case AC_CMD_HEALTH: add(0x0B, (packet[5] >> 1) & 1); break;
        case AC_CMD_SWING: add(0x0C, packet[7] & 7); add(3, packet[1] & 15); break;
        case AC_CMD_SWING_VERTICAL: add(3, packet[1] & 15); break;
        case AC_CMD_SWING_HORIZONTAL: add(0x0C, packet[7] & 7); break;
        case AC_CMD_PRESET:
            add(0x1A, (packet[5] >> 3) & 1); add(0x1B, (packet[5] >> 5) & 1); add(0x0A, packet[4] & 1);
            break;
        case AC_CMD_QUIET: add(0x19, (packet[5] >> 4) & 1); break;
        case AC_CMD_BEEPER: break;
        case AC_CMD_VERTICAL: add(3, packet[1] & 15); break;
        case AC_CMD_HORIZONTAL: add(0x0C, packet[7] & 7); break;
        case AC_CMD_SELF_CLEAN: add(0x0D, 1); break;
        default: return false;
        }
        // Mode/power changes also remove incompatible presets and quiet state.
        if (c.kind == AC_CMD_MODE || c.kind == AC_CMD_POWER || c.kind == AC_CMD_TOGGLE) {
            if (!(packet[5] & 1) || (packet[2] >> 5) == 6) {
                add(0x19, 0); add(0x1A, 0);
            }
            if (!(packet[5] & 1)) add(0x1B, 0);
            if (!(packet[5] & 1) || (packet[2] >> 5) != 4) add(0x0A, 0);
        }
    }
    out = std::move(plan);
    return true;
}

bool decode_version(const uint8_t *data, size_t size, ac_diagnostics_t &d, bool &crc) {
    if (!data || size < 38) return false;
    auto text = [&](char *out, size_t offset) {
        for (size_t i = 0; i < 8; ++i) out[i] = data[offset + i] >= 32 && data[offset + i] <= 126 ? data[offset + i] : ' ';
        out[8] = 0;
        for (int i = 7; i >= 0 && out[i] == ' '; --i) out[i] = 0;
    };
    text(d.protocol_version, 0); text(d.software_version, 8);
    text(d.hardware_version, 19); text(d.appliance_name, 28);
    d.hardware_valid = true;
    crc = data[37] & 4;
    return true;
}

bool decode_alarms(const uint8_t *data, size_t size, ac_diagnostics_t &d) {
    if (!data || size < 10) return false;
    uint8_t count = 0;
    for (size_t i = 2; i < 10; ++i)
        for (unsigned bit = 0; bit < 8; ++bit) count += (data[i] >> bit) & 1;
    if (!d.alarms_valid || std::memcmp(d.active_alarms, data + 2, 8)) ++d.alarm_sequence;
    std::memcpy(d.active_alarms, data + 2, 8);
    d.alarm_count = count;
    d.alarms_valid = true;
    return true;
}

const char *alarm_message(unsigned code) {
    static const char *const messages[] = {
        "Outdoor module failure", "Outdoor defrost sensor failure", "Outdoor compressor exhaust sensor failure",
        "Outdoor EEPROM abnormality", "Indoor coil sensor failure", "Indoor-outdoor communication failure",
        "Power supply overvoltage protection", "Panel-indoor communication failure", "Outdoor compressor overheat protection",
        "Outdoor environmental sensor abnormality", "Full water protection", "Indoor EEPROM failure",
        "Outdoor out air sensor failure", "CBD-module communication failure", "Indoor DC fan failure", "Outdoor DC fan failure",
        "Door switch failure", "Dust filter cleaning reminder", "Water shortage protection", "Humidity sensor failure",
        "Indoor temperature sensor failure", "Manipulator limit failure", "Indoor PM2.5 sensor failure", "Outdoor PM2.5 sensor failure",
        "Indoor heating overload", "Outdoor AC current protection", "Outdoor compressor operation abnormality",
        "Outdoor DC current protection", "Outdoor no-load failure", "CT current abnormality", "Indoor cooling freeze protection",
        "High and low pressure protection", "Compressor out air temperature too high", "Outdoor evaporator sensor failure",
        "Outdoor cooling overload", "Water pump drainage failure", "Three-phase power supply failure", "Four-way valve failure",
        "External alarm/flow switch failure", "Temperature cutoff protection", "Different mode operation failure",
        "Electronic expansion valve failure", "Dual heat source sensor Tw failure", "Wired controller communication failure",
        "Indoor unit address duplication", "50Hz zero crossing failure", "Outdoor unit failure", "Formaldehyde sensor failure",
        "VOC sensor failure", "CO2 sensor failure", "Firewall failure"
    };
    return code < sizeof(messages) / sizeof(messages[0]) ? messages[code] : "Unknown alarm";
}
}
