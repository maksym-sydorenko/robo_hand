#include "wifi_settings.h"

#include <string.h>

// Take a length-prefixed string; false if it does not fit or has a zero inside.
static bool take_string(const uint8_t **p, const uint8_t *end, char *out, size_t max) {
    if (*p >= end) {
        return false;
    }
    size_t len = *(*p)++;
    if (len > max || len > (size_t)(end - *p) || (len && memchr(*p, 0, len))) {
        return false;
    }
    memcpy(out, *p, len);
    out[len] = 0;
    *p += len;
    return true;
}

bool wifi_settings_parse(const uint8_t *payload, uint8_t len, wifi_settings_t *out) {
    memset(out, 0, sizeof(*out));
    if (len < 1) {
        return false;
    }
    const uint8_t *p = payload + 1, *end = payload + len;
    out->mode = payload[0];
    if (out->mode == WIFI_MODE_STATION &&
        (!take_string(&p, end, out->ssid, WIFI_SSID_MAX) || !take_string(&p, end, out->password, WIFI_PASSWORD_MAX))) {
        return false;
    }
    if (out->mode != WIFI_MODE_OFF && end - p == SL_KEY_SIZE) {
        memcpy(out->key, p, SL_KEY_SIZE);
        out->has_key = true;
        p = end;
    }
    return p == end && wifi_settings_valid(out);
}

bool wifi_settings_valid(const wifi_settings_t *s) {
    if (s->mode == WIFI_MODE_OFF || s->mode == WIFI_MODE_AP_ONLY) {
        return true;
    }
    if (s->mode != WIFI_MODE_STATION || !memchr(s->ssid, 0, sizeof(s->ssid)) || !memchr(s->password, 0, sizeof(s->password))) {
        return false;
    }
    size_t password_len = strlen(s->password);
    return s->ssid[0] != 0 && (password_len == 0 || password_len >= WIFI_PASSWORD_MIN);
}

void wifi_policy_start(wifi_policy_t *policy, uint8_t mode, uint32_t now_ms) {
    policy->ap = mode == WIFI_MODE_AP_ONLY || (mode == WIFI_MODE_STATION && policy->ap);
    policy->lost_ms = now_ms;
    policy->used_ms = now_ms;
    policy->try_ms = now_ms - WIFI_RETRY_AP_USED_MS;
}

wifi_action_t wifi_policy_step(wifi_policy_t *policy, uint8_t mode, bool connected, bool connecting,
                               int ap_clients, uint32_t now_ms) {
    if (mode != WIFI_MODE_STATION) {
        return WIFI_DO_NOTHING;
    }
    if (connected) {
        policy->lost_ms = now_ms;
        policy->try_ms = now_ms;
        if (ap_clients > 0) {
            policy->used_ms = now_ms;
        } else if (now_ms - policy->used_ms >= WIFI_AP_CLOSE_MS) {
            policy->ap = false;
        }
        return WIFI_DO_NOTHING;
    }

    policy->used_ms = now_ms;
    if (now_ms - policy->lost_ms >= WIFI_AP_AFTER_MS) {
        policy->ap = true;
        policy->lost_ms = now_ms - WIFI_AP_AFTER_MS; // stays true across the wrap of the clock
    }
    uint32_t since = now_ms - policy->try_ms;
    if (connecting) {
        if (since < WIFI_ATTEMPT_MS) {
            return WIFI_DO_NOTHING;
        }
        policy->try_ms = now_ms;
        return WIFI_DO_ABORT;
    }
    if (since < (ap_clients > 0 ? WIFI_RETRY_AP_USED_MS : WIFI_RETRY_MS)) {
        return WIFI_DO_NOTHING;
    }
    policy->try_ms = now_ms;
    return WIFI_DO_CONNECT;
}
