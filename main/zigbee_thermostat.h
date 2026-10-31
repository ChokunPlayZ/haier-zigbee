#pragma once

#include "ezbee/error.h"

#ifdef __cplusplus
extern "C" {
#endif

// Register before creating/registering the standard thermostat endpoint.
ezb_err_t zigbee_thermostat_register(void);

#ifdef __cplusplus
}
#endif
