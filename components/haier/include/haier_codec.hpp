#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>
#include "ac_types.h"

namespace haier {
struct Layout {
    size_t header_size = 0;
    size_t control_size = 10;
    size_t sensors_size = 22;
};

struct ControlOptions {
    bool alternative_swing = false;
    bool beeper = true;
    uint8_t vertical = AC_VERTICAL_CENTER;
    uint8_t horizontal = AC_HORIZONTAL_CENTER;
    uint8_t fan_only_speed = AC_FAN_MEDIUM;
    uint8_t climate_speed = AC_FAN_AUTO;
};

struct ControlPacket {
    uint16_t subcommand;
    std::vector<uint8_t> data;
};

bool valid_command(const ac_command_t &command);
// Resolve an axis toggle against confirmed state, not a coordinator's possibly stale cache.
ac_command_t resolve_swing_command(const ac_command_t &command, ac_swing_t current);
bool supported_command(haier_variant_t variant, const ac_options_t &options, const ac_command_t &command);
bool decode_status(haier_variant_t variant, const Layout &layout, const uint8_t *data,
                   size_t size, ac_state_t &state, std::vector<uint8_t> &control, bool alternative_swing = false);
// Preserve unknown fields from the last confirmed status, never invent a control packet.
bool encode_control(haier_variant_t variant, const ac_command_t &command,
                    const std::vector<uint8_t> &control, std::vector<uint8_t> &out,
                    const ControlOptions &options = {});
// Send serially; stop after any failed reply. Never retry cleaning triggers.
bool plan_control(haier_variant_t variant, ac_control_method_t method, const ac_command_t &command,
                  const std::vector<uint8_t> &control, std::vector<ControlPacket> &out,
                  const ControlOptions &options = {});
bool decode_version(const uint8_t *data, size_t size, ac_diagnostics_t &diagnostics, bool &crc);
bool decode_alarms(const uint8_t *data, size_t size, ac_diagnostics_t &diagnostics);
const char *alarm_message(unsigned code);
}
