#include "zigbee_thermostat.h"

#include <string.h>
#include "ac_types.h"
#include "ezbee/zcl/cluster/custom.h"
#include "ezbee/zcl/cluster/thermostat_desc.h"

static ezb_zcl_status_t check_value(uint16_t id, uint8_t endpoint, void *value) {
    (void)endpoint;
    if (!value) return EZB_ZCL_STATUS_INVALID_VALUE;
    if (id == EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_COOLING_SETPOINT_ID ||
        id == EZB_ZCL_ATTR_THERMOSTAT_OCCUPIED_HEATING_SETPOINT_ID) {
        int16_t target;
        memcpy(&target, value, sizeof(target));
        return target >= 1600 && target <= 3000 && target % 50 == 0 ?
            EZB_ZCL_STATUS_SUCCESS : EZB_ZCL_STATUS_INVALID_VALUE;
    }
    if (id == EZB_ZCL_ATTR_THERMOSTAT_SYSTEM_MODE_ID) {
        uint8_t mode = *(const uint8_t *)value;
        return mode < 16 && (AC_ALL_MODES & (1U << mode)) ?
            EZB_ZCL_STATUS_SUCCESS : EZB_ZCL_STATUS_INVALID_VALUE;
    }
    // Allow UART publication, including the unknown local-temperature sentinel.
    // Remote writes still pass stack type/access checks and action_handler/ac_submit.
    return EZB_ZCL_STATUS_SUCCESS;
}

ezb_err_t zigbee_thermostat_register(void) {
    // ESP Zigbee 2.0.5 keeps the first registered handlers for a cluster/role.
    // Its default thermostat check enforces cool >= heat + deadband, even with
    // no deadband attribute. Both setpoints alias one AC target, so that check
    // rejects cooling decreases and heating increases before action_handler.
    // Use attribute-based control only; schedules/cluster commands are not implemented.
    static const ezb_zcl_custom_cluster_handlers_t handlers = {
        .cluster_id = EZB_ZCL_CLUSTER_ID_THERMOSTAT,
        .cluster_role = EZB_ZCL_CLUSTER_SERVER,
        .check_value_cb = check_value,
    };
    return ezb_zcl_custom_cluster_handlers_register(&handlers);
}
