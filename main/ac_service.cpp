#include "ac_service.h"
#include <algorithm>
#include <cstring>
#include <cstdio>

#include "driver/uart.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "haier_codec.hpp"
#include "protocol/haier_protocol.h"
#include "utils/haier_log.h"

using namespace haier_protocol;
static const char *TAG = "haier";
static constexpr uart_port_t AC_UART = UART_NUM_1;
static QueueHandle_t commands;
struct Request {
    ac_command_t command{};
    bool custom = false;
    uint8_t frame_type = 0;
    uint8_t size = 0;
    uint8_t data[AC_RAW_MAX]{};
};
ESP_EVENT_DEFINE_BASE(AC_EVENTS);
static portMUX_TYPE state_lock = portMUX_INITIALIZER_UNLOCKED;
static ac_state_t state;
static ac_diagnostics_t diagnostics = [] { ac_diagnostics_t d{}; d.beeper = true; return d; }();
static app_config_t config;
static int64_t now_ms() { return esp_timer_get_time() / 1000; }

ac_state_t ac_get_state() {
    portENTER_CRITICAL(&state_lock);
    ac_state_t result = state;
    portEXIT_CRITICAL(&state_lock);
    if (result.online && now_ms() - result.last_status_ms > 30000) result.online = false;
    if (!result.online) result.sensors_valid = 0;
    else if (now_ms() - result.last_big_data_ms > 60000) result.sensors_valid &= ~AC_SENSOR_BIG_DATA;
    return result;
}

ac_diagnostics_t ac_get_diagnostics() {
    portENTER_CRITICAL(&state_lock);
    ac_diagnostics_t result = diagnostics;
    portEXIT_CRITICAL(&state_lock);
    if (!ac_get_state().online || now_ms() - result.last_alarm_ms > 120000) result.alarms_valid = false;
    return result;
}

esp_err_t ac_submit(ac_command_t command) {
    if (!haier::valid_command(command)) return ESP_ERR_INVALID_ARG;
    if (!commands) return ESP_ERR_INVALID_STATE;
    if (!haier::supported_command(config.protocol, config.options, command)) return ESP_ERR_NOT_SUPPORTED;
    ac_state_t current = ac_get_state();
    if (!haier::supported_command(config.protocol, config.options, haier::resolve_swing_command(command, current.swing)))
        return ESP_ERR_NOT_SUPPORTED;
    if (command.kind != AC_CMD_POLL && command.kind != AC_CMD_RESET_PROTOCOL && !current.online) return ESP_ERR_INVALID_STATE;
    if (command.kind == AC_CMD_FAN && command.value == AC_FAN_AUTO && current.mode == AC_FAN)
        return ESP_ERR_INVALID_ARG;
    if ((command.kind == AC_CMD_SELF_CLEAN || command.kind == AC_CMD_STERI_CLEAN) && current.cleaning != AC_CLEAN_NONE)
        return ESP_ERR_INVALID_STATE;
    if (command.kind == AC_CMD_PRESET && command.value != AC_PRESET_NONE &&
        (!current.power || (command.value == AC_PRESET_AWAY && current.mode != AC_HEAT) ||
         (config.protocol == HAIER_HON && command.value == AC_PRESET_BOOST && current.mode == AC_FAN)))
        return ESP_ERR_INVALID_ARG;
    if (command.kind == AC_CMD_QUIET && command.value && (!current.power || current.mode == AC_FAN))
        return ESP_ERR_INVALID_ARG;
    Request request;
    request.command = command;
    return xQueueSend(commands, &request, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t ac_send_custom(uint8_t frame_type, const uint8_t *data, size_t size) {
    if (!frame_type || size > AC_RAW_MAX || (size && !data)) return ESP_ERR_INVALID_ARG;
    if (!commands || !ac_get_state().online) return ESP_ERR_INVALID_STATE;
    if (config.options.control_method == AC_CONTROL_MONITOR) return ESP_ERR_NOT_SUPPORTED;
    Request request;
    request.custom = true; request.frame_type = frame_type; request.size = size;
    if (size) std::memcpy(request.data, data, size);
    return xQueueSend(commands, &request, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
}

static void packet_event(ac_event_id_t id, FrameType type, const uint8_t *data, size_t size) {
    ac_packet_event_t event{};
    event.frame_type = static_cast<uint8_t>(type);
    event.size = std::min(size, size_t(AC_RAW_MAX));
    if (event.size) std::memcpy(event.data, data, event.size);
    // Never block the UART owner on automation consumers.
    if (esp_event_post(AC_EVENTS, id, &event, sizeof(event), 0) != ESP_OK) ESP_LOGW(TAG, "AC event queue full");
}

class UartStream final : public ProtocolStream {
public:
    size_t available() noexcept override {
        size_t count = 0;
        uart_get_buffered_data_len(AC_UART, &count);
        return count;
    }
    size_t read_array(uint8_t *data, size_t len) noexcept override {
        int count = uart_read_bytes(AC_UART, data, len, 0);
        return count > 0 ? count : 0;
    }
    void write_array(const uint8_t *data, size_t len) noexcept override {
        if (uart_write_bytes(AC_UART, data, len) != static_cast<int>(len)) ESP_LOGE(TAG, "UART write failed");
    }
};

class Aircon {
    UartStream stream_;
    ProtocolHandler protocol_{stream_};
    enum class Phase { Version, DeviceId, Status } phase_ = Phase::Version;
    bool crc_ = false;
    bool pending_ = false;
    int64_t next_request_ = 0;
    int64_t last_good_ = 0;
    int64_t next_alarm_ = 0;
    unsigned poll_count_ = 0;
    bool pending_custom_ = false;
    std::vector<uint8_t> control_;
    std::vector<haier::ControlPacket> plan_;
    size_t plan_index_ = 0;
    haier::ControlOptions control_options_;
    haier::Layout layout_{static_cast<size_t>(config.hon_header_size),
                          static_cast<size_t>(config.hon_control_size),
                          static_cast<size_t>(config.hon_sensors_size)};

    HandlerError status(const uint8_t *data, size_t size) {
        ac_state_t next{};
        if (!haier::decode_status(config.protocol, layout_, data, size, next, control_, config.options.alternative_swing)) {
            ESP_LOGW(TAG, "Unsupported status layout (%u bytes); check protocol/layout settings", (unsigned)size);
            return HandlerError::WRONG_MESSAGE_STRUCTURE;
        }
        ac_state_t previous = ac_get_state();
        if (next.sensors_valid & AC_SENSOR_BIG_DATA) next.last_big_data_ms = now_ms();
        else if (previous.sensors_valid & AC_SENSOR_BIG_DATA) {
            next.sensors_valid |= AC_SENSOR_BIG_DATA;
            next.last_big_data_ms = previous.last_big_data_ms;
            next.power_watts = previous.power_watts;
            next.indoor_coil_temperature = previous.indoor_coil_temperature;
            next.outdoor_out_air_temperature = previous.outdoor_out_air_temperature;
            next.outdoor_coil_temperature = previous.outdoor_coil_temperature;
            next.outdoor_in_air_temperature = previous.outdoor_in_air_temperature;
            next.outdoor_defrost_temperature = previous.outdoor_defrost_temperature;
            next.compressor_frequency = previous.compressor_frequency;
            next.compressor_current_tenths = previous.compressor_current_tenths;
            next.expansion_valve = previous.expansion_valve;
            next.outdoor_fan = previous.outdoor_fan; next.defrost = previous.defrost;
            next.compressor = previous.compressor; next.indoor_fan = previous.indoor_fan;
            next.four_way_valve = previous.four_way_valve;
            next.indoor_electric_heating = previous.indoor_electric_heating;
        }
        if (config.protocol == HAIER_HON) {
            if (haier::valid_command({AC_CMD_VERTICAL, next.vertical}) &&
                next.vertical != AC_VERTICAL_AUTO && next.vertical != AC_VERTICAL_AUTO_SPECIAL)
                control_options_.vertical = next.vertical;
            if (haier::valid_command({AC_CMD_HORIZONTAL, next.horizontal}) && next.horizontal != AC_HORIZONTAL_AUTO)
                control_options_.horizontal = next.horizontal;
        }
        if (next.mode == AC_FAN) {
            if (next.fan != AC_FAN_AUTO) control_options_.fan_only_speed = next.fan;
        } else if (next.power) control_options_.climate_speed = next.fan;
        next.last_status_ms = last_good_ = now_ms();
        portENTER_CRITICAL(&state_lock);
        state = next;
        ++diagnostics.status_sequence;
        diagnostics.raw_status_size = std::min(size, size_t(AC_RAW_MAX));
        std::memcpy(diagnostics.raw_status, data, diagnostics.raw_status_size);
        portEXIT_CRITICAL(&state_lock);
        phase_ = Phase::Status;
        packet_event(AC_EVENT_STATUS, FrameType::STATUS, data, size);
        if (previous.online && previous.cleaning != AC_CLEAN_NONE && next.cleaning == AC_CLEAN_NONE &&
            config.options.control_method != AC_CONTROL_MONITOR) {
            // Upstream powers down after a completed cleaning cycle, not after reconnect.
            ac_submit({AC_CMD_POWER, 0});
        }
        return HandlerError::HANDLER_OK;
    }

    HandlerError alarms(const uint8_t *data, size_t size) {
        ac_diagnostics_t before = ac_get_diagnostics(), next = before;
        if (!haier::decode_alarms(data, size, next)) return HandlerError::WRONG_MESSAGE_STRUCTURE;
        portENTER_CRITICAL(&state_lock);
        diagnostics.alarms_valid = next.alarms_valid;
        std::memcpy(diagnostics.active_alarms, next.active_alarms, 8);
        diagnostics.alarm_count = next.alarm_count;
        diagnostics.alarm_sequence = next.alarm_sequence;
        diagnostics.last_alarm_ms = now_ms();
        portEXIT_CRITICAL(&state_lock);
        next_alarm_ = now_ms() + 60000;
        for (unsigned code = 0; code < 64; ++code) {
            uint8_t mask = 1U << (code % 8);
            bool active = next.active_alarms[7 - code / 8] & mask;
            bool was_active = before.alarms_valid && (before.active_alarms[7 - code / 8] & mask);
            if (active == was_active) continue;
            ac_alarm_event_t event{};
            event.code = code;
            std::snprintf(event.message, sizeof(event.message), "%s", haier::alarm_message(code));
            ESP_LOGW(TAG, "Alarm %u %s: %s", code, active ? "started" : "ended", event.message);
            esp_event_post(AC_EVENTS, active ? AC_EVENT_ALARM_START : AC_EVENT_ALARM_END, &event, sizeof(event), 0);
        }
        return HandlerError::HANDLER_OK;
    }

    void reset() {
        control_.clear(); plan_.clear(); plan_index_ = 0;
        xQueueReset(commands);
        phase_ = Phase::Version; crc_ = false; last_good_ = 0;
        next_request_ = now_ms() + 2000; next_alarm_ = 0; poll_count_ = 0;
        portENTER_CRITICAL(&state_lock);
        state.online = false; state.sensors_valid = 0;
        diagnostics.hardware_valid = diagnostics.alarms_valid = false;
        portEXIT_CRITICAL(&state_lock);
    }

    void invalidate_control() {
        plan_.clear(); plan_index_ = 0; control_.clear();
        xQueueReset(commands);
        next_request_ = 0;
        portENTER_CRITICAL(&state_lock);
        state.online = false;
        portEXIT_CRITICAL(&state_lock);
    }

    HandlerError answer(FrameType request, FrameType type, const uint8_t *data, size_t size) {
        pending_ = false;
        next_request_ = now_ms() + config.options.poll_interval_ms;
        if (pending_custom_) {
            pending_custom_ = false;
            portENTER_CRITICAL(&state_lock);
            diagnostics.custom_reply_type = static_cast<uint8_t>(type);
            diagnostics.custom_reply_size = std::min(size, size_t(AC_RAW_MAX));
            if (diagnostics.custom_reply_size) std::memcpy(diagnostics.custom_reply, data, diagnostics.custom_reply_size);
            ++diagnostics.custom_reply_sequence;
            portEXIT_CRITICAL(&state_lock);
            packet_event(AC_EVENT_CUSTOM_REPLY, type, data, size);
            ESP_LOGI(TAG, "Custom reply 0x%02x (%u bytes)", static_cast<unsigned>(type), (unsigned)size);
            ESP_LOG_BUFFER_HEX_LEVEL(TAG, data, size, ESP_LOG_INFO);
            // A custom command can change any setting; require a new status before further writes.
            invalidate_control();
            return HandlerError::HANDLER_OK;
        }
        if (request == FrameType::GET_DEVICE_VERSION) {
            if (config.protocol == HAIER_SMARTAIR2) phase_ = Phase::Status;
            else if (type == FrameType::GET_DEVICE_VERSION_RESPONSE && size >= 38) {
                portENTER_CRITICAL(&state_lock);
                haier::decode_version(data, size, diagnostics, crc_);
                portEXIT_CRITICAL(&state_lock);
                phase_ = Phase::DeviceId;
            } else {
                ESP_LOGW(TAG, "hOn handshake rejected; try 'protocol smartair2' if appropriate");
                return HandlerError::INVALID_ANSWER;
            }
            next_request_ = now_ms() + 2000;
            return HandlerError::HANDLER_OK;
        }
        if (request == FrameType::GET_DEVICE_ID && type == FrameType::GET_DEVICE_ID_RESPONSE) {
            phase_ = Phase::Status;
            next_request_ = now_ms() + 2000;
            return HandlerError::HANDLER_OK;
        }
        if (request == FrameType::GET_ALARM_STATUS && type == FrameType::GET_ALARM_STATUS_RESPONSE)
            return alarms(data, size);
        if (request == FrameType::CONTROL && type == FrameType::STATUS) {
            auto result = status(data, size);
            if (result != HandlerError::HANDLER_OK) invalidate_control();
            return result;
        }
        if (request == FrameType::CONTROL) invalidate_control();
        return HandlerError::UNEXPECTED_MESSAGE;
    }

    void send(const HaierMessage &message) {
        pending_ = true;
        // Retry only reads via the next poll, not potentially destructive control commands.
        protocol_.send_message(message, crc_);
    }

public:
    Aircon() {
        control_options_.alternative_swing = config.options.alternative_swing;
        protocol_.set_answer_timeout(static_cast<long long>(config.options.answer_timeout_ms));
        protocol_.set_cooldown_interval(2000LL);
        protocol_.set_default_answer_handler([this](FrameType req, FrameType msg, const uint8_t *data, size_t size) {
            return answer(req, msg, data, size);
        });
        protocol_.set_default_timeout_handler([this](FrameType request) {
            const bool control_failed = request == FrameType::CONTROL || pending_custom_;
            pending_ = false;
            pending_custom_ = false;
            plan_.clear(); // abandon the rest of a partially applied single-parameter command
            if (request == FrameType::GET_DEVICE_VERSION && config.protocol == HAIER_SMARTAIR2)
                phase_ = Phase::Status; // older units may not implement version discovery
            next_request_ = now_ms() + config.options.poll_interval_ms;
            if (control_failed) invalidate_control();
            if (request == FrameType::GET_ALARM_STATUS) next_alarm_ = now_ms() + 60000;
            ESP_LOGW(TAG, "No reply to 0x%02x", static_cast<unsigned>(request));
            return HandlerError::HANDLER_OK;
        });
        protocol_.set_message_handler(FrameType::STATUS, [this](FrameType, const uint8_t *data, size_t size) {
            auto result = status(data, size);
            protocol_.send_answer(HaierMessage(FrameType::CONFIRM));
            return result;
        });
        protocol_.set_message_handler(FrameType::ALARM_STATUS, [this](FrameType, const uint8_t *data, size_t size) {
            auto result = alarms(data, size);
            protocol_.send_answer(HaierMessage(FrameType::CONFIRM));
            return result;
        });
        // Use controller-device polling rather than interactive/network-management mode.
        next_request_ = now_ms() + 2000;
    }

    void loop() {
        protocol_.loop();
        if (pending_ || protocol_.get_outgoing_queue_size() || protocol_.is_waiting_for_answer()) return;
        const int64_t now = now_ms();
        if (last_good_ && now - last_good_ > 30000) {
            reset();
        }
        if (!plan_.empty()) {
            if (ac_get_state().online && plan_index_ < plan_.size()) {
                const auto &packet = plan_[plan_index_++];
                send(HaierMessage(FrameType::CONTROL, packet.subcommand, packet.data.data(), packet.data.size()));
                return;
            }
            plan_.clear(); plan_index_ = 0;
        }
        Request request;
        if (xQueueReceive(commands, &request, 0) == pdTRUE) {
            auto command = request.command;
            if (!request.custom && command.kind == AC_CMD_RESET_PROTOCOL) { reset(); return; }
            if (!request.custom && command.kind == AC_CMD_POLL) next_request_ = 0;
            else if (phase_ == Phase::Status && ac_get_state().online && !control_.empty()) {
                if (request.custom) {
                    pending_custom_ = true;
                    send(HaierMessage(static_cast<FrameType>(request.frame_type), request.data, request.size));
                    return;
                }
                // An axis toggle stays relative in the queue; recheck its resulting mask after prior replies.
                if (haier::supported_command(config.protocol, config.options,
                        haier::resolve_swing_command(command, ac_get_state().swing)) &&
                    haier::plan_control(config.protocol, config.options.control_method, command, control_, plan_, control_options_)) {
                    if (command.kind == AC_CMD_BEEPER) {
                        control_options_.beeper = command.value;
                        portENTER_CRITICAL(&state_lock);
                        diagnostics.beeper = command.value;
                        portEXIT_CRITICAL(&state_lock);
                    }
                    plan_index_ = 1;
                    const auto &packet = plan_[0];
                    send(HaierMessage(FrameType::CONTROL, packet.subcommand, packet.data.data(), packet.data.size()));
                    return;
                }
                ESP_LOGW(TAG, "Command no longer applicable to confirmed AC state");
            }
        }
        if (phase_ == Phase::Status && config.protocol == HAIER_HON && ac_get_state().online && now >= next_alarm_) {
            next_alarm_ = now + 60000;
            send(HaierMessage(FrameType::GET_ALARM_STATUS));
            return;
        }
        if (now < next_request_) return;
        if (phase_ == Phase::Version) {
            const uint8_t capabilities[] = {0, 6}; // controller-device mode + CRC
            send(HaierMessage(FrameType::GET_DEVICE_VERSION, capabilities, sizeof(capabilities)));
        } else if (phase_ == Phase::DeviceId) send(HaierMessage(FrameType::GET_DEVICE_ID));
        else {
            const bool big = config.protocol == HAIER_HON && config.options.big_data && (++poll_count_ % 3 == 1);
            send(HaierMessage(FrameType::CONTROL, static_cast<uint16_t>(big ? 0x4DFE : 0x4D01)));
        }
    }
};

static void ac_task(void *) {
    Aircon aircon;
    for (;;) {
        aircon.loop();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

esp_err_t ac_service_start(const app_config_t *settings) {
    config = *settings;
    if (config.tx_pin < 0 || config.rx_pin < 0) {
        ESP_LOGW(TAG, "UART disabled. Configure TX/RX with 'uart TX RX [BAUD]', then reboot.");
        return ESP_OK;
    }
    const uart_config_t uart_config = {
        .baud_rate = config.baud, .data_bits = UART_DATA_8_BITS, .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1, .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .rx_flow_ctrl_thresh = 0, .rx_glitch_filt_thresh = 0,
        .source_clk = UART_SCLK_DEFAULT, .flags = {},
    };
    esp_err_t err = uart_param_config(AC_UART, &uart_config);
    if (err != ESP_OK) return err;
    err = uart_set_pin(AC_UART, config.tx_pin, config.rx_pin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err != ESP_OK) return err;
    err = uart_driver_install(AC_UART, 2048, 0, 0, nullptr, 0);
    if (err != ESP_OK) return err;
    commands = xQueueCreate(8, sizeof(Request));
    if (!commands) { uart_driver_delete(AC_UART); return ESP_ERR_NO_MEM; }
    set_log_handler([](HaierLogLevel, const char *tag, const char *message) { ESP_LOGW(tag, "%s", message); });
    if (xTaskCreate(ac_task, "haier_uart", 6144, nullptr, 5, nullptr) != pdPASS) {
        vQueueDelete(commands);
        commands = nullptr;
        uart_driver_delete(AC_UART);
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
