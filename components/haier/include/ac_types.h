#pragma once

#include <stdbool.h>
#include <stdint.h>

// Mode and fan values intentionally match the standard Zigbee HVAC attributes.
typedef enum { AC_OFF = 0, AC_AUTO = 1, AC_COOL = 3, AC_HEAT = 4, AC_FAN = 7, AC_DRY = 8 } ac_mode_t;
typedef enum { AC_FAN_LOW = 1, AC_FAN_MEDIUM = 2, AC_FAN_HIGH = 3, AC_FAN_AUTO = 5 } ac_fan_t;
typedef enum { HAIER_HON = 0, HAIER_SMARTAIR2 = 1 } haier_variant_t;
typedef enum { AC_SWING_OFF, AC_SWING_VERTICAL, AC_SWING_HORIZONTAL, AC_SWING_BOTH } ac_swing_t;
typedef enum { AC_CMD_POLL, AC_CMD_POWER, AC_CMD_MODE, AC_CMD_TEMPERATURE, AC_CMD_FAN,
               AC_CMD_DISPLAY, AC_CMD_HEALTH, AC_CMD_SWING } ac_command_kind_t;

typedef struct {
    ac_command_kind_t kind;
    int value; // temperature: hundredths of a degree Celsius; switches: 0/1
} ac_command_t;

typedef struct {
    bool valid;
    bool online;
    bool power;
    ac_mode_t mode;
    ac_fan_t fan;
    ac_swing_t swing;
    int16_t room_temperature;
    int16_t target_temperature;
    bool display;
    bool health;
    uint8_t error;
    int64_t last_status_ms;
} ac_state_t;
