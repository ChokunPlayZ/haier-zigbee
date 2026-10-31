#include "usb_console.h"

#include <errno.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ac_service.h"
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
        return 0;
    }
    ac_command_t command;
    if (argc == 2 && !strcmp(argv[1], "poll")) command = (ac_command_t){AC_CMD_POLL, 0};
    else if (argc != 3) return result(ESP_ERR_INVALID_ARG);
    else if (!strcmp(argv[1], "power") || !strcmp(argv[1], "display") || !strcmp(argv[1], "health")) {
        command.kind = !strcmp(argv[1], "power") ? AC_CMD_POWER : !strcmp(argv[1], "display") ? AC_CMD_DISPLAY : AC_CMD_HEALTH;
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

esp_err_t usb_console_start(const app_config_t *config) {
    saved = *config;
    esp_console_repl_t *repl;
    esp_console_repl_config_t repl_config = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    repl_config.prompt = "ckhaier> ";
    repl_config.max_cmdline_length = 192;
    esp_console_dev_usb_serial_jtag_config_t device = ESP_CONSOLE_DEV_USB_SERIAL_JTAG_CONFIG_DEFAULT();
    esp_err_t err = esp_console_new_repl_usb_serial_jtag(&device, &repl_config, &repl);
    if (err != ESP_OK) return err;
    ESP_ERROR_CHECK(esp_console_register_help_command());
    const esp_console_cmd_t commands[] = {
        {.command = "config", .help = "Show saved configuration", .func = config_command},
        {.command = "model", .help = "model [\"name\"]: show/set Zigbee model (1..32 printable ASCII bytes)", .func = model_command},
        {.command = "protocol", .help = "protocol [hon|smartair2]", .func = protocol_command},
        {.command = "uart", .help = "uart TX RX [9600|19200|115200] | uart off; use safe board GPIOs", .func = uart_command},
        {.command = "hon-layout", .help = "hon-layout HEADER CONTROL SENSORS; defaults: 0 10 22", .func = layout_command},
        {.command = "ac", .help = "ac status|poll; ac power/display/health on|off; ac mode off|auto|cool|heat|fan|dry; ac temp 16..30 (0.5 steps); ac fan auto|low|medium|high; ac swing off|vertical|horizontal|both", .func = ac_command},
        {.command = "zigbee", .help = "zigbee status|join|reset YES", .func = zigbee_command},
        {.command = "reboot", .help = "Restart and apply saved configuration", .func = reboot_command},
    };
    for (unsigned i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) ESP_ERROR_CHECK(esp_console_cmd_register(&commands[i]));
    puts("CKLabs Haier Zigbee console. Type 'help'. Use 'config' and 'ac status' for diagnostics.");
    return esp_console_start_repl(repl);
}
