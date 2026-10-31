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

int main() {
    test_codec(HAIER_HON);
    test_codec(HAIER_SMARTAIR2);
    test_extended_hon();
    test_transport(false);
    test_transport(true);
    std::cout << "Haier codec and transport tests passed\n";
}
