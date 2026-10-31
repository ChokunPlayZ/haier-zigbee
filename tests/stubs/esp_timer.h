#pragma once
#include <stdint.h>
extern int64_t test_now_ms;
inline int64_t esp_timer_get_time() { return test_now_ms * 1000; }
