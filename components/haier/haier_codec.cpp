#include "haier_codec.hpp"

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
}

bool valid_command(const ac_command_t &c) {
    switch (c.kind) {
    case AC_CMD_POLL: return true;
    case AC_CMD_POWER: case AC_CMD_DISPLAY: case AC_CMD_HEALTH: return c.value == 0 || c.value == 1;
    case AC_CMD_MODE: return c.value == AC_OFF || c.value == AC_AUTO || c.value == AC_COOL ||
                            c.value == AC_HEAT || c.value == AC_FAN || c.value == AC_DRY;
    case AC_CMD_TEMPERATURE: return c.value >= 1600 && c.value <= 3000 && c.value % 50 == 0;
    case AC_CMD_FAN: return c.value == AC_FAN_AUTO || c.value == AC_FAN_LOW ||
                           c.value == AC_FAN_MEDIUM || c.value == AC_FAN_HIGH;
    case AC_CMD_SWING: return c.value >= AC_SWING_OFF && c.value <= AC_SWING_BOTH;
    default: return false;
    }
}

bool decode_status(haier_variant_t variant, const Layout &layout, const uint8_t *data,
                   size_t size, ac_state_t &state, std::vector<uint8_t> &control) {
    if (!data || size < 2) return false;
    // 6Dxx: user-data/control replies; 7Dxx: extended/big-data replies.
    if (data[0] != 0x6D && data[0] != 0x7D) return false;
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
        next.error = s[4];
        next.swing = static_cast<ac_swing_t>(((p[1] & 15) == 12 ? 1 : 0) |
                                           ((p[7] & 7) == 7 ? 2 : 0));
        control_size = layout.control_size;
    } else {
        if (size != 26 || !decode_mode(variant, p[11], next.mode) || p[23] > 14 || p[13] > 3) return false;
        next.power = p[17] & 1;
        next.target_temperature = 1600 + p[23] * 100 + ((p[17] & 0x20) ? 50 : 0);
        next.room_temperature = p[1] * 100;
        constexpr ac_fan_t fans[] = {AC_FAN_HIGH, AC_FAN_MEDIUM, AC_FAN_LOW, AC_FAN_AUTO};
        next.fan = fans[p[13]];
        next.display = !(p[19] & 0x20);
        next.health = p[17] & 8;
        next.swing = p[15] ? AC_SWING_BOTH : static_cast<ac_swing_t>(
            ((p[19] & 0x10) ? 1 : 0) | ((p[19] & 8) ? 2 : 0));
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
                    const std::vector<uint8_t> &control, std::vector<uint8_t> &out) {
    if (!valid_command(c) || c.kind == AC_CMD_POLL ||
        (variant == HAIER_HON ? control.size() < 10 : control.size() != 24)) return false;
    out = control;
    auto &p = out;
    const bool hon = variant == HAIER_HON;
    const size_t power_byte = hon ? 5 : 17;
    if (hon) {
        // Upstream clears byte 4 before control; retain known persistent flags,
        // but do not replay the steri-clean trigger from a status packet.
        p[4] &= 0x3F;
    } else p[5] = 0; // status marker 0x7f is not a command
    switch (c.kind) {
    case AC_CMD_POWER: set_bit(p[power_byte], 1, c.value); break;
    case AC_CMD_MODE:
        set_bit(p[power_byte], 1, c.value != AC_OFF);
        if (c.value != AC_OFF) {
            const uint8_t mode = encode_mode(variant, c.value);
            if (hon) p[2] = (p[2] & 0x1F) | (mode << 5);
            else p[11] = mode;
            if (c.value == AC_FAN) {
                if (hon && (p[2] & 7) == 5) p[2] = (p[2] & ~7) | 2;
                if (!hon && p[13] == 3) p[13] = 1;
            }
        }
        break;
    case AC_CMD_TEMPERATURE:
        p[hon ? 0 : 23] = c.value / 100 - 16;
        set_bit(p[hon ? 4 : 17], hon ? 4 : 0x20, c.value % 100 != 0);
        break;
    case AC_CMD_FAN: {
        const bool fan_only = hon ? (p[2] >> 5) == 6 : p[11] == 3;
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
    case AC_CMD_SWING:
        if (hon) {
            p[1] = (p[1] & 0xF0) | ((c.value & 1) ? 12 : 6);
            p[7] = (p[7] & ~7) | ((c.value & 2) ? 7 : 0);
        } else {
            p[15] = c.value == AC_SWING_BOTH ? 1 : 0;
            p[19] &= ~0x19;
            if (c.value != AC_SWING_OFF && c.value != AC_SWING_BOTH)
                p[19] |= 1 | ((c.value & 1) ? 0x10 : 0) | ((c.value & 2) ? 8 : 0);
        }
        break;
    default: return false;
    }
    if (!(p[power_byte] & 1)) {
        if (hon) p[5] &= ~0x28; // clear boost/sleep while off
        else p[19] &= ~6;
    }
    return true;
}
}
