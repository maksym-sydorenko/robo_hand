// Records in flash (NVS).
#pragma once

#include <stddef.h>

#include "esp_err.h"

esp_err_t storage_init(void);

// Fails if there is no such record or it has another size (written by another version).
esp_err_t storage_load(const char *name, void *data, size_t size);
esp_err_t storage_save(const char *name, const void *data, size_t size);
