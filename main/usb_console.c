#include "usb_console.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ac_service.h"
#include "esp_app_desc.h"
#include "esp_console.h"
#include "esp_system.h"
#include "zigbee_device.h"

static app_config_t saved;

static int result(esp_err_t err) {
    if (err != ESP_OK) printf("Error: %s\n", esp_err_to_name(err));
    return err == ESP_OK ? 0 : 1;
}

static bool integer(const char *text, int *out) {
    char *end;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno || !text[0] || *end || value < INT_MIN || value > INT_MAX) return false;
    *out = value;
    return true;
}

static int save(const app_config_t *config) {
    esp_err_t err = app_config_save(config);
    if (err == ESP_OK) {
        saved = *config;
        puts("Saved. Run 'reboot' to apply. Model changes may require removing/re-pairing the device in your coordinator.");
    }
    return result(err);
}

static int config_command(int argc, char **argv) {
    printf("Manufacturer: %s\nModel (saved): %s\nProtocol: %s\nUART: TX=%d RX=%d %d baud, 8N1\n"
           "hOn layout: header=%d control=%d sensors=%d\nChanges apply after reboot.\n",
           CKL_MANUFACTURER, saved.model, saved.protocol == HAIER_HON ? "hon" : "smartair2",
           saved.tx_pin, saved.rx_pin, saved.baud, saved.hon_header_size, saved.hon_control_size, saved.hon_sensors_size);
    const ac_options_t *o = &saved.options;
    printf("Control: %s  alternative-swing=%s big-data=%s\nTimeout=%d ms poll=%d ms\n"
           "Capability masks (decimal): modes=%u swings=%u presets=%u\n",
           o->control_method == AC_CONTROL_MONITOR ? "monitor" : o->control_method == AC_CONTROL_SINGLE ? "single" : "group",
           o->alternative_swing ? "on" : "off", o->big_data ? "on" : "off",
           o->answer_timeout_ms, o->poll_interval_ms, o->supported_modes, o->supported_swings, o->supported_presets);
    return 0;
}

static int model_command(int argc, char **argv) {
    if (argc == 1) { puts(saved.model); return 0; }
    if (argc != 2 || strlen(argv[1]) > CKL_MODEL_MAX) return result(ESP_ERR_INVALID_ARG);
    app_config_t next = saved;
    strcpy(next.model, argv[1]);
    return save(&next);
}

static int protocol_command(int argc, char **argv) {
    if (argc == 1) { puts(saved.protocol == HAIER_HON ? "hon" : "smartair2"); return 0; }
    if (argc != 2) return result(ESP_ERR_INVALID_ARG);
    app_config_t next = saved;
    if (!strcmp(argv[1], "hon")) next.protocol = HAIER_HON;
    else if (!strcmp(argv[1], "smartair2")) next.protocol = HAIER_SMARTAIR2;
    else return result(ESP_ERR_INVALID_ARG);
    return save(&next);
}

static int uart_command(int argc, char **argv) {
    app_config_t next = saved;
    if (argc == 2 && !strcmp(argv[1], "off")) next.tx_pin = next.rx_pin = -1;
    else if ((argc != 3 && argc != 4) || !integer(argv[1], &next.tx_pin) || !integer(argv[2], &next.rx_pin) ||
             (argc == 4 && !integer(argv[3], &next.baud))) return result(ESP_ERR_INVALID_ARG);
    return save(&next);
}

static int layout_command(int argc, char **argv) {
    app_config_t next = saved;
    if (argc != 4 || !integer(argv[1], &next.hon_header_size) || !integer(argv[2], &next.hon_control_size) ||
        !integer(argv[3], &next.hon_sensors_size)) return result(ESP_ERR_INVALID_ARG);
    return save(&next);
}

static int options_command(int argc, char **argv) {
    if (argc == 1) return config_command(argc, argv);
    if (argc != 3) return result(ESP_ERR_INVALID_ARG);
    app_config_t next = saved;
    ac_options_t *o = &next.options;
    if (!strcmp(argv[1], "control")) {
        if (!strcmp(argv[2], "group")) o->control_method = AC_CONTROL_GROUP;
        else if (!strcmp(argv[2], "single")) o->control_method = AC_CONTROL_SINGLE;
        else if (!strcmp(argv[2], "monitor")) o->control_method = AC_CONTROL_MONITOR;
        else return result(ESP_ERR_INVALID_ARG);
    } else if (!strcmp(argv[1], "alternative-swing") || !strcmp(argv[1], "big-data")) {
        bool value;
        if (!strcmp(argv[2], "on")) value = true;
        else if (!strcmp(argv[2], "off")) value = false;
        else return result(ESP_ERR_INVALID_ARG);
        if (!strcmp(argv[1], "alternative-swing")) o->alternative_swing = value;
        else o->big_data = value;
    } else {
        int value;
        if (!integer(argv[2], &value) || value < 0) return result(ESP_ERR_INVALID_ARG);
        if (!strcmp(argv[1], "timeout")) o->answer_timeout_ms = value;
        else if (!strcmp(argv[1], "poll")) o->poll_interval_ms = value;
        else if (!strcmp(argv[1], "modes") && value <= UINT16_MAX) o->supported_modes = value;
        else if (!strcmp(argv[1], "swings") && value <= UINT8_MAX) o->supported_swings = value;
        else if (!strcmp(argv[1], "presets") && value <= UINT8_MAX) o->supported_presets = value;
        else return result(ESP_ERR_INVALID_ARG);
    }
    return save(&next);
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void print_bytes(const uint8_t *data, size_t size) {
    for (size_t i = 0; i < size; ++i) printf("%02x", data[i]);
    puts("");
}

static const char *mode_name(ac_mode_t mode) {
    switch (mode) {
    case AC_AUTO: return "auto";
    case AC_COOL: return "cool";
    case AC_HEAT: return "heat";
    case AC_FAN: return "fan";
    case AC_DRY: return "dry";
    default: return "off";
    }
}

static int ac_command(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "status")) {
        ac_state_t state = ac_get_state();
        printf("UART: %s\n", state.online ? "online" : "offline / not configured");
        if (!state.valid) { puts("No confirmed AC status yet."); return 0; }
        printf("Last confirmed: mode=%s power=%s room=%.2f C target=%.2f C fan=%u swing=%u display=%s health=%s error=0x%02x\n",
            mode_name(state.mode), state.power ? "on" : "off", state.room_temperature / 100.0,
            state.target_temperature / 100.0, state.fan, state.swing,
            state.display ? "on" : "off", state.health ? "on" : "off", state.error);
        ac_diagnostics_t d = ac_get_diagnostics();
        const char *presets[] = {"none", "away", "boost", "sleep", "comfort"};
        const char *cleaning[] = {"none", "self-clean", "steri-clean"};
        printf("Preset=%s quiet=%s eco=%s beeper(preference)=%s cleaning=%s vertical=%u horizontal=%u\n",
               presets[state.preset], state.quiet ? "on" : "off", state.eco ? "on" : "off", d.beeper ? "on" : "off", cleaning[state.cleaning], state.vertical, state.horizontal);
        if (state.sensors_valid & AC_SENSOR_HUMIDITY) printf("Humidity=%u %%\n", state.humidity);
        if (state.sensors_valid & AC_SENSOR_OUTDOOR) printf("Outdoor=%.2f C\n", state.outdoor_temperature / 100.0);
        if (state.sensors_valid & AC_SENSOR_BIG_DATA) {
            printf("Power=%u W compressor=%u Hz %.1f A valve=%.2f %%\n"
                   "Coil: indoor=%.2f outdoor=%.2f C; outdoor: defrost=%.2f in-air=%.2f out-air=%.2f C\n"
                   "Binary diagnostics (0=off 1=on 2=unavailable): compressor=%u indoor-fan=%u outdoor-fan=%u defrost=%u valve=%u electric-heat=%u\n",
                   state.power_watts, state.compressor_frequency, state.compressor_current_tenths / 10.0,
                   state.expansion_valve * 100.0 / 4095, state.indoor_coil_temperature / 100.0,
                   state.outdoor_coil_temperature / 100.0, state.outdoor_defrost_temperature / 100.0,
                   state.outdoor_in_air_temperature / 100.0, state.outdoor_out_air_temperature / 100.0,
                   state.compressor, state.indoor_fan, state.outdoor_fan, state.defrost, state.four_way_valve,
                   state.indoor_electric_heating);
        }
        if (d.hardware_valid) printf("Appliance=%s protocol=%s software=%s hardware=%s\n",
            d.appliance_name, d.protocol_version, d.software_version, d.hardware_version);
        printf("Status sequence=%lu alarm sequence=%lu\n", (unsigned long)d.status_sequence, (unsigned long)d.alarm_sequence);
        return 0;
    }
    if (argc == 2 && (!strcmp(argv[1], "raw") || !strcmp(argv[1], "alarms"))) {
        ac_diagnostics_t d = ac_get_diagnostics();
        if (!strcmp(argv[1], "raw")) print_bytes(d.raw_status, d.raw_status_size);
        else if (!d.alarms_valid) puts("Alarms unavailable (SmartAir2, offline, or no reply yet).");
        else { printf("Active alarms: %u; bitmap (wire order): ", d.alarm_count); print_bytes(d.active_alarms, 8); }
        return 0;
    }
    if (argc == 5 && !strcmp(argv[1], "custom") && !strcmp(argv[4], "YES")) {
        // Explicit acknowledgement: arbitrary UART packets may trigger destructive appliance operations.
        if (strlen(argv[2]) != 2 || hex_digit(argv[2][0]) < 0 || hex_digit(argv[2][1]) < 0)
            return result(ESP_ERR_INVALID_ARG);
        uint8_t type = (hex_digit(argv[2][0]) << 4) | hex_digit(argv[2][1]);
        uint8_t data[AC_RAW_MAX];
        size_t len = !strcmp(argv[3], "-") ? 0 : strlen(argv[3]);
        if (len % 2 || len > sizeof(data) * 2) return result(ESP_ERR_INVALID_ARG);
        for (size_t i = 0; i < len / 2; ++i) {
            int hi = hex_digit(argv[3][i * 2]), lo = hex_digit(argv[3][i * 2 + 1]);
            if (hi < 0 || lo < 0) return result(ESP_ERR_INVALID_ARG);
            data[i] = (hi << 4) | lo;
        }
        return result(ac_send_custom(type, data, len / 2));
    }
    ac_command_t command;
    if (argc == 2 && !strcmp(argv[1], "poll")) command = (ac_command_t){AC_CMD_POLL, 0};
    else if (argc == 2 && !strcmp(argv[1], "reset")) command = (ac_command_t){AC_CMD_RESET_PROTOCOL, 0};
    else if (argc == 3 && !strcmp(argv[1], "power") && !strcmp(argv[2], "toggle")) command = (ac_command_t){AC_CMD_TOGGLE, 0};
    else if (argc == 3 && !strcmp(argv[1], "clean")) {
        if (!strcmp(argv[2], "self")) command = (ac_command_t){AC_CMD_SELF_CLEAN, 1};
        else if (!strcmp(argv[2], "steri")) command = (ac_command_t){AC_CMD_STERI_CLEAN, 1};
        else return result(ESP_ERR_INVALID_ARG);
    }
    else if (argc != 3) return result(ESP_ERR_INVALID_ARG);
    else if (!strcmp(argv[1], "power") || !strcmp(argv[1], "display") || !strcmp(argv[1], "health") ||
             !strcmp(argv[1], "quiet") || !strcmp(argv[1], "beeper") || !strcmp(argv[1], "eco") ||
             !strcmp(argv[1], "swing-vertical") || !strcmp(argv[1], "swing-horizontal")) {
        command.kind = !strcmp(argv[1], "power") ? AC_CMD_POWER : !strcmp(argv[1], "display") ? AC_CMD_DISPLAY :
                       !strcmp(argv[1], "quiet") ? AC_CMD_QUIET : !strcmp(argv[1], "beeper") ? AC_CMD_BEEPER :
                       !strcmp(argv[1], "eco") ? AC_CMD_ECO : !strcmp(argv[1], "swing-vertical") ? AC_CMD_SWING_VERTICAL :
                       !strcmp(argv[1], "swing-horizontal") ? AC_CMD_SWING_HORIZONTAL : AC_CMD_HEALTH;
        if (!strcmp(argv[2], "on")) command.value = 1;
        else if (!strcmp(argv[2], "off")) command.value = 0;
        else return result(ESP_ERR_INVALID_ARG);
    } else if (!strcmp(argv[1], "mode")) {
        const ac_mode_t modes[] = {AC_OFF, AC_AUTO, AC_COOL, AC_HEAT, AC_FAN, AC_DRY};
        command = (ac_command_t){AC_CMD_MODE, -1};
        for (unsigned i = 0; i < sizeof(modes) / sizeof(modes[0]); ++i)
            if (!strcmp(argv[2], mode_name(modes[i]))) command.value = modes[i];
    } else if (!strcmp(argv[1], "temp")) {
        char *end;
        errno = 0;
        double degrees = strtod(argv[2], &end);
        if (errno || !argv[2][0] || *end || !isfinite(degrees) || degrees < 16 || degrees > 30 ||
            fabs(degrees * 2 - round(degrees * 2)) > 0.0001) return result(ESP_ERR_INVALID_ARG);
        command = (ac_command_t){AC_CMD_TEMPERATURE, (int)lround(degrees * 100)};
    } else if (!strcmp(argv[1], "fan")) {
        command = (ac_command_t){AC_CMD_FAN, -1};
        const char *names[] = {"low", "medium", "high", "auto"};
        const int values[] = {AC_FAN_LOW, AC_FAN_MEDIUM, AC_FAN_HIGH, AC_FAN_AUTO};
        for (unsigned i = 0; i < 4; ++i) if (!strcmp(argv[2], names[i])) command.value = values[i];
    } else if (!strcmp(argv[1], "swing")) {
        command = (ac_command_t){AC_CMD_SWING, -1};
        const char *names[] = {"off", "vertical", "horizontal", "both"};
        for (unsigned i = 0; i < 4; ++i) if (!strcmp(argv[2], names[i])) command.value = i;
    } else if (!strcmp(argv[1], "preset")) {
        const char *names[] = {"none", "away", "boost", "sleep", "comfort"};
        command = (ac_command_t){AC_CMD_PRESET, -1};
        for (unsigned i = 0; i < 5; ++i) if (!strcmp(argv[2], names[i])) command.value = i;
    } else if (!strcmp(argv[1], "vertical") || !strcmp(argv[1], "horizontal")) {
        const char *vertical[] = {"health-up", "max-up", "health-down", "up", "center", "down", "max-down", "auto", "auto-special"};
        const int vertical_values[] = {1, 2, 3, 4, 6, 8, 10, 12, 14};
        const char *horizontal[] = {"center", "max-left", "left", "right", "max-right", "auto"};
        const int horizontal_values[] = {0, 3, 4, 5, 6, 7};
        bool v = !strcmp(argv[1], "vertical");
        command = (ac_command_t){v ? AC_CMD_VERTICAL : AC_CMD_HORIZONTAL, -1};
        for (unsigned i = 0; i < (v ? 9 : 6); ++i)
            if (!strcmp(argv[2], v ? vertical[i] : horizontal[i])) command.value = v ? vertical_values[i] : horizontal_values[i];
    } else return result(ESP_ERR_INVALID_ARG);
    esp_err_t err = ac_submit(command);
    if (err == ESP_OK) puts("Queued; use 'ac status' to check the confirmed result.");
    return result(err);
}

static int zigbee_command(int argc, char **argv) {
    if (argc == 2 && !strcmp(argv[1], "status")) { zigbee_print_status(); return 0; }
    if (argc == 2 && !strcmp(argv[1], "join")) return result(zigbee_join());
    if (argc == 3 && !strcmp(argv[1], "reset") && !strcmp(argv[2], "YES")) return result(zigbee_reset());
    puts("Usage: zigbee status | join | reset YES (forget network and reboot; keeps model/UART settings)");
    return 1;
}

static int reboot_command(int argc, char **argv) {
    if (argc != 1) return 1;
    esp_restart();
    return 0;
}

static int version_command(int argc, char **argv) {
    if (argc != 1) return result(ESP_ERR_INVALID_ARG);
    const esp_app_desc_t *app = esp_app_get_description();
    char sha256[65];
    esp_app_get_elf_sha256(sha256, sizeof(sha256));
    printf("%s %s (%s)\nESP-IDF: %s\nELF SHA256: %s\n",
           app->project_name, app->version, CONFIG_IDF_TARGET, app->idf_ver, sha256);
    return 0;
}

esp_err_t usb_console_start(const app_config_t *config) {
    saved = *config;
    esp_console_repl_t *repl;
    esp_console_repl_config_t repl_config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_config.prompt = "ckhaier> ";
    repl_config.max_cmdline_length = 544;
    esp_console_dev_usb_serial_jtag_config_t device = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    esp_err_t err = esp_console_new_repl_usb_serial_jtag(&device, &repl_config, &repl);
    if (err != ESP_OK) return err;
    ESP_ERROR_CHECK(esp_console_register_help_command());
    const esp_console_cmd_t commands[] = {
        {.command = "version", .help = "Show firmware version, chip, ESP-IDF version and ELF SHA256", .func = version_command},
        {.command = "config", .help = "Show saved configuration", .func = config_command},
        {.command = "model", .help = "model [\"name\"]: show/set Zigbee model (1..32 printable ASCII bytes)", .func = model_command},
        {.command = "protocol", .help = "protocol [hon|smartair2]", .func = protocol_command},
        {.command = "uart", .help = "uart TX RX [9600|19200|115200] | uart off; use safe board GPIOs", .func = uart_command},
        {.command = "hon-layout", .help = "hon-layout HEADER CONTROL SENSORS; defaults: 0 10 22", .func = layout_command},
        {.command = "options", .help = "options [control group|single|monitor; alternative-swing/big-data on|off; timeout 100..10000; poll 2000..10000; modes/swings/presets DECIMAL_MASK] (one setting at a time; reboot)", .func = options_command},
        {.command = "ac", .help = "ac status|poll|raw|alarms|reset; ac power on|off|toggle; ac display/health/quiet/eco/beeper on|off; ac swing-vertical/swing-horizontal on|off; ac mode off|auto|cool|heat|fan|dry; ac temp 16..30; ac fan auto|low|medium|high; ac swing off|vertical|horizontal|both; ac preset none|away|boost|sleep|comfort; ac vertical/horizontal POSITION; ac clean self|steri; ac custom TYPE_HEX PAYLOAD_HEX_OR_- YES", .func = ac_command},
        {.command = "zigbee", .help = "zigbee status|join|reset YES", .func = zigbee_command},
        {.command = "reboot", .help = "Restart and apply saved configuration", .func = reboot_command},
    };
    for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) ESP_ERROR_CHECK(esp_console_cmd_register(&commands[i]));
    puts("CKLabs Haier Zigbee console. Type 'help'. Use 'config' and 'ac status' for diagnostics.");
    return esp_console_start_repl(repl);
}
