#pragma once

#include <stdbool.h>
#include <stdint.h>

// Mode and fan values intentionally match the standard Zigbee HVAC attributes.
typedef enum { AC_OFF = 0, AC_AUTO = 1, AC_COOL = 3, AC_HEAT = 4, AC_FAN = 7, AC_DRY = 8 } ac_mode_t;
typedef enum { AC_FAN_LOW = 1, AC_FAN_MEDIUM = 2, AC_FAN_HIGH = 3, AC_FAN_AUTO = 5 } ac_fan_t;
typedef enum { HAIER_HON = 0, HAIER_SMARTAIR2 = 1 } haier_variant_t;
typedef enum { AC_SWING_OFF, AC_SWING_VERTICAL, AC_SWING_HORIZONTAL, AC_SWING_BOTH } ac_swing_t;
typedef enum { AC_PRESET_NONE, AC_PRESET_AWAY, AC_PRESET_BOOST, AC_PRESET_SLEEP, AC_PRESET_COMFORT } ac_preset_t;
typedef enum { AC_CLEAN_NONE, AC_CLEAN_SELF, AC_CLEAN_STERI } ac_cleaning_t;
typedef enum { AC_CONTROL_GROUP, AC_CONTROL_SINGLE, AC_CONTROL_MONITOR } ac_control_method_t;
// hOn wire values. AUTO positions enable swing on that axis.
typedef enum { AC_VERTICAL_HEALTH_UP = 1, AC_VERTICAL_MAX_UP = 2, AC_VERTICAL_HEALTH_DOWN = 3,
               AC_VERTICAL_UP = 4, AC_VERTICAL_CENTER = 6, AC_VERTICAL_DOWN = 8,
               AC_VERTICAL_MAX_DOWN = 10, AC_VERTICAL_AUTO = 12, AC_VERTICAL_AUTO_SPECIAL = 14 } ac_vertical_t;
typedef enum { AC_HORIZONTAL_CENTER = 0, AC_HORIZONTAL_MAX_LEFT = 3, AC_HORIZONTAL_LEFT = 4,
               AC_HORIZONTAL_RIGHT = 5, AC_HORIZONTAL_MAX_RIGHT = 6, AC_HORIZONTAL_AUTO = 7 } ac_horizontal_t;
typedef enum { AC_CMD_POLL, AC_CMD_POWER, AC_CMD_MODE, AC_CMD_TEMPERATURE, AC_CMD_FAN,
               AC_CMD_DISPLAY, AC_CMD_HEALTH, AC_CMD_SWING, AC_CMD_PRESET, AC_CMD_QUIET,
               AC_CMD_BEEPER, AC_CMD_VERTICAL, AC_CMD_HORIZONTAL, AC_CMD_SELF_CLEAN,
                AC_CMD_STERI_CLEAN, AC_CMD_TOGGLE, AC_CMD_RESET_PROTOCOL,
                AC_CMD_SWING_VERTICAL, AC_CMD_SWING_HORIZONTAL, AC_CMD_ECO } ac_command_kind_t;

#define AC_ALL_MODES ((1U << AC_OFF) | (1U << AC_AUTO) | (1U << AC_COOL) | (1U << AC_HEAT) | (1U << AC_FAN) | (1U << AC_DRY))
#define AC_ALL_PRESETS 0x1FU
#define AC_ALL_SWINGS 0x0FU
#define AC_SENSOR_HUMIDITY 1U
#define AC_SENSOR_OUTDOOR 2U
#define AC_SENSOR_BIG_DATA 4U
#define AC_RAW_MAX 240

typedef struct {
    ac_control_method_t control_method;
    bool alternative_swing;
    bool big_data;
    int answer_timeout_ms;
    int poll_interval_ms;
    uint16_t supported_modes;
    uint8_t supported_swings;
    uint8_t supported_presets;
} ac_options_t;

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
    bool quiet;
    bool eco; // hOn group control: energy_saving_status, not the heating-only away preset
    ac_preset_t preset;
    ac_cleaning_t cleaning;
    uint8_t vertical;
    uint8_t horizontal;
    uint8_t sensors_valid; // AC_SENSOR_*; absent sensors are not zero measurements
    uint8_t humidity;
    int16_t outdoor_temperature;
    int16_t indoor_coil_temperature;
    int16_t outdoor_coil_temperature;
    int16_t outdoor_defrost_temperature;
    int16_t outdoor_in_air_temperature;
    int16_t outdoor_out_air_temperature;
    uint16_t power_watts;
    uint16_t compressor_current_tenths;
    uint16_t expansion_valve; // 0..4095 = closed..fully open
    uint8_t compressor_frequency;
    uint8_t outdoor_fan; // binary diagnostics: 0=off, 1=on, 2=unavailable
    uint8_t defrost;
    uint8_t compressor;
    uint8_t indoor_fan;
    uint8_t four_way_valve;
    uint8_t indoor_electric_heating;
    uint8_t error;
    int64_t last_status_ms;
    int64_t last_big_data_ms;
} ac_state_t;

typedef struct {
    bool beeper; // local command-feedback preference, not an AC-reported setting
    bool hardware_valid;
    char appliance_name[9];
    char protocol_version[9];
    char software_version[9];
    char hardware_version[9];
    bool alarms_valid;
    uint8_t active_alarms[8]; // wire order; alarm 0 = bit 0 of byte 7
    uint8_t alarm_count;
    int64_t last_alarm_ms;
    uint32_t status_sequence;
    uint32_t alarm_sequence;
    uint8_t raw_status_size;
    uint8_t raw_status[AC_RAW_MAX];
    uint8_t custom_reply_type;
    uint8_t custom_reply_size;
    uint8_t custom_reply[AC_RAW_MAX];
    uint32_t custom_reply_sequence;
} ac_diagnostics_t;
