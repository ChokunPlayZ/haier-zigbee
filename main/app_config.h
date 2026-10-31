#pragma once

#include "esp_err.h"
#include "ac_types.h"

#define CKL_MANUFACTURER "CKLabs"
#define CKL_DEFAULT_MODEL "CKL-Haier-Zigbee"
#define CKL_MODEL_MAX 32

typedef struct {
    char model[CKL_MODEL_MAX + 1];
    haier_variant_t protocol;
    int tx_pin;
    int rx_pin;
    int baud;
    int hon_header_size;
    int hon_control_size;
    int hon_sensors_size;
    ac_options_t options;
} app_config_t;

#ifdef __cplusplus
extern "C" {
#endif
esp_err_t app_config_load(app_config_t *config);
esp_err_t app_config_save(const app_config_t *config);
bool app_config_valid(const app_config_t *config);
#ifdef __cplusplus
}
#endif
