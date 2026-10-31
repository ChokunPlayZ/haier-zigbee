#include "zigbee_device.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include "ac_service.h"
#include "esp_log.h"
#include "esp_zigbee.h"
#include "ezbee/zha.h"
#include "freertos/task.h"

static const char *TAG = "zigbee";
static const uint8_t ENDPOINT = 1;
static atomic_bool ready;
static atomic_bool joined;
static uint8_t model[CKL_MODEL_MAX + 1];
static const uint8_t manufacturer[] = "\x06" CKL_MANUFACTURER;
static bool publishing; // accessed only while the Zigbee lock is held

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
    } else { message->out.result = EZB_ZCL_STATUS_UNSUP_ATTRIB; return; }
    esp_err_t err = ac_submit(command);
    message->out.result = err == ESP_OK ? EZB_ZCL_STATUS_SUCCESS :
                          err == ESP_ERR_INVALID_ARG ? EZB_ZCL_STATUS_INVALID_VALUE : EZB_ZCL_STATUS_FAIL;
    if (err != ESP_OK) ESP_LOGW(TAG, "AC write rejected: %s", esp_err_to_name(err));
}

static void create_device(void) {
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
    reporting_access(thermostat, EZB_ZCL_ATTR_THERMOSTAT_SYSTEM_MODE_ID, true);
    reporting_access(thermostat, EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_COOLING_SETPOINT_ID, true);
    reporting_access(thermostat, EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_HEATING_SETPOINT_ID, true);
    ezb_zcl_fan_control_cluster_server_config_t fan = {.fan_mode = AC_FAN_AUTO, .fan_mode_sequence = 2};
    ezb_zcl_cluster_desc_t fan_cluster = ezb_zcl_fan_control_create_cluster_desc(&fan, EZB_ZCL_CLUSTER_SERVER);
    assert(fan_cluster);
    reporting_access(fan_cluster, EZB_ZCL_ATTR_FAN_CONTROL_FAN_MODE_ID, true);
    ESP_ERROR_CHECK(ezb_af_endpoint_add_cluster_desc(endpoint, fan_cluster));
    ESP_ERROR_CHECK(ezb_af_device_add_endpoint_desc(device, endpoint));
    ESP_ERROR_CHECK(ezb_af_device_desc_register(device));
    ezb_zcl_core_action_handler_register(action_handler);
}

static void set_attribute(uint16_t cluster, uint16_t attribute, void *value) {
    ezb_zcl_status_t status = ezb_zcl_set_attr_value(ENDPOINT, cluster, EZB_ZCL_CLUSTER_SERVER,
        attribute, EZB_ZCL_STD_MANUF_CODE, value, false);
    if (status != EZB_ZCL_STATUS_SUCCESS) ESP_LOGW(TAG, "Attribute 0x%04x/0x%04x: 0x%02x", cluster, attribute, status);
}

static void publish_task(void *arg) {
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        if (!atomic_load(&ready)) continue;
        ac_state_t state = ac_get_state();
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
