#pragma once

#include "app_config.h"

esp_err_t zigbee_device_start(const app_config_t *config);
esp_err_t zigbee_join(void);
esp_err_t zigbee_reset(void);
void zigbee_print_status(void);
