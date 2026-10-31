#include "ac_service.h"
#include "esp_app_desc.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "usb_console.h"
#include "zigbee_device.h"

void app_main(void) {
    // Do not silently erase NVS: it also holds the Zigbee network credentials.
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    app_config_t config;
    ESP_ERROR_CHECK(app_config_load(&config));
    ESP_LOGI("main", "%s / %s", CKL_MANUFACTURER, config.model);
    ESP_LOGI("main", "Firmware %s (%s), ESP-IDF %s", esp_app_get_description()->version,
             CONFIG_IDF_TARGET, esp_app_get_description()->idf_ver);
    esp_err_t err = ac_service_start(&config);
    if (err != ESP_OK) ESP_LOGE("main", "AC UART startup: %s (console still available)", esp_err_to_name(err));
    ESP_ERROR_CHECK(zigbee_device_start(&config));
    ESP_ERROR_CHECK(usb_console_start(&config));
}
