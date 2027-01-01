#include "storage.h"

#include "esp_check.h"
#include "nvs_flash.h"

#define NVS_NAMESPACE "hand"

static const char *TAG = "storage";

esp_err_t storage_init(void) {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "erase");
        err = nvs_flash_init();
    }
    return err;
}

esp_err_t storage_load(const char *name, void *data, size_t size) {
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs);
    if (err != ESP_OK) {
        return err;               // ESP_ERR_NVS_NOT_FOUND on the first boot
    }
    size_t found = 0;
    err = nvs_get_blob(nvs, name, NULL, &found);
    if (err == ESP_OK && found != size) {
        err = ESP_ERR_INVALID_SIZE;
    }
    if (err == ESP_OK) {
        err = nvs_get_blob(nvs, name, data, &found);
    }
    nvs_close(nvs);
    return err;
}

esp_err_t storage_save(const char *name, const void *data, size_t size) {
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(nvs, name, data, size);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}
