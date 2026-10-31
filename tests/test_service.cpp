#include <cassert>
#include <iostream>
#include "../main/ac_service.cpp"
#include "zigbee_thermostat.h"
#include "ezbee/zcl/cluster/custom.h"
#include "ezbee/zcl/cluster/thermostat_desc.h"

static ezb_zcl_custom_cluster_handlers_t thermostat_handlers;
ezb_err_t ezb_zcl_custom_cluster_handlers_register(const ezb_zcl_custom_cluster_handlers_t *handlers) {
    thermostat_handlers = *handlers;
    return EZB_ERR_NONE;
}

int64_t test_now_ms = 1000;
struct Event { int32_t id; std::vector<uint8_t> data; };
static std::vector<Event> events;
esp_err_t esp_event_post(esp_event_base_t, int32_t id, const void *data, size_t size, unsigned) {
    auto *p = static_cast<const uint8_t *>(data);
    events.push_back({id, {p, p + size}}); return ESP_OK;
}

static app_config_t settings() {
    app_config_t c{};
    c.protocol = HAIER_HON; c.tx_pin = 4; c.rx_pin = 5; c.baud = 9600;
    c.hon_control_size = 10; c.hon_sensors_size = 22;
    c.options = {AC_CONTROL_GROUP, false, true, 1000, 5000, AC_ALL_MODES, AC_ALL_SWINGS, AC_ALL_PRESETS};
    return c;
}

static std::vector<uint8_t> status_packet(bool big = false) {
    std::vector<uint8_t> data(34 + (big ? 14 : 0));
    data[0] = big ? 0x7D : 0x6D; data[1] = 1;
    data[2] = 8; data[3] = 6; data[4] = (1 << 5) | 5; data[6] = 6; data[7] = 1;
    data[12] = 49; data[13] = 50; data[14] = 89;
    if (big) { data[34] = 1; data[35] = 2; }
    return data;
}

static void test_service() {
    auto c = settings();
    assert(ac_service_start(&c) == ESP_OK);
    Aircon aircon;
    auto &protocol = *ProtocolHandler::last;
    assert(protocol.timeout_ms == 1000);
    assert(ac_submit({AC_CMD_POWER, 1}) == ESP_ERR_INVALID_STATE);
    assert(ac_submit({AC_CMD_BEEPER, 2}) == ESP_ERR_INVALID_ARG);
    assert(ac_send_custom(0, nullptr, 0) == ESP_ERR_INVALID_ARG);
    assert(ac_send_custom(1, nullptr, 241) == ESP_ERR_INVALID_ARG);
    test_now_ms += 2000; aircon.loop();
    assert(protocol.sent.back().get_frame_type() == FrameType::GET_DEVICE_VERSION);
    std::vector<uint8_t> version(38); version[37] = 4;
    assert(protocol.reply(FrameType::GET_DEVICE_VERSION_RESPONSE, version) == HandlerError::HANDLER_OK);
    test_now_ms += 2000; aircon.loop();
    assert(protocol.sent.back().get_frame_type() == FrameType::GET_DEVICE_ID && protocol.crcs.back());
    protocol.reply(FrameType::GET_DEVICE_ID_RESPONSE);
    test_now_ms += 2000; aircon.loop();
    assert(protocol.sent.back().get_sub_command() == 0x4DFE);
    protocol.reply(FrameType::STATUS, status_packet(true));
    assert(ac_get_state().online && ac_get_state().power_watts == 258);
    assert(ac_get_diagnostics().hardware_valid && ac_get_diagnostics().status_sequence == 1);
    assert(events.back().id == AC_EVENT_STATUS);
    aircon.loop();
    assert(protocol.sent.back().get_frame_type() == FrameType::GET_ALARM_STATUS);
    std::vector<uint8_t> alarm(10); alarm[9] = 1;
    protocol.reply(FrameType::GET_ALARM_STATUS_RESPONSE, alarm);
    assert(ac_get_diagnostics().alarm_count == 1 && events.back().id == AC_EVENT_ALARM_START);
    alarm[9] = 0;
    protocol.unsolicited(FrameType::ALARM_STATUS, alarm);
    assert(ac_get_diagnostics().alarm_count == 0 && events.back().id == AC_EVENT_ALARM_END && protocol.confirmations == 1);
    protocol.unsolicited(FrameType::STATUS, status_packet());
    assert(ac_get_state().power_watts == 258 && (ac_get_state().sensors_valid & AC_SENSOR_BIG_DATA));
    assert(ac_submit({AC_CMD_BEEPER, 0}) == ESP_OK);
    aircon.loop();
    assert(protocol.sent.back().get_sub_command() == 0x6001 && (protocol.sent.back().get_data()[5] & 0x80));
    assert(!ac_get_diagnostics().beeper);
    protocol.reply(FrameType::STATUS, status_packet());
    assert(ac_submit({AC_CMD_TEMPERATURE, 2200}) == ESP_OK);
    aircon.loop();
    assert(protocol.sent.back().get_data()[0] == 6 && ac_get_state().target_temperature == 2450);
    assert(ac_submit({AC_CMD_POWER, 1}) == ESP_OK); // queued request must be dropped on failure
    protocol.timeout();
    assert(!ac_get_state().online && commands->data.empty());
    assert(ac_submit({AC_CMD_POWER, 1}) == ESP_ERR_INVALID_STATE);
    aircon.loop(); protocol.reply(FrameType::STATUS, status_packet());
    assert(ac_get_state().online);
    uint8_t payload[] = {0x4D, 0x01};
    assert(ac_send_custom(1, payload, sizeof(payload)) == ESP_OK);
    aircon.loop(); protocol.reply(FrameType::STATUS, status_packet());
    assert(events.back().id == AC_EVENT_CUSTOM_REPLY && !ac_get_state().online);
    assert(ac_get_diagnostics().custom_reply_sequence == 1 && ac_get_diagnostics().custom_reply_type == 2);
    aircon.loop(); protocol.reply(FrameType::STATUS, status_packet());
    for (int i = 0; i < 8; ++i) assert(ac_submit({AC_CMD_TEMPERATURE, 2200}) == ESP_OK);
    assert(ac_submit({AC_CMD_TEMPERATURE, 2200}) == ESP_ERR_TIMEOUT);
    aircon.loop();
    assert(protocol.reply(FrameType::STATUS, {0x6D, 1}) == HandlerError::WRONG_MESSAGE_STRUCTURE);
    assert(commands->data.empty() && !ac_get_state().online);
    aircon.loop(); protocol.reply(FrameType::STATUS, status_packet());
    test_now_ms += 121000;
    protocol.unsolicited(FrameType::STATUS, status_packet());
    assert(ac_get_state().online && !(ac_get_state().sensors_valid & AC_SENSOR_BIG_DATA));
    assert(!ac_get_diagnostics().alarms_valid); // alarm freshness is independent of status freshness
    assert(ac_submit({AC_CMD_RESET_PROTOCOL, 0}) == ESP_OK);
    aircon.loop();
    assert(!ac_get_state().online && !ac_get_diagnostics().hardware_valid);
    vQueueDelete(commands); commands = nullptr;
}

static void test_single_failure_and_monitor() {
    auto c = settings(); c.options.control_method = AC_CONTROL_SINGLE;
    assert(ac_service_start(&c) == ESP_OK);
    Aircon aircon;
    auto &protocol = *ProtocolHandler::last;
    protocol.unsolicited(FrameType::STATUS, status_packet());
    assert(ac_submit({AC_CMD_TEMPERATURE, 2250}) == ESP_ERR_NOT_SUPPORTED);
    assert(ac_submit({AC_CMD_STERI_CLEAN, 1}) == ESP_ERR_NOT_SUPPORTED);
    assert(ac_submit({AC_CMD_ECO, 1}) == ESP_ERR_NOT_SUPPORTED);
    assert(ac_submit({AC_CMD_TEMPERATURE, 2200}) == ESP_OK);
    aircon.loop();
    assert(protocol.sent.back().get_sub_command() == 0x5D16);
    protocol.timeout(); aircon.loop();
    assert(protocol.sent.back().get_sub_command() != 0x5D02); // no remainder after timeout
    protocol.reply(FrameType::STATUS, status_packet());
    assert(ac_submit({AC_CMD_TEMPERATURE, 2200}) == ESP_OK);
    aircon.loop(); protocol.reply(FrameType::STATUS, status_packet()); aircon.loop();
    assert(protocol.sent.back().get_sub_command() == 0x5D02);
    protocol.reply(FrameType::STATUS, status_packet());
    test_now_ms += 31000;
    assert(!ac_get_state().online && ac_get_state().sensors_valid == 0);
    aircon.loop();
    assert(!ac_get_state().online && commands->data.empty());
    config.options.control_method = AC_CONTROL_MONITOR;
    protocol.unsolicited(FrameType::STATUS, status_packet());
    assert(ac_submit({AC_CMD_POWER, 0}) == ESP_ERR_NOT_SUPPORTED);
    assert(ac_send_custom(1, nullptr, 0) == ESP_ERR_NOT_SUPPORTED);
    assert(ac_submit({AC_CMD_POLL, 0}) == ESP_OK);
    assert(ac_submit({AC_CMD_RESET_PROTOCOL, 0}) == ESP_OK);
    vQueueDelete(commands); commands = nullptr;
}

static void test_smartair_service() {
    state = {}; diagnostics = {}; diagnostics.beeper = true;
    auto c = settings(); c.protocol = HAIER_SMARTAIR2; c.options.alternative_swing = true;
    assert(ac_service_start(&c) == ESP_OK);
    Aircon aircon;
    auto &protocol = *ProtocolHandler::last;
    test_now_ms += 2000; aircon.loop(); protocol.timeout();
    test_now_ms += 5000; aircon.loop();
    assert(protocol.sent.back().get_frame_type() == FrameType::CONTROL && protocol.sent.back().get_sub_command() == 0x4D01);
    std::vector<uint8_t> packet(26);
    packet[0] = 0x6D; packet[1] = 1; packet[3] = 25; packet[7] = 0x7F;
    packet[13] = 1; packet[15] = 3; packet[17] = 2; packet[19] = 1; packet[25] = 8;
    protocol.reply(FrameType::STATUS, packet);
    assert(ac_get_state().swing == AC_SWING_HORIZONTAL && ac_get_state().online);
    assert(ac_submit({AC_CMD_QUIET, 1}) == ESP_ERR_NOT_SUPPORTED);
    assert(ac_submit({AC_CMD_ECO, 1}) == ESP_ERR_NOT_SUPPORTED);
    assert(ac_submit({AC_CMD_PRESET, AC_PRESET_SLEEP}) == ESP_ERR_NOT_SUPPORTED);
    assert(ac_submit({AC_CMD_PRESET, AC_PRESET_COMFORT}) == ESP_OK);
    aircon.loop();
    assert(protocol.sent.back().get_sub_command() == 0x4D5F && (protocol.sent.back().get_data()[19] & 4));
    protocol.reply(FrameType::STATUS, packet);
    vQueueDelete(commands); commands = nullptr;
}

static void test_bidirectional_setpoints() {
    assert(zigbee_thermostat_register() == EZB_ERR_NONE);
    assert(thermostat_handlers.cluster_id == EZB_ZCL_CLUSTER_ID_THERMOSTAT);
    assert(thermostat_handlers.cluster_role == EZB_ZCL_CLUSTER_SERVER);
    auto check = thermostat_handlers.check_value_cb;
    assert(check);
    // These attributes alias one target: neither write may be constrained by the other.
    for (auto id : {EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_COOLING_SETPOINT_ID,
                    EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_HEATING_SETPOINT_ID}) {
        for (int16_t target = 1600; target <= 3000; target += 50)
            assert(check(id, 1, &target) == EZB_ZCL_STATUS_SUCCESS);
        for (int16_t target : {INT16_MIN, -1, 0, 1550, 1601, 2251, 3050, INT16_MAX})
            assert(check(id, 1, &target) == EZB_ZCL_STATUS_INVALID_VALUE);
        assert(check(id, 1, nullptr) == EZB_ZCL_STATUS_INVALID_VALUE);
    }
    for (unsigned raw = 0; raw <= 255; ++raw) {
        uint8_t mode = raw;
        bool valid = raw < 16 && (AC_ALL_MODES & (1U << raw));
        assert((check(EZB_ZCL_ATTR_THERMOSTAT_SYSTEM_MODE_ID, 1, &mode) == EZB_ZCL_STATUS_SUCCESS) == valid);
    }
    int16_t unknown = INT16_MIN;
    assert(check(EZB_ZCL_ATTR_THERMOSTAT_LOCAL_TEMPERATURE_ID, 1, &unknown) == EZB_ZCL_STATUS_SUCCESS);

    for (auto variant : {HAIER_HON, HAIER_SMARTAIR2}) {
        for (auto method : {AC_CONTROL_GROUP, AC_CONTROL_SINGLE}) {
            state = {}; diagnostics = {}; diagnostics.beeper = true;
            auto c = settings(); c.protocol = variant; c.options.control_method = method;
            assert(ac_service_start(&c) == ESP_OK);
            Aircon aircon;
            auto &protocol = *ProtocolHandler::last;
            auto packet = status_packet();
            if (variant == HAIER_SMARTAIR2) {
                packet.assign(26, 0);
                packet[0] = 0x6D; packet[1] = 1; packet[3] = 25;
                packet[13] = 1; packet[15] = 3; packet[19] = 1; packet[25] = 8;
            }
            protocol.unsolicited(FrameType::STATUS, packet);
            for (auto id : {EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_COOLING_SETPOINT_ID,
                            EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_HEATING_SETPOINT_ID}) {
                for (int16_t target : {2600, 2250, 2200, 1600, 3000, 2400}) {
                    if (variant == HAIER_HON && method == AC_CONTROL_SINGLE && target % 100) continue;
                    assert(check(id, 1, &target) == EZB_ZCL_STATUS_SUCCESS);
                    auto before = ac_get_state().target_temperature;
                    assert(ac_submit({AC_CMD_TEMPERATURE, target}) == ESP_OK);
                    aircon.loop();
                    if (variant == HAIER_HON && method == AC_CONTROL_SINGLE) {
                        assert(protocol.sent.back().get_sub_command() == 0x5D16);
                        protocol.reply(FrameType::STATUS, packet); aircon.loop();
                        assert(protocol.sent.back().get_sub_command() == 0x5D02);
                        assert(protocol.sent.back().get_data()[1] == target / 100 - 16);
                        packet[2] = target / 100 - 16; packet[6] &= ~4;
                    } else {
                        const auto &sent = protocol.sent.back();
                        assert(sent.get_sub_command() == (variant == HAIER_HON ? 0x6001 : 0x4D5F));
                        assert(sent.get_data()[variant == HAIER_HON ? 0 : 23] == target / 100 - 16);
                        std::copy(sent.get_data(), sent.get_data() + (variant == HAIER_HON ? 10 : 24), packet.begin() + 2);
                    }
                    assert(ac_get_state().target_temperature == before); // never optimistic
                    protocol.reply(FrameType::STATUS, packet);
                    assert(ac_get_state().target_temperature == target);
                }
            }
            vQueueDelete(commands); commands = nullptr;
        }
    }
}

static void test_queued_axis_controls() {
    state = {}; diagnostics = {}; diagnostics.beeper = true;
    auto c = settings();
    assert(ac_service_start(&c) == ESP_OK);
    Aircon aircon;
    auto &protocol = *ProtocolHandler::last;
    auto packet = status_packet();
    protocol.unsolicited(FrameType::STATUS, packet);
    aircon.loop();
    assert(protocol.sent.back().get_frame_type() == FrameType::GET_ALARM_STATUS);
    protocol.reply(FrameType::GET_ALARM_STATUS_RESPONSE, std::vector<uint8_t>(10));
    // Queue both before either has been confirmed; the second must preserve the first.
    assert(ac_submit({AC_CMD_SWING_VERTICAL, 1}) == ESP_OK);
    assert(ac_submit({AC_CMD_SWING_HORIZONTAL, 1}) == ESP_OK);
    for (auto expected : {AC_SWING_VERTICAL, AC_SWING_BOTH}) {
        aircon.loop();
        const auto &sent = protocol.sent.back();
        assert(sent.get_sub_command() == 0x6001);
        std::copy(sent.get_data(), sent.get_data() + 10, packet.begin() + 2);
        protocol.reply(FrameType::STATUS, packet);
        assert(ac_get_state().swing == expected);
    }
    assert(ac_submit({AC_CMD_SWING_VERTICAL, 0}) == ESP_OK);
    aircon.loop();
    const auto &sent = protocol.sent.back();
    assert(sent.get_data()[1] == AC_VERTICAL_CENTER && sent.get_data()[7] == AC_HORIZONTAL_AUTO);
    std::copy(sent.get_data(), sent.get_data() + 10, packet.begin() + 2);
    protocol.reply(FrameType::STATUS, packet);
    config.options.supported_swings = 5; // off/horizontal only
    assert(ac_submit({AC_CMD_SWING_VERTICAL, 1}) == ESP_ERR_NOT_SUPPORTED);
    assert(ac_submit({AC_CMD_SWING_HORIZONTAL, 0}) == ESP_OK);
    // Recheck the resulting combination at execution, after remote-originated changes.
    config.options.supported_swings = 11; // off/vertical/both, but not horizontal alone
    packet[3] = AC_VERTICAL_AUTO;
    protocol.unsolicited(FrameType::STATUS, packet);
    assert(ac_submit({AC_CMD_SWING_VERTICAL, 0}) == ESP_ERR_NOT_SUPPORTED);
    aircon.loop(); // queued horizontal-off is valid and preserves vertical
    assert(protocol.sent.back().get_data()[1] == AC_VERTICAL_AUTO);
    assert(protocol.sent.back().get_data()[7] == AC_HORIZONTAL_CENTER);
    protocol.reply(FrameType::STATUS, packet);
    assert(ac_submit({AC_CMD_ECO, 1}) == ESP_OK);
    aircon.loop();
    assert(protocol.sent.back().get_data()[9] & 0x40);
    assert(!ac_get_state().eco);
    std::copy(protocol.sent.back().get_data(), protocol.sent.back().get_data() + 10, packet.begin() + 2);
    protocol.reply(FrameType::STATUS, packet);
    assert(ac_get_state().eco);
    packet[3] = AC_VERTICAL_AUTO; packet[9] = AC_HORIZONTAL_CENTER;
    protocol.unsolicited(FrameType::STATUS, packet);
    assert(ac_submit({AC_CMD_SWING_VERTICAL, 0}) == ESP_OK); // vertical -> off is allowed
    packet[9] = AC_HORIZONTAL_AUTO; // remote changes to both while the command waits
    protocol.unsolicited(FrameType::STATUS, packet);
    auto before = protocol.sent.size();
    aircon.loop();
    assert(protocol.sent.size() == before); // both -> horizontal would violate mask 11
    assert(ac_get_state().swing == AC_SWING_BOTH && commands->data.empty());
    vQueueDelete(commands); commands = nullptr;
}

int main() {
    test_service(); test_single_failure_and_monitor(); test_smartair_service();
    test_bidirectional_setpoints();
    test_queued_axis_controls();
    std::cout << "Haier service tests passed\n";
}
