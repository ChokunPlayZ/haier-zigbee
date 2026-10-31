#include "app_config.h"

#include <string.h>
#include "driver/gpio.h"
#include "nvs.h"
#include "soc/io_mux_reg.h"

bool app_config_valid(const app_config_t *c) {
    size_t len = strnlen(c->model, sizeof(c->model));
    if (len == 0 || len > CKL_MODEL_MAX) return false;
    for (size_t i = 0; i < len; ++i)
        if ((unsigned char)c->model[i] < 0x20 || (unsigned char)c->model[i] > 0x7E) return false;
    if (c->protocol != HAIER_HON && c->protocol != HAIER_SMARTAIR2) return false;
    if (c->baud != 9600 && c->baud != 19200 && c->baud != 115200) return false;
    if (c->tx_pin != -1 || c->rx_pin != -1) {
        if (!GPIO_IS_VALID_OUTPUT_GPIO(c->tx_pin) || !GPIO_IS_VALID_GPIO(c->rx_pin) ||
            c->tx_pin == c->rx_pin) return false;
        if (c->tx_pin == USB_INT_PHY0_DP_GPIO_NUM || c->tx_pin == USB_INT_PHY0_DM_GPIO_NUM ||
            c->rx_pin == USB_INT_PHY0_DP_GPIO_NUM || c->rx_pin == USB_INT_PHY0_DM_GPIO_NUM) return false;
    }
    return c->hon_header_size >= 0 && c->hon_header_size <= 32 &&
           c->hon_control_size >= 10 && c->hon_control_size <= 64 &&
           c->hon_sensors_size >= 18 && c->hon_sensors_size <= 64;
}

esp_err_t app_config_load(app_config_t *c) {
    *c = (app_config_t){.model = CKL_DEFAULT_MODEL, .protocol = HAIER_HON,
        .tx_pin = -1, .rx_pin = -1, .baud = 9600,
        .hon_control_size = 10, .hon_sensors_size = 22};
    nvs_handle_t h;
    esp_err_t err = nvs_open("ckl_config", NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    app_config_t saved;
    size_t size = sizeof(saved);
    err = nvs_get_blob(h, "config_v1", &saved, &size);
    nvs_close(h);
    if (err == ESP_ERR_NVS_NOT_FOUND) return ESP_OK;
    if (err != ESP_OK) return err;
    if (size != sizeof(saved) || !app_config_valid(&saved)) return ESP_ERR_INVALID_STATE;
    *c = saved;
    return ESP_OK;
}

esp_err_t app_config_save(const app_config_t *c) {
    if (!app_config_valid(c)) return ESP_ERR_INVALID_ARG;
    nvs_handle_t h;
    esp_err_t err = nvs_open("ckl_config", NVS_READWRITE, &h);
    if (err != ESP_OK) return err;
    err = nvs_set_blob(h, "config_v1", c, sizeof(*c));
    if (err == ESP_OK) err = nvs_commit(h);
    nvs_close(h);
    return err;
}
