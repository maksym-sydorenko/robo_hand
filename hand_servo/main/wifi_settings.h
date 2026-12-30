// SET_WIFI payload. No ESP-IDF dependencies.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "secure_link.h"

#define WIFI_SSID_MAX 32
#define WIFI_PASSWORD_MIN 8
#define WIFI_PASSWORD_MAX 63

// What is kept in flash. An empty ssid: Wi-Fi is off.
typedef struct {
    char ssid[WIFI_SSID_MAX + 1];
    char password[WIFI_PASSWORD_MAX + 1];      // empty: open network
    uint8_t key[SL_KEY_SIZE];
} wifi_settings_t;

// ssid length, ssid, password length, password, key; or a single 0 to turn Wi-Fi off.
bool wifi_settings_parse(const uint8_t *payload, uint8_t len, wifi_settings_t *out);
