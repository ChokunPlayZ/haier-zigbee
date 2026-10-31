#include "ac_service.h"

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
static portMUX_TYPE state_lock = portMUX_INITIALIZER_UNLOCKED;
static ac_state_t state;
static app_config_t config;
static int64_t now_ms() { return esp_timer_get_time() / 1000; }

ac_state_t ac_get_state() {
    portENTER_CRITICAL(&state_lock);
    ac_state_t result = state;
    portEXIT_CRITICAL(&state_lock);
    if (result.online && now_ms() - result.last_status_ms > 30000) result.online = false;
    return result;
}

esp_err_t ac_submit(ac_command_t command) {
    if (!haier::valid_command(command)) return ESP_ERR_INVALID_ARG;
    if (!commands) return ESP_ERR_INVALID_STATE;
    ac_state_t current = ac_get_state();
    if (command.kind != AC_CMD_POLL && !current.online) return ESP_ERR_INVALID_STATE;
    if (command.kind == AC_CMD_FAN && command.value == AC_FAN_AUTO && current.mode == AC_FAN)
        return ESP_ERR_INVALID_ARG;
    return xQueueSend(commands, &command, 0) == pdTRUE ? ESP_OK : ESP_ERR_TIMEOUT;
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
    std::vector<uint8_t> control_;
    haier::Layout layout_{static_cast<size_t>(config.hon_header_size),
                          static_cast<size_t>(config.hon_control_size),
                          static_cast<size_t>(config.hon_sensors_size)};

    HandlerError status(const uint8_t *data, size_t size) {
        ac_state_t next{};
        if (!haier::decode_status(config.protocol, layout_, data, size, next, control_)) {
            ESP_LOGW(TAG, "Unsupported status layout (%u bytes); check protocol/layout settings", (unsigned)size);
            return HandlerError::WRONG_MESSAGE_STRUCTURE;
        }
        next.last_status_ms = last_good_ = now_ms();
        portENTER_CRITICAL(&state_lock);
        state = next;
        portEXIT_CRITICAL(&state_lock);
        phase_ = Phase::Status;
        return HandlerError::HANDLER_OK;
    }

    HandlerError answer(FrameType request, FrameType type, const uint8_t *data, size_t size) {
        pending_ = false;
        next_request_ = now_ms() + 5000;
        if (request == FrameType::GET_DEVICE_VERSION) {
            if (config.protocol == HAIER_SMARTAIR2) phase_ = Phase::Status;
            else if (type == FrameType::GET_DEVICE_VERSION_RESPONSE && size >= 38) {
                crc_ = data[37] & 4;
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
        if (request == FrameType::CONTROL && type == FrameType::STATUS) return status(data, size);
        return HandlerError::UNEXPECTED_MESSAGE;
    }

    void send(const HaierMessage &message) {
        pending_ = true;
        // Retry only reads via the next poll, not potentially destructive control commands.
        protocol_.send_message(message, crc_);
    }

public:
    Aircon() {
        protocol_.set_answer_timeout(1000LL);
        protocol_.set_cooldown_interval(2000LL);
        protocol_.set_default_answer_handler([this](FrameType req, FrameType msg, const uint8_t *data, size_t size) {
            return answer(req, msg, data, size);
        });
        protocol_.set_default_timeout_handler([this](FrameType request) {
            pending_ = false;
            if (request == FrameType::GET_DEVICE_VERSION && config.protocol == HAIER_SMARTAIR2)
                phase_ = Phase::Status; // older units may not implement version discovery
            next_request_ = now_ms() + 5000;
            ESP_LOGW(TAG, "No reply to 0x%02x", static_cast<unsigned>(request));
            return HandlerError::HANDLER_OK;
        });
        protocol_.set_message_handler(FrameType::STATUS, [this](FrameType, const uint8_t *data, size_t size) {
            auto result = status(data, size);
            protocol_.send_answer(HaierMessage(FrameType::CONFIRM));
            return result;
        });
        protocol_.set_message_handler(FrameType::ALARM_STATUS, [this](FrameType, const uint8_t *data, size_t size) {
            ESP_LOGW(TAG, "AC alarm report");
            ESP_LOG_BUFFER_HEX_LEVEL(TAG, data, size, ESP_LOG_WARN);
            protocol_.send_answer(HaierMessage(FrameType::CONFIRM));
            return HandlerError::HANDLER_OK;
        });
        // Use controller-device polling rather than interactive/network-management mode.
        next_request_ = now_ms() + 2000;
    }

    void loop() {
        protocol_.loop();
        if (pending_ || protocol_.get_outgoing_queue_size() || protocol_.is_waiting_for_answer()) return;
        const int64_t now = now_ms();
        if (last_good_ && now - last_good_ > 30000) {
            control_.clear();
            xQueueReset(commands); // never replay old requests after reconnect
            phase_ = Phase::Version;
            crc_ = false;
            last_good_ = 0;
        }
        ac_command_t command;
        if (phase_ == Phase::Status && xQueueReceive(commands, &command, 0) == pdTRUE) {
            if (command.kind == AC_CMD_POLL) next_request_ = 0;
            else if (ac_get_state().online) {
                std::vector<uint8_t> packet;
                if (haier::encode_control(config.protocol, command, control_, packet)) {
                    send(HaierMessage(FrameType::CONTROL,
                        static_cast<uint16_t>(config.protocol == HAIER_HON ? 0x6001 : 0x4D5F),
                        packet.data(), packet.size()));
                    return;
                }
                ESP_LOGW(TAG, "Command rejected (e.g. auto fan in fan-only mode)");
            }
        }
        if (now < next_request_) return;
        if (phase_ == Phase::Version) {
            const uint8_t capabilities[] = {0, 6}; // controller-device mode + CRC
            send(HaierMessage(FrameType::GET_DEVICE_VERSION, capabilities, sizeof(capabilities)));
        } else if (phase_ == Phase::DeviceId) send(HaierMessage(FrameType::GET_DEVICE_ID));
        else send(HaierMessage(FrameType::CONTROL, static_cast<uint16_t>(0x4D01)));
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
        .rx_flow_ctrl_thresh = 0, .source_clk = UART_SCLK_DEFAULT, .flags = {},
    };
    esp_err_t err = uart_param_config(AC_UART, &uart_config);
    if (err != ESP_OK) return err;
    err = uart_set_pin(AC_UART, config.tx_pin, config.rx_pin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    if (err != ESP_OK) return err;
    err = uart_driver_install(AC_UART, 2048, 0, 0, nullptr, 0);
    if (err != ESP_OK) return err;
    commands = xQueueCreate(8, sizeof(ac_command_t));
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
