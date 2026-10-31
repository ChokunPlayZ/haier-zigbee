idf_component_register(
    SRCS "main.c" "app_config.c" "ac_service.cpp" "usb_console.c" "zigbee_device.c" "zigbee_thermostat.c"
    INCLUDE_DIRS "."
    REQUIRES haier console nvs_flash esp_driver_uart esp_driver_gpio esp_timer esp_event esp_app_format esp-zigbee-lib
)
