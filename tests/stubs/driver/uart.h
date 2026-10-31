#pragma once
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
typedef int uart_port_t;
#define UART_NUM_1 1
#define UART_DATA_8_BITS 8
#define UART_PARITY_DISABLE 0
#define UART_STOP_BITS_1 1
#define UART_HW_FLOWCTRL_DISABLE 0
#define UART_SCLK_DEFAULT 0
#define UART_PIN_NO_CHANGE -1
struct uart_config_t {
    int baud_rate, data_bits, parity, stop_bits, flow_ctrl, rx_flow_ctrl_thresh, rx_glitch_filt_thresh, source_clk;
    struct {} flags;
};
inline int uart_get_buffered_data_len(int, size_t *count) { *count = 0; return 0; }
inline int uart_read_bytes(int, void *, size_t, unsigned) { return 0; }
inline int uart_write_bytes(int, const void *, size_t size) { return size; }
inline int uart_param_config(int, const uart_config_t *) { return ESP_OK; }
inline int uart_set_pin(int, int, int, int, int) { return ESP_OK; }
inline int uart_driver_install(int, int, int, int, void *, int) { return ESP_OK; }
inline int uart_driver_delete(int) { return ESP_OK; }
