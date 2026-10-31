#include "zigbee_device.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "ac_service.h"
#include "haier_zigbee.h"
#include "zigbee_thermostat.h"
#include "esp_log.h"
#include "esp_zigbee.h"
#include "ezbee/zha.h"
#include "ezbee/zcl/cluster/custom.h"
#include "freertos/task.h"

static const char *TAG = "zigbee";
static const uint8_t ENDPOINT = 1;
static atomic_bool ready;
static atomic_bool joined;
static uint8_t model[CKL_MODEL_MAX + 1];
static const uint8_t manufacturer[] = "\x06" CKL_MANUFACTURER;
static bool publishing; // accessed only while the Zigbee lock is held
static app_config_t active_config;

typedef struct { uint16_t id; uint8_t type; ac_command_kind_t command; } extra_control_t;
static const extra_control_t extra_controls[] = {
    {CKL_ATTR_SWING, EZB_ZCL_ATTR_TYPE_ENUM8, AC_CMD_SWING},
    {CKL_ATTR_DISPLAY, EZB_ZCL_ATTR_TYPE_BOOL, AC_CMD_DISPLAY},
    {CKL_ATTR_HEALTH, EZB_ZCL_ATTR_TYPE_BOOL, AC_CMD_HEALTH},
    {CKL_ATTR_PRESET, EZB_ZCL_ATTR_TYPE_ENUM8, AC_CMD_PRESET},
    {CKL_ATTR_QUIET, EZB_ZCL_ATTR_TYPE_BOOL, AC_CMD_QUIET},
    {CKL_ATTR_BEEPER, EZB_ZCL_ATTR_TYPE_BOOL, AC_CMD_BEEPER},
    {CKL_ATTR_VERTICAL, EZB_ZCL_ATTR_TYPE_ENUM8, AC_CMD_VERTICAL},
    {CKL_ATTR_HORIZONTAL, EZB_ZCL_ATTR_TYPE_ENUM8, AC_CMD_HORIZONTAL},
    {CKL_ATTR_SELF_CLEAN, EZB_ZCL_ATTR_TYPE_BOOL, AC_CMD_SELF_CLEAN},
    {CKL_ATTR_STERI_CLEAN, EZB_ZCL_ATTR_TYPE_BOOL, AC_CMD_STERI_CLEAN},
    {CKL_ATTR_TOGGLE, EZB_ZCL_ATTR_TYPE_BOOL, AC_CMD_TOGGLE},
    {CKL_ATTR_RESET, EZB_ZCL_ATTR_TYPE_BOOL, AC_CMD_RESET_PROTOCOL},
    {CKL_ATTR_SWING_VERTICAL, EZB_ZCL_ATTR_TYPE_BOOL, AC_CMD_SWING_VERTICAL},
    {CKL_ATTR_SWING_HORIZONTAL, EZB_ZCL_ATTR_TYPE_BOOL, AC_CMD_SWING_HORIZONTAL},
    {CKL_ATTR_ECO, EZB_ZCL_ATTR_TYPE_BOOL, AC_CMD_ECO},
};

static ezb_zcl_status_t command_result(esp_err_t err) {
    return err == ESP_OK ? EZB_ZCL_STATUS_SUCCESS :
           err == ESP_ERR_INVALID_ARG ? EZB_ZCL_STATUS_INVALID_VALUE :
           err == ESP_ERR_NOT_SUPPORTED ? EZB_ZCL_STATUS_UNSUP_ATTRIB : EZB_ZCL_STATUS_FAIL;
}

static void reporting_access(ezb_zcl_cluster_desc_t cluster, uint16_t id, bool writable) {
    ezb_zcl_attr_desc_t attribute = ezb_zcl_cluster_get_attr_desc(cluster, id, EZB_ZCL_STD_MANUF_CODE);
    assert(attribute);
    // Do not persist requested climate attributes: only UART feedback is authoritative.
    ESP_ERROR_CHECK(ezb_zcl_attr_desc_set_access(attribute, EZB_ZCL_ATTR_ACCESS_READ |
        EZB_ZCL_ATTR_ACCESS_REPORTING | (writable ? EZB_ZCL_ATTR_ACCESS_WRITE : 0)));
}

static bool signal_handler(const ezb_app_signal_t *signal) {
    ezb_app_signal_type_t type = ezb_app_signal_get_type(signal);
    switch (type) {
    case EZB_ZDO_SIGNAL_SKIP_STARTUP:
        ezb_bdb_start_top_level_commissioning(EZB_BDB_MODE_INITIALIZATION);
        break;
    case EZB_BDB_SIGNAL_DEVICE_FIRST_START:
    case EZB_BDB_SIGNAL_DEVICE_REBOOT: {
        ezb_bdb_comm_status_t status = *(const ezb_bdb_comm_status_t *)ezb_app_signal_get_params(signal);
        atomic_store(&ready, status == EZB_BDB_STATUS_SUCCESS);
        if (status == EZB_BDB_STATUS_SUCCESS) {
            atomic_store(&joined, !ezb_bdb_is_factory_new());
            ESP_LOGI(TAG, "%s", atomic_load(&joined) ? "Restored network" : "Ready; use 'zigbee join' to pair");
        } else ESP_LOGE(TAG, "Initialization failed (0x%02x); reboot to retry", status);
        break;
    }
    case EZB_BDB_SIGNAL_STEERING: {
        ezb_bdb_comm_status_t status = *(const ezb_bdb_comm_status_t *)ezb_app_signal_get_params(signal);
        if (status == EZB_BDB_STATUS_SUCCESS) {
            atomic_store(&joined, true);
            ESP_LOGI(TAG, "Joined PAN 0x%04x on channel %u", ezb_nwk_get_panid(), ezb_nwk_get_current_channel());
        } else ESP_LOGW(TAG, "Pairing failed (0x%02x). Enable permit-join on coordinator, then 'zigbee join'", status);
        break;
    }
    case EZB_ZDO_SIGNAL_LEAVE:
        atomic_store(&joined, false);
        break;
    default:
        ESP_LOGD(TAG, "%s", ezb_app_signal_to_string(type));
        break;
    }
    return true;
}

static void action_handler(ezb_zcl_core_action_callback_id_t id, void *data) {
    if (id != EZB_ZCL_CORE_SET_ATTR_VALUE_CB_ID || !data || publishing) return;
    ezb_zcl_set_attr_value_message_t *message = data;
    if (message->info.status != EZB_ZCL_STATUS_SUCCESS || message->info.dst_ep != ENDPOINT ||
        message->info.cluster_role != EZB_ZCL_CLUSTER_SERVER) return;
    const ezb_zcl_attribute_t *attr = &message->in.attribute;
    if (!attr->data.value) { message->out.result = EZB_ZCL_STATUS_INVALID_VALUE; return; }
    ac_command_t command;
    if (message->info.cluster_id == EZB_ZCL_CLUSTER_ID_THERMOSTAT) {
        if (attr->id == EZB_ZCL_ATTR_THERMOSTAT_SYSTEM_MODE_ID && attr->data.type == EZB_ZCL_ATTR_TYPE_ENUM8) {
            command = (ac_command_t){AC_CMD_MODE, *(const uint8_t *)attr->data.value};
        } else if ((attr->id == EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_COOLING_SETPOINT_ID ||
                    attr->id == EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_HEATING_SETPOINT_ID) &&
                   attr->data.type == EZB_ZCL_ATTR_TYPE_INT16) {
            int16_t value;
            memcpy(&value, attr->data.value, sizeof(value));
            command = (ac_command_t){AC_CMD_TEMPERATURE, value};
        } else { message->out.result = EZB_ZCL_STATUS_UNSUP_ATTRIB; return; }
    } else if (message->info.cluster_id == EZB_ZCL_CLUSTER_ID_FAN_CONTROL &&
               attr->id == EZB_ZCL_ATTR_FAN_CONTROL_FAN_MODE_ID && attr->data.type == EZB_ZCL_ATTR_TYPE_ENUM8) {
        uint8_t fan = *(const uint8_t *)attr->data.value;
        // A split AC cannot stop only the fan independently: FanMode=Off powers it off.
        command = fan == 0 ? (ac_command_t){AC_CMD_POWER, 0} : (ac_command_t){AC_CMD_FAN, fan};
    } else if (message->info.cluster_id == CKL_HAIER_CLUSTER) {
        const extra_control_t *control = NULL;
        for (unsigned i = 0; i < sizeof(extra_controls) / sizeof(extra_controls[0]); ++i)
            if (extra_controls[i].id == attr->id) control = &extra_controls[i];
        if (!control || attr->data.type != control->type) { message->out.result = EZB_ZCL_STATUS_UNSUP_ATTRIB; return; }
        uint8_t value = *(const uint8_t *)attr->data.value;
        command = (ac_command_t){control->command, value};
        if (attr->id >= CKL_ATTR_SELF_CLEAN && attr->id <= CKL_ATTR_RESET) {
            if (value != 1) { message->out.result = EZB_ZCL_STATUS_INVALID_VALUE; return; }
            if (command.kind == AC_CMD_TOGGLE || command.kind == AC_CMD_RESET_PROTOCOL) command.value = 0;
        }
    } else { message->out.result = EZB_ZCL_STATUS_UNSUP_ATTRIB; return; }
    esp_err_t err = ac_submit(command);
    message->out.result = command_result(err);
    if (err != ESP_OK) ESP_LOGW(TAG, "AC write rejected: %s", esp_err_to_name(err));
}

static void add_extra(ezb_zcl_cluster_desc_t cluster, uint16_t id, uint8_t type, const void *value, bool writable) {
    ESP_ERROR_CHECK(ezb_zcl_custom_cluster_desc_add_attr(cluster, id, type,
        EZB_ZCL_ATTR_ACCESS_READ | EZB_ZCL_ATTR_ACCESS_REPORTING | (writable ? EZB_ZCL_ATTR_ACCESS_WRITE : 0), value));
}

static ezb_zcl_status_t extra_command(const ezb_zcl_cmd_hdr_t *header, const uint8_t *payload, uint16_t size) {
    if (header->dst_ep != ENDPOINT || EZB_ZCL_CMD_FC_IS_TO_CLI_DIRECTION(header->fc)) return EZB_ZCL_STATUS_FAIL;
    if (header->cmd_id == 0 && size == 0) return command_result(ac_submit((ac_command_t){AC_CMD_POLL, 0}));
    // Custom UART message: explicit acknowledgement, frame type, octet-string payload.
    if (header->cmd_id != 1 || !payload || size < 3 || payload[0] != 0xA5 || size != 3U + payload[2])
        return EZB_ZCL_STATUS_INVALID_VALUE;
    return command_result(ac_send_custom(payload[1], payload + 3, payload[2]));
}

static void create_extra_cluster(ezb_af_ep_desc_t endpoint) {
    const ezb_zcl_custom_cluster_config_t cfg = {.cluster_id = CKL_HAIER_CLUSTER};
    ezb_zcl_cluster_desc_t cluster = ezb_zcl_custom_create_cluster_desc(&cfg, EZB_ZCL_CLUSTER_SERVER);
    assert(cluster);
    uint8_t zero = 0, unknown = 0xFF, binary_unknown = 2;
    uint16_t invalid = UINT16_MAX;
    uint32_t sequence = 0;
    uint64_t alarms = 0;
    int16_t temperature = INT16_MIN;
    uint8_t protocol = active_config.protocol, method = active_config.options.control_method;
    if (protocol == HAIER_SMARTAIR2 && method == AC_CONTROL_SINGLE) method = AC_CONTROL_GROUP;
    uint8_t presets = active_config.options.supported_presets &
                      ~(1U << (protocol == HAIER_HON ? AC_PRESET_COMFORT : AC_PRESET_SLEEP));
    add_extra(cluster, CKL_ATTR_PROTOCOL, EZB_ZCL_ATTR_TYPE_ENUM8, &protocol, false);
    add_extra(cluster, CKL_ATTR_ONLINE, EZB_ZCL_ATTR_TYPE_BOOL, &zero, false);
    add_extra(cluster, CKL_ATTR_MODES, EZB_ZCL_ATTR_TYPE_MAP16, &active_config.options.supported_modes, false);
    add_extra(cluster, CKL_ATTR_SWINGS, EZB_ZCL_ATTR_TYPE_MAP8, &active_config.options.supported_swings, false);
    add_extra(cluster, CKL_ATTR_PRESETS, EZB_ZCL_ATTR_TYPE_MAP8, &presets, false);
    add_extra(cluster, CKL_ATTR_CONTROL_METHOD, EZB_ZCL_ATTR_TYPE_ENUM8, &method, false);
    for (unsigned i = 0; i < sizeof(extra_controls) / sizeof(extra_controls[0]); ++i) {
        ac_command_kind_t cmd = extra_controls[i].command;
        bool hon_only = cmd == AC_CMD_QUIET || cmd == AC_CMD_BEEPER || cmd == AC_CMD_VERTICAL ||
                        cmd == AC_CMD_HORIZONTAL || cmd == AC_CMD_SELF_CLEAN || cmd == AC_CMD_STERI_CLEAN || cmd == AC_CMD_ECO;
        if (protocol == HAIER_SMARTAIR2 && hon_only) continue;
        if (method == AC_CONTROL_SINGLE && (cmd == AC_CMD_STERI_CLEAN || cmd == AC_CMD_ECO)) continue;
        add_extra(cluster, extra_controls[i].id, extra_controls[i].type, &zero,
                  method != AC_CONTROL_MONITOR || cmd == AC_CMD_RESET_PROTOCOL);
    }
    add_extra(cluster, CKL_ATTR_CLEANING, EZB_ZCL_ATTR_TYPE_ENUM8, &zero, false);
    add_extra(cluster, CKL_ATTR_HUMIDITY, EZB_ZCL_ATTR_TYPE_UINT16, &invalid, false);
    add_extra(cluster, CKL_ATTR_OUTDOOR, EZB_ZCL_ATTR_TYPE_INT16, &temperature, false);
    add_extra(cluster, CKL_ATTR_ERROR, EZB_ZCL_ATTR_TYPE_UINT8, &unknown, false);
    for (uint16_t id = CKL_ATTR_INDOOR_COIL; id <= CKL_ATTR_OUT_AIR; ++id)
        add_extra(cluster, id, EZB_ZCL_ATTR_TYPE_INT16, &temperature, false);
    for (uint16_t id = CKL_ATTR_POWER; id <= CKL_ATTR_EXPANSION; ++id)
        add_extra(cluster, id, EZB_ZCL_ATTR_TYPE_UINT16, &invalid, false);
    for (uint16_t id = CKL_ATTR_OUTDOOR_FAN; id <= CKL_ATTR_ELECTRIC_HEATING; ++id)
        add_extra(cluster, id, EZB_ZCL_ATTR_TYPE_ENUM8, &binary_unknown, false);
    add_extra(cluster, CKL_ATTR_ALARM_COUNT, EZB_ZCL_ATTR_TYPE_UINT8, &unknown, false);
    add_extra(cluster, CKL_ATTR_ALARMS, EZB_ZCL_ATTR_TYPE_MAP64, &alarms, false);
    add_extra(cluster, CKL_ATTR_ALARM_SEQUENCE, EZB_ZCL_ATTR_TYPE_UINT32, &sequence, false);
    add_extra(cluster, CKL_ATTR_STATUS_SEQUENCE, EZB_ZCL_ATTR_TYPE_UINT32, &sequence, false);
    // Allocate capacity for the full strings, even before the first UART reply.
    uint8_t text[9] = {8, ' ', ' ', ' ', ' ', ' ', ' ', ' ', ' '};
    for (uint16_t id = CKL_ATTR_APPLIANCE; id <= CKL_ATTR_HARDWARE_VERSION; ++id)
        add_extra(cluster, id, EZB_ZCL_ATTR_TYPE_STRING, text, false);
    uint8_t raw[AC_RAW_MAX + 1] = {AC_RAW_MAX};
    add_extra(cluster, CKL_ATTR_RAW_STATUS, EZB_ZCL_ATTR_TYPE_OCTSTR, raw, false);
    add_extra(cluster, CKL_ATTR_CUSTOM_REPLY_TYPE, EZB_ZCL_ATTR_TYPE_UINT8, &zero, false);
    add_extra(cluster, CKL_ATTR_CUSTOM_REPLY, EZB_ZCL_ATTR_TYPE_OCTSTR, raw, false);
    add_extra(cluster, CKL_ATTR_CUSTOM_SEQUENCE, EZB_ZCL_ATTR_TYPE_UINT32, &sequence, false);
    ESP_ERROR_CHECK(ezb_af_endpoint_add_cluster_desc(endpoint, cluster));
    static const ezb_zcl_custom_cluster_handlers_t handlers = {.cluster_id = CKL_HAIER_CLUSTER,
        .cluster_role = EZB_ZCL_CLUSTER_SERVER, .process_cmd_cb = extra_command};
    ESP_ERROR_CHECK(ezb_zcl_custom_cluster_handlers_register(&handlers));
}

static void create_device(void) {
    ESP_ERROR_CHECK(zigbee_thermostat_register());
    ezb_af_device_desc_t device = ezb_af_create_device_desc();
    ezb_zha_thermostat_config_t cfg = EZB_ZHA_THERMOSTAT_CONFIG();
    cfg.basic_cfg.power_source = 1; // mains-powered aircon adapter
    cfg.thermostat_cfg.local_temperature = INT16_MIN; // unknown until an actual UART status
    cfg.thermostat_cfg.system_mode = AC_OFF;
    cfg.thermostat_cfg.control_sequence_of_operation = 4; // heating and cooling
    ezb_af_ep_desc_t endpoint = ezb_zha_create_thermostat(ENDPOINT, &cfg);
    assert(device && endpoint);
    ezb_zcl_cluster_desc_t basic = ezb_af_endpoint_get_cluster_desc(endpoint, EZB_ZCL_CLUSTER_ID_BASIC, EZB_ZCL_CLUSTER_SERVER);
    ESP_ERROR_CHECK(ezb_zcl_basic_cluster_desc_add_attr(basic, EZB_ZCL_ATTR_BASIC_MANUFACTURER_NAME_ID, manufacturer));
    ESP_ERROR_CHECK(ezb_zcl_basic_cluster_desc_add_attr(basic, EZB_ZCL_ATTR_BASIC_MODEL_IDENTIFIER_ID, model));
    ezb_zcl_cluster_desc_t thermostat = ezb_af_endpoint_get_cluster_desc(endpoint, EZB_ZCL_CLUSTER_ID_THERMOSTAT, EZB_ZCL_CLUSTER_SERVER);
    int16_t target = 2400, minimum = 1600, maximum = 3000;
    uint16_t targets[] = {EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_COOLING_SETPOINT_ID,
                          EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_HEATING_SETPOINT_ID};
    for (unsigned i = 0; i < sizeof(targets) / sizeof(targets[0]); ++i)
        ESP_ERROR_CHECK(ezb_zcl_thermostat_cluster_desc_add_attr(thermostat, targets[i], &target));
    uint16_t minima[] = {EZB_ZCL_ATTR_THERMOSTAT_ABS_MIN_HEAT_SETPOINT_LIMIT_ID,
                         EZB_ZCL_ATTR_THERMOSTAT_ABS_MIN_COOL_SETPOINT_LIMIT_ID,
                         EZB_ZCL_ATTR_THERMOSTAT_MIN_HEAT_SETPOINT_LIMIT_ID,
                         EZB_ZCL_ATTR_THERMOSTAT_MIN_COOL_SETPOINT_LIMIT_ID};
    uint16_t maxima[] = {EZB_ZCL_ATTR_THERMOSTAT_ABS_MAX_HEAT_SETPOINT_LIMIT_ID,
                         EZB_ZCL_ATTR_THERMOSTAT_ABS_MAX_COOL_SETPOINT_LIMIT_ID,
                         EZB_ZCL_ATTR_THERMOSTAT_MAX_HEAT_SETPOINT_LIMIT_ID,
                         EZB_ZCL_ATTR_THERMOSTAT_MAX_COOL_SETPOINT_LIMIT_ID};
    for (unsigned i = 0; i < sizeof(minima) / sizeof(minima[0]); ++i) {
        ESP_ERROR_CHECK(ezb_zcl_thermostat_cluster_desc_add_attr(thermostat, minima[i], &minimum));
        ESP_ERROR_CHECK(ezb_zcl_thermostat_cluster_desc_add_attr(thermostat, maxima[i], &maximum));
    }
    reporting_access(thermostat, EZB_ZCL_ATTR_THERMOSTAT_LOCAL_TEMPERATURE_ID, false);
    bool writable = active_config.options.control_method != AC_CONTROL_MONITOR;
    reporting_access(thermostat, EZB_ZCL_ATTR_THERMOSTAT_SYSTEM_MODE_ID, writable);
    reporting_access(thermostat, EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_COOLING_SETPOINT_ID, writable);
    reporting_access(thermostat, EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_HEATING_SETPOINT_ID, writable);
    ezb_zcl_fan_control_cluster_server_config_t fan = {.fan_mode = AC_FAN_AUTO, .fan_mode_sequence = 2};
    ezb_zcl_cluster_desc_t fan_cluster = ezb_zcl_fan_control_create_cluster_desc(&fan, EZB_ZCL_CLUSTER_SERVER);
    assert(fan_cluster);
    reporting_access(fan_cluster, EZB_ZCL_ATTR_FAN_CONTROL_FAN_MODE_ID, writable);
    ESP_ERROR_CHECK(ezb_af_endpoint_add_cluster_desc(endpoint, fan_cluster));
    create_extra_cluster(endpoint);
    ESP_ERROR_CHECK(ezb_af_device_add_endpoint_desc(device, endpoint));
    ESP_ERROR_CHECK(ezb_af_device_desc_register(device));
    ezb_zcl_core_action_handler_register(action_handler);
}

static void set_attribute(uint16_t cluster, uint16_t attribute, void *value) {
    ezb_zcl_status_t status = ezb_zcl_set_attr_value(ENDPOINT, cluster, EZB_ZCL_CLUSTER_SERVER,
        attribute, EZB_ZCL_STD_MANUF_CODE, value, false);
    if (status != EZB_ZCL_STATUS_SUCCESS) ESP_LOGW(TAG, "Attribute 0x%04x/0x%04x: 0x%02x", cluster, attribute, status);
}

static void extra_u8(uint16_t id, uint8_t value) { set_attribute(CKL_HAIER_CLUSTER, id, &value); }
static void extra_u16(uint16_t id, uint16_t value) { set_attribute(CKL_HAIER_CLUSTER, id, &value); }
static void extra_temperature(uint16_t id, bool valid, int16_t value) {
    int16_t temperature = valid ? value : INT16_MIN;
    set_attribute(CKL_HAIER_CLUSTER, id, &temperature);
}

static void publish_extra(const ac_state_t *s, const ac_diagnostics_t *d) {
    extra_u8(CKL_ATTR_ONLINE, s->online);
    if (s->valid) {
        extra_u8(CKL_ATTR_SWING, s->swing); extra_u8(CKL_ATTR_DISPLAY, s->display);
        extra_u8(CKL_ATTR_SWING_VERTICAL, !!(s->swing & AC_SWING_VERTICAL));
        extra_u8(CKL_ATTR_SWING_HORIZONTAL, !!(s->swing & AC_SWING_HORIZONTAL));
        extra_u8(CKL_ATTR_HEALTH, s->health); extra_u8(CKL_ATTR_PRESET, s->preset);
        extra_u8(CKL_ATTR_CLEANING, s->cleaning);
        if (active_config.protocol == HAIER_HON) {
            extra_u8(CKL_ATTR_QUIET, s->quiet); extra_u8(CKL_ATTR_BEEPER, d->beeper);
            if (active_config.options.control_method != AC_CONTROL_SINGLE) extra_u8(CKL_ATTR_ECO, s->eco);
            extra_u8(CKL_ATTR_VERTICAL, s->vertical); extra_u8(CKL_ATTR_HORIZONTAL, s->horizontal);
        }
    }
    extra_u8(CKL_ATTR_ERROR, s->online && active_config.protocol == HAIER_HON ? s->error : 0xFF);
    extra_u16(CKL_ATTR_HUMIDITY, (s->sensors_valid & AC_SENSOR_HUMIDITY) ? s->humidity * 100 : UINT16_MAX);
    extra_temperature(CKL_ATTR_OUTDOOR, s->sensors_valid & AC_SENSOR_OUTDOOR, s->outdoor_temperature);
    bool big = s->sensors_valid & AC_SENSOR_BIG_DATA;
    const int16_t temperatures[] = {s->indoor_coil_temperature, s->outdoor_coil_temperature,
        s->outdoor_defrost_temperature, s->outdoor_in_air_temperature, s->outdoor_out_air_temperature};
    for (unsigned i = 0; i < 5; ++i) extra_temperature(CKL_ATTR_INDOOR_COIL + i, big, temperatures[i]);
    const uint16_t values[] = {s->power_watts, s->compressor_frequency, s->compressor_current_tenths, s->expansion_valve};
    for (unsigned i = 0; i < 4; ++i) extra_u16(CKL_ATTR_POWER + i, big ? values[i] : UINT16_MAX);
    const uint8_t binaries[] = {s->outdoor_fan, s->defrost, s->compressor, s->indoor_fan, s->four_way_valve, s->indoor_electric_heating};
    for (unsigned i = 0; i < 6; ++i) extra_u8(CKL_ATTR_OUTDOOR_FAN + i, big ? binaries[i] : 2);
    extra_u8(CKL_ATTR_ALARM_COUNT, d->alarms_valid ? d->alarm_count : 0xFF);
    uint64_t alarms = 0;
    for (unsigned i = 0; i < 8; ++i) alarms = (alarms << 8) | d->active_alarms[i];
    set_attribute(CKL_HAIER_CLUSTER, CKL_ATTR_ALARMS, &alarms);
    set_attribute(CKL_HAIER_CLUSTER, CKL_ATTR_ALARM_SEQUENCE, (void *)&d->alarm_sequence);
    set_attribute(CKL_HAIER_CLUSTER, CKL_ATTR_STATUS_SEQUENCE, (void *)&d->status_sequence);
    if (d->hardware_valid) {
        const char *texts[] = {d->appliance_name, d->protocol_version, d->software_version, d->hardware_version};
        for (unsigned i = 0; i < 4; ++i) {
            uint8_t text[9] = {0};
            text[0] = strlen(texts[i]); memcpy(text + 1, texts[i], text[0]);
            set_attribute(CKL_HAIER_CLUSTER, CKL_ATTR_APPLIANCE + i, text);
        }
    }
    uint8_t raw[AC_RAW_MAX + 1] = {d->raw_status_size};
    memcpy(raw + 1, d->raw_status, d->raw_status_size);
    set_attribute(CKL_HAIER_CLUSTER, CKL_ATTR_RAW_STATUS, raw);
    extra_u8(CKL_ATTR_CUSTOM_REPLY_TYPE, d->custom_reply_type);
    raw[0] = d->custom_reply_size;
    memcpy(raw + 1, d->custom_reply, d->custom_reply_size);
    set_attribute(CKL_HAIER_CLUSTER, CKL_ATTR_CUSTOM_REPLY, raw);
    set_attribute(CKL_HAIER_CLUSTER, CKL_ATTR_CUSTOM_SEQUENCE, (void *)&d->custom_reply_sequence);
    for (unsigned i = 0; i < sizeof(extra_controls) / sizeof(extra_controls[0]); ++i) {
        uint16_t id = extra_controls[i].id;
        if (id < CKL_ATTR_SELF_CLEAN || id > CKL_ATTR_RESET) continue;
        if (active_config.protocol == HAIER_SMARTAIR2 && id <= CKL_ATTR_STERI_CLEAN) continue;
        if (active_config.options.control_method == AC_CONTROL_SINGLE && id == CKL_ATTR_STERI_CLEAN) continue;
        extra_u8(id, 0); // action writes are pulses, never persistent requested state
    }
}

static void publish_task(void *arg) {
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (!atomic_load(&ready)) continue;
        ac_state_t state = ac_get_state();
        ac_diagnostics_t diagnostics = ac_get_diagnostics();
        if (!esp_zigbee_lock_acquire(pdMS_TO_TICKS(100))) continue;
        publishing = true;
        int16_t temperature = state.online ? state.room_temperature : INT16_MIN;
        set_attribute(EZB_ZCL_CLUSTER_ID_THERMOSTAT, EZB_ZCL_ATTR_THERMOSTAT_LOCAL_TEMPERATURE_ID, &temperature);
        if (state.valid) {
            uint8_t mode = state.mode;
            uint8_t fan = state.power ? state.fan : 0;
            set_attribute(EZB_ZCL_CLUSTER_ID_THERMOSTAT, EZB_ZCL_ATTR_THERMOSTAT_SYSTEM_MODE_ID, &mode);
            set_attribute(EZB_ZCL_CLUSTER_ID_THERMOSTAT, EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_COOLING_SETPOINT_ID, &state.target_temperature);
            set_attribute(EZB_ZCL_CLUSTER_ID_THERMOSTAT, EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_HEATING_SETPOINT_ID, &state.target_temperature);
            set_attribute(EZB_ZCL_CLUSTER_ID_FAN_CONTROL, EZB_ZCL_ATTR_FAN_CONTROL_FAN_MODE_ID, &fan);
        }
        publish_extra(&state, &diagnostics);
        publishing = false;
        esp_zigbee_lock_release();
    }
}

static void zigbee_task(void *arg) {
    esp_zigbee_config_t config = {
        .device_config = {.device_type = EZB_NWK_DEVICE_TYPE_ROUTER, .install_code_policy = false,
                          .zczr_config = {.max_children = 10}},
        .platform_config = {.storage_partition_name = "nvs",
                            .radio_config = {.radio_mode = ESP_ZIGBEE_RADIO_MODE_NATIVE}},
    };
    ESP_ERROR_CHECK(esp_zigbee_init(&config));
    ESP_ERROR_CHECK(ezb_bdb_set_primary_channel_set(0x07FFF800)); // all Zigbee channels 11..26
    ESP_ERROR_CHECK(ezb_bdb_set_secondary_channel_set(0));
    ESP_ERROR_CHECK(ezb_app_signal_add_handler(signal_handler));
    create_device();
    ESP_ERROR_CHECK(esp_zigbee_start(false));
    esp_zigbee_launch_mainloop();
    atomic_store(&ready, false);
    vTaskDelete(NULL);
}

esp_err_t zigbee_device_start(const app_config_t *config) {
    active_config = *config;
    model[0] = strlen(config->model);
    memcpy(model + 1, config->model, model[0]);
    if (xTaskCreate(zigbee_task, "zigbee", 8192, NULL, 5, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    if (xTaskCreate(publish_task, "zigbee_status", 4096, NULL, 3, NULL) != pdPASS) return ESP_ERR_NO_MEM;
    return ESP_OK;
}

esp_err_t zigbee_join(void) {
    if (!atomic_load(&ready) || atomic_load(&joined)) return ESP_ERR_INVALID_STATE;
    if (!esp_zigbee_lock_acquire(pdMS_TO_TICKS(1000))) return ESP_ERR_TIMEOUT;
    esp_err_t err = esp_zigbee_err_to_esp(ezb_bdb_start_top_level_commissioning(EZB_BDB_MODE_NETWORK_STEERING));
    esp_zigbee_lock_release();
    return err;
}

static void reset_callback(void *arg) { esp_zigbee_factory_reset(); }

esp_err_t zigbee_reset(void) {
    if (!atomic_load(&ready)) return ESP_ERR_INVALID_STATE;
    if (!esp_zigbee_lock_acquire(pdMS_TO_TICKS(1000))) return ESP_ERR_TIMEOUT;
    esp_err_t err = esp_zigbee_task_queue_post(reset_callback, NULL);
    esp_zigbee_lock_release();
    return err;
}

void zigbee_print_status(void) {
    printf("Manufacturer: %s\nModel (active): %.*s\nRole: router\nReady: %s\nJoined: %s\n",
        CKL_MANUFACTURER, model[0], model + 1, atomic_load(&ready) ? "yes" : "no", atomic_load(&joined) ? "yes" : "no");
    if (atomic_load(&ready) && esp_zigbee_lock_acquire(pdMS_TO_TICKS(1000))) {
        printf("PAN: 0x%04x  Channel: %u  Address: 0x%04x\n", ezb_nwk_get_panid(),
            ezb_nwk_get_current_channel(), ezb_nwk_get_short_address());
        esp_zigbee_lock_release();
    }
}
