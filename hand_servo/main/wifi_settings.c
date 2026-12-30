#include "wifi_settings.h"

#include <string.h>

bool wifi_settings_parse(const uint8_t *payload, uint8_t len, wifi_settings_t *out) {
    memset(out, 0, sizeof(*out));
    if (len == 1 && payload[0] == 0) {
        return true;
    }
    if (len < 1) {
        return false;
    }
    uint8_t ssid_len = payload[0];
    if (ssid_len == 0 || ssid_len > WIFI_SSID_MAX || len < 2 + ssid_len) {
        return false;
    }
    uint8_t password_len = payload[1 + ssid_len];
    if ((password_len != 0 && password_len < WIFI_PASSWORD_MIN) || password_len > WIFI_PASSWORD_MAX ||
        len != 2 + ssid_len + password_len + SL_KEY_SIZE) {
        return false;
    }
    const uint8_t *password = payload + 2 + ssid_len;
    if (memchr(payload + 1, 0, ssid_len) || (password_len && memchr(password, 0, password_len))) {
        return false;
    }
    memcpy(out->ssid, payload + 1, ssid_len);
    memcpy(out->password, password, password_len);
    memcpy(out->key, password + password_len, SL_KEY_SIZE);
    return true;
}
