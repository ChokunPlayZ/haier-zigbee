#include <algorithm>
#include <cassert>
#include <cstring>
#include <deque>
#include <iostream>
#include "haier_codec.hpp"
#include "protocol/haier_protocol.h"

using namespace haier_protocol;

static std::vector<uint8_t> fixture(haier_variant_t variant, haier::Layout layout = {}) {
    if (variant == HAIER_HON) {
        std::vector<uint8_t> data(2 + layout.header_size + layout.control_size + layout.sensors_size);
        data[0] = 0x6D; data[1] = 0x01;
        auto *p = data.data() + 2 + layout.header_size;
        p[0] = 8; p[1] = 6; p[2] = (1 << 5) | 5; p[4] = 6; p[5] = 1;
        p[layout.control_size] = 49; // 24.5 C
        p[layout.control_size + 1] = 50;
        p[layout.control_size + 2] = 89;
        return data;
    }
    std::vector<uint8_t> data(26);
    data[0] = 0x6D; data[1] = 0x01;
    auto *p = data.data() + 2;
    p[1] = 25; p[5] = 0x7F; p[11] = 1; p[13] = 3; p[17] = 1; p[23] = 8;
    return data;
}

static void test_codec(haier_variant_t variant) {
    haier::Layout layout;
    auto packet = fixture(variant);
    ac_state_t state{};
    std::vector<uint8_t> control, out;
    assert(haier::decode_status(variant, layout, packet.data(), packet.size(), state, control));
    assert(state.online && state.valid && state.power && state.mode == AC_COOL);
    assert(state.fan == AC_FAN_AUTO && state.display);
    assert(state.room_temperature == (variant == HAIER_HON ? 2450 : 2500));
    assert(state.target_temperature == (variant == HAIER_HON ? 2450 : 2400));

    // Every truncation must fail without modifying the last good state/control.
    auto old_control = control;
    for (size_t n = 0; n < packet.size(); ++n) {
        assert(!haier::decode_status(variant, layout, packet.data(), n, state, control));
        assert(control == old_control && state.mode == AC_COOL);
    }
    for (int temp = 1600; temp <= 3000; temp += 50) {
        assert(haier::encode_control(variant, {AC_CMD_TEMPERATURE, temp}, control, out));
        auto response = packet;
        std::copy(out.begin(), out.end(), response.begin() + 2);
        ac_state_t updated;
        std::vector<uint8_t> next;
        assert(haier::decode_status(variant, layout, response.data(), response.size(), updated, next));
        assert(updated.target_temperature == temp);
        assert(updated.mode == state.mode && updated.fan == state.fan && updated.power == state.power);
    }
    for (auto mode : {AC_OFF, AC_AUTO, AC_COOL, AC_HEAT, AC_DRY, AC_FAN}) {
        assert(haier::encode_control(variant, {AC_CMD_MODE, mode}, control, out));
        auto response = packet;
        std::copy(out.begin(), out.end(), response.begin() + 2);
        ac_state_t updated;
        std::vector<uint8_t> next;
        assert(haier::decode_status(variant, layout, response.data(), response.size(), updated, next));
        assert(updated.mode == mode);
        if (mode == AC_FAN) assert(!haier::encode_control(variant, {AC_CMD_FAN, AC_FAN_AUTO}, next, out));
    }
    for (auto fan : {AC_FAN_AUTO, AC_FAN_LOW, AC_FAN_MEDIUM, AC_FAN_HIGH}) {
        assert(haier::encode_control(variant, {AC_CMD_FAN, fan}, control, out));
        auto response = packet;
        std::copy(out.begin(), out.end(), response.begin() + 2);
        ac_state_t updated;
        std::vector<uint8_t> next;
        assert(haier::decode_status(variant, layout, response.data(), response.size(), updated, next));
        assert(updated.fan == fan);
    }
    for (auto kind : {AC_CMD_POWER, AC_CMD_DISPLAY, AC_CMD_HEALTH}) {
        for (int on = 0; on < 2; ++on) {
            assert(haier::encode_control(variant, {kind, on}, control, out));
            auto response = packet;
            std::copy(out.begin(), out.end(), response.begin() + 2);
            ac_state_t updated;
            std::vector<uint8_t> next;
            assert(haier::decode_status(variant, layout, response.data(), response.size(), updated, next));
            assert((kind == AC_CMD_POWER ? updated.power : kind == AC_CMD_DISPLAY ? updated.display : updated.health) == !!on);
        }
    }
    for (int swing = 0; swing < 4; ++swing) {
        assert(haier::encode_control(variant, {AC_CMD_SWING, swing}, control, out));
        auto response = packet;
        std::copy(out.begin(), out.end(), response.begin() + 2);
        ac_state_t updated;
        std::vector<uint8_t> next;
        assert(haier::decode_status(variant, layout, response.data(), response.size(), updated, next));
        assert(updated.swing == swing);
    }
    assert(!haier::encode_control(variant, {AC_CMD_TEMPERATURE, 2351}, control, out));
    assert(!haier::encode_control(variant, {AC_CMD_TEMPERATURE, 1550}, control, out));
    assert(!haier::encode_control(variant, {AC_CMD_TEMPERATURE, 3050}, control, out));
    assert(!haier::encode_control(variant, {AC_CMD_MODE, 99}, control, out));
    assert(!haier::encode_control(variant, {AC_CMD_POWER, 2}, control, out));
    assert(!haier::encode_control(variant, {AC_CMD_POWER, 1}, {}, out));
    assert(control == old_control); // encoders must not change the confirmed packet
}

class MemoryStream final : public ProtocolStream {
public:
    std::deque<uint8_t> rx;
    std::vector<uint8_t> tx;
    size_t available() noexcept override { return rx.size(); }
    size_t read_array(uint8_t *data, size_t len) noexcept override {
        const size_t n = std::min(len, rx.size());
        for (size_t i = 0; i < n; ++i) { data[i] = rx.front(); rx.pop_front(); }
        return n;
    }
    void write_array(const uint8_t *data, size_t len) noexcept override { tx.insert(tx.end(), data, data + len); }
};

static void test_transport(bool crc) {
    MemoryStream stream;
    ProtocolHandler protocol(stream);
    bool received = false;
    const uint8_t payload[] = {0x6D, 0x01, 0xFF, 0x55, 0x00, 0xFF};
    protocol.set_message_handler(FrameType::STATUS, [&](FrameType, const uint8_t *data, size_t size) {
        assert(size == sizeof(payload) && !memcmp(data, payload, size));
        received = true;
        protocol.send_answer(HaierMessage(FrameType::CONFIRM));
        return HandlerError::HANDLER_OK;
    });
    HaierFrame frame(static_cast<uint8_t>(FrameType::STATUS), payload, sizeof(payload), crc);
    std::vector<uint8_t> wire(frame.get_buffer_size());
    assert(frame.fill_buffer(wire.data(), wire.size()) == wire.size());
    // Corrupt data must fail checksum/CRC, then recover on a valid frame.
    auto damaged = wire;
    damaged[10] ^= 1;
    for (auto byte : damaged) { stream.rx.push_back(byte); protocol.loop(); }
    assert(!received);
    if (crc) {
        auto bad_crc = wire;
        bad_crc.back() ^= 1; // checksum is still valid; CRC must reject it independently
        for (auto byte : bad_crc) { stream.rx.push_back(byte); protocol.loop(); }
        assert(!received);
    }
    // Feed the valid frame one byte at a time, including byte stuffing.
    for (auto byte : wire) { stream.rx.push_back(byte); protocol.loop(); }
    for (unsigned i = 0; i < 4; ++i) protocol.loop();
    assert(received && !stream.tx.empty());
}

static void test_extended_hon() {
    haier::Layout layout{3, 14, 24};
    auto packet = fixture(HAIER_HON, layout);
    packet[2 + 3 + 13] = 0xA5; // unknown extension must survive control
    ac_state_t state;
    std::vector<uint8_t> control, out;
    assert(haier::decode_status(HAIER_HON, layout, packet.data(), packet.size(), state, control));
    assert(haier::encode_control(HAIER_HON, {AC_CMD_TEMPERATURE, 2100}, control, out));
    assert(out.size() == 14 && out[13] == 0xA5);
    packet[0] = 0x00;
    assert(!haier::decode_status(HAIER_HON, layout, packet.data(), packet.size(), state, control));
    assert(!haier::decode_status(HAIER_HON, {0, 9, 22}, packet.data(), packet.size(), state, control));
}

static ac_state_t round_trip(haier_variant_t variant, ac_command_t command, std::vector<uint8_t> packet,
                             haier::ControlOptions options = {}) {
    ac_state_t state{};
    std::vector<uint8_t> control, out, next;
    assert(haier::decode_status(variant, {}, packet.data(), packet.size(), state, control, options.alternative_swing));
    assert(haier::encode_control(variant, command, control, out, options));
    std::copy(out.begin(), out.end(), packet.begin() + 2);
    assert(haier::decode_status(variant, {}, packet.data(), packet.size(), state, next, options.alternative_swing));
    return state;
}

static void test_presets_and_cleaning() {
    for (auto variant : {HAIER_HON, HAIER_SMARTAIR2}) {
        auto packet = fixture(variant);
        // Heating makes the away preset available; protocols have distinct preset sets.
        if (variant == HAIER_HON) packet[4] = (4 << 5) | 5;
        else packet[13] = 2;
        for (auto preset : {AC_PRESET_NONE, AC_PRESET_AWAY, AC_PRESET_BOOST,
                            variant == HAIER_HON ? AC_PRESET_SLEEP : AC_PRESET_COMFORT}) {
            assert(round_trip(variant, {AC_CMD_PRESET, preset}, packet).preset == preset);
        }
        ac_state_t state{};
        std::vector<uint8_t> control, out{0xAA};
        assert(haier::decode_status(variant, {}, packet.data(), packet.size(), state, control));
        assert(!haier::encode_control(variant, {AC_CMD_PRESET, variant == HAIER_HON ? AC_PRESET_COMFORT : AC_PRESET_SLEEP}, control, out));
        assert(out == std::vector<uint8_t>{0xAA}); // rejection is transactional
        auto off = round_trip(variant, {AC_CMD_POWER, 0}, packet);
        assert(!off.power && off.preset == AC_PRESET_NONE);
        assert(!round_trip(variant, {AC_CMD_TOGGLE, 0}, packet).power);
    }
    auto packet = fixture(HAIER_HON);
    assert(round_trip(HAIER_HON, {AC_CMD_QUIET, 1}, packet).quiet);
    assert(round_trip(HAIER_HON, {AC_CMD_QUIET, 0}, packet).quiet == false);
    for (auto kind : {AC_CMD_SELF_CLEAN, AC_CMD_STERI_CLEAN}) {
        auto state = round_trip(HAIER_HON, {kind, 1}, packet);
        assert(state.cleaning == (kind == AC_CMD_SELF_CLEAN ? AC_CLEAN_SELF : AC_CLEAN_STERI));
        assert(state.power && state.mode == AC_DRY && state.target_temperature == 2200);
        assert(state.swing == AC_SWING_OFF && state.vertical == AC_VERTICAL_CENTER && state.horizontal == AC_HORIZONTAL_CENTER);
    }
    // Never replay one-shot triggers/cleaning-time reset copied from a status packet.
    packet[6] |= 0x80;
    packet[11] |= 0x90;
    auto state = round_trip(HAIER_HON, {AC_CMD_TEMPERATURE, 2300}, packet);
    assert(state.cleaning == AC_CLEAN_NONE);
    std::vector<uint8_t> control, out;
    assert(haier::decode_status(HAIER_HON, {}, packet.data(), packet.size(), state, control));
    assert(!haier::encode_control(HAIER_HON, {AC_CMD_SELF_CLEAN, 1}, control, out));
    haier::ControlOptions quiet;
    quiet.beeper = false;
    assert(haier::encode_control(HAIER_HON, {AC_CMD_TEMPERATURE, 2300}, control, out, quiet));
    assert(out[5] & 0x80);
    assert(!(out[9] & 0x90));
    assert(haier::encode_control(HAIER_HON, {AC_CMD_BEEPER, 1}, control, out, quiet));
    assert(!(out[5] & 0x80));
}

static void test_airflow_and_options() {
    auto hon = fixture(HAIER_HON);
    for (int position : {1, 2, 3, 4, 6, 8, 10, 12, 14}) {
        for (int horizontal : {0, 4, 7}) {
            auto packet = hon;
            packet[9] = horizontal;
            auto state = round_trip(HAIER_HON, {AC_CMD_VERTICAL, position}, packet);
            assert(state.vertical == position && state.horizontal == horizontal);
            assert((state.swing & 1) == (position == 12 || position == 14));
            assert(!!(state.swing & 2) == (horizontal == 7));
        }
    }
    for (int position : {0, 3, 4, 5, 6, 7}) {
        for (int vertical : {4, 6, 12, 14}) {
            auto packet = hon;
            packet[3] = vertical;
            auto state = round_trip(HAIER_HON, {AC_CMD_HORIZONTAL, position}, packet);
            assert(state.horizontal == position && state.vertical == vertical);
            assert(!!(state.swing & 2) == (position == 7));
            assert((state.swing & 1) == (vertical == 12 || vertical == 14));
        }
    }
    haier::ControlOptions options;
    options.vertical = AC_VERTICAL_DOWN; options.horizontal = AC_HORIZONTAL_LEFT;
    auto state = round_trip(HAIER_HON, {AC_CMD_SWING, AC_SWING_OFF}, hon, options);
    assert(state.vertical == AC_VERTICAL_DOWN && state.horizontal == AC_HORIZONTAL_LEFT);
    options.fan_only_speed = AC_FAN_LOW; options.climate_speed = AC_FAN_HIGH;
    assert(round_trip(HAIER_HON, {AC_CMD_MODE, AC_FAN}, hon, options).fan == AC_FAN_LOW);
    assert(round_trip(HAIER_HON, {AC_CMD_MODE, AC_HEAT}, hon, options).fan == AC_FAN_HIGH);
    options.alternative_swing = true;
    for (int swing = 0; swing < 4; ++swing)
        assert(round_trip(HAIER_SMARTAIR2, {AC_CMD_SWING, swing}, fixture(HAIER_SMARTAIR2), options).swing == swing);

    ac_options_t caps{AC_CONTROL_GROUP, false, true, 1000, 5000, AC_ALL_MODES, AC_ALL_SWINGS, AC_ALL_PRESETS};
    for (auto variant : {HAIER_HON, HAIER_SMARTAIR2}) {
        for (auto kind : {AC_CMD_POWER, AC_CMD_DISPLAY, AC_CMD_HEALTH})
            assert(haier::supported_command(variant, caps, {kind, 1}));
        assert(haier::supported_command(variant, caps, {AC_CMD_SELF_CLEAN, 1}) == (variant == HAIER_HON));
        assert(haier::supported_command(variant, caps, {AC_CMD_PRESET, AC_PRESET_SLEEP}) == (variant == HAIER_HON));
        assert(haier::supported_command(variant, caps, {AC_CMD_PRESET, AC_PRESET_COMFORT}) == (variant == HAIER_SMARTAIR2));
    }
    caps.supported_modes &= ~(1U << AC_HEAT); caps.supported_swings = 1; caps.supported_presets = 1;
    assert(!haier::supported_command(HAIER_HON, caps, {AC_CMD_MODE, AC_HEAT}));
    assert(!haier::supported_command(HAIER_HON, caps, {AC_CMD_SWING, AC_SWING_BOTH}));
    assert(!haier::supported_command(HAIER_HON, caps, {AC_CMD_PRESET, AC_PRESET_BOOST}));
    caps.control_method = AC_CONTROL_MONITOR;
    assert(!haier::supported_command(HAIER_HON, caps, {AC_CMD_POWER, 0}));
    assert(haier::supported_command(HAIER_HON, caps, {AC_CMD_POLL, 0}));
    assert(haier::supported_command(HAIER_HON, caps, {AC_CMD_RESET_PROTOCOL, 0}));
    caps.control_method = AC_CONTROL_SINGLE;
    assert(!haier::supported_command(HAIER_HON, caps, {AC_CMD_STERI_CLEAN, 1}));
    assert(!haier::supported_command(HAIER_HON, caps, {AC_CMD_TEMPERATURE, 2450}));
    assert(haier::supported_command(HAIER_HON, caps, {AC_CMD_TEMPERATURE, 2400}));
}

static void test_single_parameters() {
    auto packet = fixture(HAIER_HON);
    ac_state_t state{};
    std::vector<uint8_t> control;
    std::vector<haier::ControlPacket> plan;
    assert(haier::decode_status(HAIER_HON, {}, packet.data(), packet.size(), state, control));
    assert(haier::plan_control(HAIER_HON, AC_CONTROL_SINGLE, {AC_CMD_TEMPERATURE, 2300}, control, plan));
    assert(plan.size() == 2 && plan[0].subcommand == 0x5D16 && plan[0].data == std::vector<uint8_t>({0, 0}));
    assert(plan[1].subcommand == 0x5D02 && plan[1].data == std::vector<uint8_t>({0, 7}));
    assert(haier::plan_control(HAIER_HON, AC_CONTROL_SINGLE, {AC_CMD_DISPLAY, 0}, control, plan));
    assert(plan[1].subcommand == 0x5D09 && plan[1].data[1] == 0);
    assert(haier::plan_control(HAIER_HON, AC_CONTROL_SINGLE, {AC_CMD_PRESET, AC_PRESET_SLEEP}, control, plan));
    assert(plan.size() == 4 && plan[2].subcommand == 0x5D1B && plan[2].data[1] == 1);
    assert(haier::plan_control(HAIER_HON, AC_CONTROL_SINGLE, {AC_CMD_SELF_CLEAN, 1}, control, plan));
    assert(plan.size() == 2 && plan[1].subcommand == 0x5D0D && plan[1].data[1] == 1);
    assert(!haier::plan_control(HAIER_HON, AC_CONTROL_SINGLE, {AC_CMD_TEMPERATURE, 2350}, control, plan));
    assert(!haier::plan_control(HAIER_HON, AC_CONTROL_SINGLE, {AC_CMD_STERI_CLEAN, 1}, control, plan));
    assert(!haier::plan_control(HAIER_HON, AC_CONTROL_SINGLE, {AC_CMD_ECO, 1}, control, plan));
    for (auto kind : {AC_CMD_SWING_VERTICAL, AC_CMD_SWING_HORIZONTAL}) {
        assert(haier::plan_control(HAIER_HON, AC_CONTROL_SINGLE, {kind, 1}, control, plan));
        assert(plan.size() == 2); // only the selected axis, plus feedback preference
        assert(plan[1].subcommand == (kind == AC_CMD_SWING_VERTICAL ? 0x5D03 : 0x5D0C));
        assert(plan[1].data[1] == (kind == AC_CMD_SWING_VERTICAL ? 12 : 7));
    }
    assert(!haier::plan_control(HAIER_HON, AC_CONTROL_MONITOR, {AC_CMD_POWER, 1}, control, plan));
    for (auto command : {ac_command_t{AC_CMD_MODE, AC_HEAT}, {AC_CMD_POWER, 0}, {AC_CMD_FAN, AC_FAN_LOW},
                         {AC_CMD_HEALTH, 1}, {AC_CMD_SWING, AC_SWING_BOTH}, {AC_CMD_QUIET, 1},
                         {AC_CMD_BEEPER, 0}, {AC_CMD_VERTICAL, AC_VERTICAL_UP}, {AC_CMD_HORIZONTAL, AC_HORIZONTAL_RIGHT}}) {
        assert(haier::plan_control(HAIER_HON, AC_CONTROL_SINGLE, command, control, plan));
        for (const auto &part : plan) assert((part.subcommand & 0xFF00) == 0x5D00 && part.data.size() == 2 && part.data[0] == 0);
    }
}

static void test_independent_swing_and_eco() {
    for (auto variant : {HAIER_HON, HAIER_SMARTAIR2}) {
        for (bool alternative : {false, true}) {
            haier::ControlOptions options;
            options.alternative_swing = alternative;
            options.vertical = AC_VERTICAL_DOWN; options.horizontal = AC_HORIZONTAL_LEFT;
            for (int initial = 0; initial < 4; ++initial) {
                auto packet = fixture(variant);
                ac_state_t state{};
                std::vector<uint8_t> control, out;
                assert(haier::decode_status(variant, {}, packet.data(), packet.size(), state, control, alternative));
                assert(haier::encode_control(variant, {AC_CMD_SWING, initial}, control, out, options));
                std::copy(out.begin(), out.end(), packet.begin() + 2);
                // Preserve auto-special and exact fixed positions on the untouched hOn axis.
                if (variant == HAIER_HON && (initial & 1)) packet[3] = AC_VERTICAL_AUTO_SPECIAL;
                for (auto kind : {AC_CMD_SWING_VERTICAL, AC_CMD_SWING_HORIZONTAL}) {
                    for (int on : {0, 1}) {
                        auto updated = round_trip(variant, {kind, on}, packet, options);
                        int axis = kind == AC_CMD_SWING_VERTICAL ? 1 : 2;
                        assert(updated.swing == (on ? initial | axis : initial & ~axis));
                        assert(haier::resolve_swing_command({kind, on}, static_cast<ac_swing_t>(initial)).value == updated.swing);
                        assert(updated.mode == AC_COOL && updated.power && updated.fan == AC_FAN_AUTO);
                        if (variant == HAIER_HON) {
                            if (kind == AC_CMD_SWING_HORIZONTAL) assert(updated.vertical == (packet[3] & 15));
                            else assert(updated.horizontal == (packet[9] & 7));
                        }
                    }
                    assert(!haier::valid_command({kind, 2}));
                }
            }
        }
    }
    auto packet = fixture(HAIER_HON);
    packet[11] = 0x0F; // unrelated persistent byte-9 flags must survive
    ac_state_t state{};
    std::vector<uint8_t> control, out;
    std::vector<haier::ControlPacket> plan;
    assert(haier::decode_status(HAIER_HON, {}, packet.data(), packet.size(), state, control));
    assert(haier::plan_control(HAIER_HON, AC_CONTROL_GROUP, {AC_CMD_ECO, 1}, control, plan));
    assert(plan.size() == 1 && plan[0].subcommand == 0x6001 && plan[0].data[9] == 0x4F);
    assert(!state.eco); // encoding never confirms a request
    assert(round_trip(HAIER_HON, {AC_CMD_ECO, 1}, packet).eco);
    packet[11] |= 0x40;
    assert(!round_trip(HAIER_HON, {AC_CMD_ECO, 0}, packet).eco);
    assert(round_trip(HAIER_HON, {AC_CMD_TEMPERATURE, 2300}, packet).eco);
    assert(!haier::valid_command({AC_CMD_ECO, 2}));
    ac_options_t caps{AC_CONTROL_GROUP, false, true, 1000, 5000, AC_ALL_MODES, AC_ALL_SWINGS, AC_ALL_PRESETS};
    assert(haier::supported_command(HAIER_HON, caps, {AC_CMD_ECO, 1}));
    assert(!haier::supported_command(HAIER_SMARTAIR2, caps, {AC_CMD_ECO, 1}));
    caps.control_method = AC_CONTROL_SINGLE;
    assert(!haier::supported_command(HAIER_HON, caps, {AC_CMD_ECO, 1}));
    caps.control_method = AC_CONTROL_MONITOR;
    assert(!haier::supported_command(HAIER_HON, caps, {AC_CMD_SWING_VERTICAL, 1}));
    assert(!haier::supported_command(HAIER_HON, caps, {AC_CMD_ECO, 1}));
}

static void test_big_data() {
    for (auto layout : {haier::Layout{}, haier::Layout{3, 14, 24}, haier::Layout{0, 10, 18}}) {
        auto packet = fixture(HAIER_HON, layout);
        packet[0] = 0x7D;
        size_t base = packet.size();
        const uint8_t big[] = {0x04, 0xD2, 89, 100, 90, 80, 70, 45, 0x01, 0x2C, 0x09, 0xE4, 0x08, 0x00};
        packet.insert(packet.end(), std::begin(big), std::end(big));
        ac_state_t state{};
        std::vector<uint8_t> control;
        assert(haier::decode_status(HAIER_HON, layout, packet.data(), packet.size(), state, control));
        assert(state.sensors_valid == (AC_SENSOR_HUMIDITY | AC_SENSOR_OUTDOOR | AC_SENSOR_BIG_DATA));
        assert(state.humidity == 50 && state.outdoor_temperature == 2500);
        assert(state.power_watts == 1234 && state.indoor_coil_temperature == 2450);
        assert(state.outdoor_out_air_temperature == 3600 && state.outdoor_coil_temperature == 2600);
        assert(state.outdoor_in_air_temperature == 1600 && state.outdoor_defrost_temperature == 600);
        assert(state.compressor_frequency == 45 && state.compressor_current_tenths == 300 && state.expansion_valve == 2048);
        assert(state.outdoor_fan == 1 && state.defrost == 2 && state.compressor == 0 && state.indoor_fan == 1);
        assert(state.four_way_valve == 2 && state.indoor_electric_heating == 2);
        auto confirmed = control;
        for (size_t n = 0; n < packet.size(); ++n) {
            assert(!haier::decode_status(HAIER_HON, layout, packet.data(), n, state, control));
            assert(control == confirmed && state.power_watts == 1234);
        }
        packet[0] = 0x6D;
        assert(haier::decode_status(HAIER_HON, layout, packet.data(), base, state, control));
        assert(!(state.sensors_valid & AC_SENSOR_BIG_DATA));
        packet[2 + layout.header_size + layout.control_size + 1] = 255;
        packet[2 + layout.header_size + layout.control_size + 2] = 0;
        assert(haier::decode_status(HAIER_HON, layout, packet.data(), base, state, control));
        assert(state.sensors_valid == 0);
    }
}

static void test_metadata_and_alarms() {
    ac_diagnostics_t diagnostics{};
    bool crc = false;
    uint8_t version[38]{};
    std::memcpy(version, "PROT1   SOFT1   ", 16);
    std::memcpy(version + 19, "HARD1   ", 8);
    std::memcpy(version + 28, "AC123456", 8);
    version[37] = 4;
    for (size_t n = 0; n < 38; ++n) assert(!haier::decode_version(version, n, diagnostics, crc));
    assert(!diagnostics.hardware_valid && !crc);
    assert(haier::decode_version(version, sizeof(version), diagnostics, crc));
    assert(crc && diagnostics.hardware_valid && !strcmp(diagnostics.protocol_version, "PROT1"));
    assert(!strcmp(diagnostics.hardware_version, "HARD1") && !strcmp(diagnostics.appliance_name, "AC123456"));
    uint8_t alarms[10] = {0, 0, 0x80, 0, 0, 0, 0, 0, 0, 1}; // alarms 63 and 0
    for (size_t n = 0; n < 10; ++n) assert(!haier::decode_alarms(alarms, n, diagnostics));
    assert(!diagnostics.alarms_valid);
    assert(haier::decode_alarms(alarms, 10, diagnostics));
    assert(diagnostics.alarm_count == 2 && diagnostics.alarm_sequence == 1);
    assert(haier::decode_alarms(alarms, 10, diagnostics) && diagnostics.alarm_sequence == 1);
    alarms[9] = 0;
    assert(haier::decode_alarms(alarms, 10, diagnostics) && diagnostics.alarm_sequence == 2 && diagnostics.alarm_count == 1);
    assert(!strcmp(haier::alarm_message(0), "Outdoor module failure"));
    assert(!strcmp(haier::alarm_message(50), "Firewall failure"));
    assert(!strcmp(haier::alarm_message(63), "Unknown alarm"));
}

int main() {
    test_codec(HAIER_HON);
    test_codec(HAIER_SMARTAIR2);
    test_extended_hon();
    test_transport(false);
    test_transport(true);
    test_presets_and_cleaning();
    test_airflow_and_options();
    test_single_parameters();
    test_independent_swing_and_eco();
    test_big_data();
    test_metadata_and_alarms();
    std::cout << "Haier codec and transport tests passed\n";
}
