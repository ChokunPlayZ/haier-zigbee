#pragma once

#include "app_config.h"

#ifdef __cplusplus
extern "C" {
#endif
esp_err_t ac_service_start(const app_config_t *config);
esp_err_t ac_submit(ac_command_t command);
ac_state_t ac_get_state(void);
#ifdef __cplusplus
}
#endif
