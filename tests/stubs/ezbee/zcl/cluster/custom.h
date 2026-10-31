#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "ezbee/error.h"

typedef uint8_t ezb_zcl_status_t;
#define EZB_ZCL_STATUS_SUCCESS 0x00
#define EZB_ZCL_STATUS_INVALID_VALUE 0x87
#define EZB_ZCL_CLUSTER_ID_THERMOSTAT 0x0201
#define EZB_ZCL_CLUSTER_SERVER 0x01

typedef struct ezb_zcl_cmd_hdr_s ezb_zcl_cmd_hdr_t;
typedef struct {
    uint16_t cluster_id;
    uint8_t cluster_role;
    ezb_zcl_status_t (*check_value_cb)(uint16_t, uint8_t, void *);
    void (*write_attr_cb)(uint8_t, uint16_t, void *, uint16_t);
    uint8_t (*cmd_disc_cb)(bool, uint8_t **);
    ezb_zcl_status_t (*process_cmd_cb)(const ezb_zcl_cmd_hdr_t *, const uint8_t *, uint16_t);
} ezb_zcl_custom_cluster_handlers_t;

#ifdef __cplusplus
extern "C" {
#endif
ezb_err_t ezb_zcl_custom_cluster_handlers_register(const ezb_zcl_custom_cluster_handlers_t *handlers);
#ifdef __cplusplus
}
#endif
