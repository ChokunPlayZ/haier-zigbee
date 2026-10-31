#pragma once
#include <stddef.h>
#include "esp_err.h"
typedef const char *esp_event_base_t;
#define ESP_EVENT_DECLARE_BASE(name) extern esp_event_base_t name
#define ESP_EVENT_DEFINE_BASE(name) esp_event_base_t name = #name
esp_err_t esp_event_post(esp_event_base_t, int32_t, const void *, size_t, unsigned);
