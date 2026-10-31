#include <cassert>
#include <cstring>
#include <iostream>
#include <map>
#include <string>
#include <vector>
#include "app_config.h"
#include "nvs.h"

static std::map<std::string, std::vector<uint8_t>> storage;
static int commits;
extern "C" {
esp_err_t nvs_open(const char *name, int, nvs_handle_t *handle) {
    assert(!strcmp(name, "ckl_config")); *handle = 1; return ESP_OK;
}
esp_err_t nvs_get_blob(nvs_handle_t, const char *key, void *out, size_t *size) {
    auto found = storage.find(key);
    if (found == storage.end()) return ESP_ERR_NVS_NOT_FOUND;
    if (*size < found->second.size()) return ESP_ERR_NVS_INVALID_LENGTH;
    *size = found->second.size(); std::memcpy(out, found->second.data(), *size); return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t, const char *key, const void *data, size_t size) {
    const auto *p = static_cast<const uint8_t *>(data); storage[key] = {p, p + size}; return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t) { ++commits; return ESP_OK; }
void nvs_close(nvs_handle_t) {}
}

int main() {
    app_config_t c{};
    assert(app_config_load(&c) == ESP_OK && app_config_valid(&c));
    assert(c.tx_pin == -1 && c.rx_pin == -1 && c.options.big_data && c.options.answer_timeout_ms == 1000);
    // A v1 NVS blob must retain the user's identity and wiring without clearing any namespace.
    struct Legacy {
        char model[33]; haier_variant_t protocol;
        int tx_pin, rx_pin, baud, header, control, sensors;
    } legacy{"CKL-Bedroom", HAIER_SMARTAIR2, 4, 5, 19200, 3, 14, 24};
    nvs_set_blob(1, "config_v1", &legacy, sizeof(legacy));
    assert(app_config_load(&c) == ESP_OK && !strcmp(c.model, "CKL-Bedroom"));
    assert(c.protocol == HAIER_SMARTAIR2 && c.tx_pin == 4 && c.rx_pin == 5 && c.baud == 19200);
    assert(c.hon_header_size == 3 && c.hon_control_size == 14 && c.hon_sensors_size == 24 && c.options.big_data);
    c.options.control_method = AC_CONTROL_SINGLE; c.options.alternative_swing = true;
    assert(app_config_save(&c) == ESP_OK && commits == 1 && storage.count("config_v1") && storage.count("config_v2"));
    app_config_t loaded{};
    assert(app_config_load(&loaded) == ESP_OK && loaded.options.control_method == AC_CONTROL_SINGLE && loaded.options.alternative_swing);
    for (auto invalid : {0, 99, 10001}) {
        loaded = c; loaded.options.answer_timeout_ms = invalid;
        assert(!app_config_valid(&loaded));
    }
    for (auto invalid : {0, 1999, 10001}) {
        loaded = c; loaded.options.poll_interval_ms = invalid;
        assert(!app_config_valid(&loaded));
    }
    loaded = c; loaded.options.supported_modes = 0;
    assert(!app_config_valid(&loaded));
    loaded = c; loaded.options.supported_swings = 16;
    assert(!app_config_valid(&loaded));
    loaded = c; loaded.options.supported_presets = 32;
    assert(!app_config_valid(&loaded));
    loaded = c; loaded.tx_pin = 27;
    assert(!app_config_valid(&loaded));
    loaded = c; loaded.rx_pin = loaded.tx_pin;
    assert(!app_config_valid(&loaded));
    storage["config_v2"].pop_back();
    assert(app_config_load(&loaded) == ESP_ERR_INVALID_STATE);
    assert(commits == 1); // load/migration never writes or silently repairs corrupt settings
    std::cout << "Haier configuration tests passed\n";
}
