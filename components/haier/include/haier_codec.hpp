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

bool valid_command(const ac_command_t &command);
bool decode_status(haier_variant_t variant, const Layout &layout, const uint8_t *data,
                   size_t size, ac_state_t &state, std::vector<uint8_t> &control);
// Preserve unknown fields from the last confirmed status, never invent a control packet.
bool encode_control(haier_variant_t variant, const ac_command_t &command,
                    const std::vector<uint8_t> &control, std::vector<uint8_t> &out);
}
