#pragma once

#include "app_config.h"
#include "esp_event.h"

#ifdef __cplusplus
extern "C" {
#endif

ESP_EVENT_DECLARE_BASE(AC_EVENTS);
typedef enum { AC_EVENT_STATUS, AC_EVENT_ALARM_START, AC_EVENT_ALARM_END, AC_EVENT_CUSTOM_REPLY } ac_event_id_t;
typedef struct { uint8_t frame_type; uint8_t size; uint8_t data[AC_RAW_MAX]; } ac_packet_event_t;
typedef struct { uint8_t code; char message[96]; } ac_alarm_event_t;

esp_err_t ac_service_start(const app_config_t *config);
esp_err_t ac_submit(ac_command_t command);
ac_state_t ac_get_state(void);
ac_diagnostics_t ac_get_diagnostics(void);
esp_err_t ac_send_custom(uint8_t frame_type, const uint8_t *data, size_t size);
#ifdef __cplusplus
}
#endif
