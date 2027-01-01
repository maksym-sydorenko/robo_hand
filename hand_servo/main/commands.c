#include "commands.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "access.h"
#include "storage.h"
#include "wifi.h"

#define PRIORITY_MS 1000

#define RECORD_HAND "settings"
#define RECORD_WIFI "wifi"

static SemaphoreHandle_t s_lock;              // guards the hand and the sources
static hand_t s_hand;
static struct {
    bool used;
    uint32_t last_ms;
} s_source[SOURCE_COUNT];

static SemaphoreHandle_t s_wifi_lock;         // guards the settings below
static wifi_settings_t s_wifi;

// Survives a restart; after a power-up it is random, which is as good.
static RTC_NOINIT_ATTR uint8_t s_boot;

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void commands_init(void) {
    s_lock = xSemaphoreCreateMutex();
    s_wifi_lock = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(s_lock && s_wifi_lock ? ESP_OK : ESP_ERR_NO_MEM);

    hand_settings_t settings;
    if (storage_load(RECORD_HAND, &settings, sizeof(settings)) != ESP_OK) {
        hand_default_settings(&settings);
    }
    hand_init(&s_hand, &settings);
    s_hand.boot = ++s_boot;
    s_hand.reset_reason = (uint8_t)esp_reset_reason();

    if (storage_load(RECORD_WIFI, &s_wifi, sizeof(s_wifi)) != ESP_OK || !wifi_settings_valid(&s_wifi)) {
        memset(&s_wifi, 0, sizeof(s_wifi));   // off
    }
    wifi_apply(&s_wifi);
}

// Whether a source may control the hand now. Call with the lock taken.
static bool admit(source_t source) {
    uint32_t now = now_ms();
    for (int higher = source + 1; higher < SOURCE_COUNT; ++higher) {
        if (s_source[higher].used && now - s_source[higher].last_ms < PRIORITY_MS) {
            return false;
        }
    }
    s_source[source].used = true;
    s_source[source].last_ms = now;
    return true;
}

static hand_status_t set_wifi(const proto_frame_t *request, source_t source) {
    wifi_settings_t settings;
    if (!wifi_settings_parse(request->payload, request->len, &settings)) {
        return STATUS_BAD_VALUE;
    }
    // Whoever sets the key owns the hand: that takes the cable. The web page may choose the
    // network, but not cut itself off.
    if (source == SOURCE_UDP || (source == SOURCE_WEB && (settings.has_key || settings.mode == WIFI_MODE_OFF))) {
        return STATUS_NOT_ALLOWED;
    }
    xSemaphoreTake(s_wifi_lock, portMAX_DELAY);
    if (!settings.has_key && settings.mode != WIFI_MODE_OFF) {
        settings.has_key = s_wifi.has_key;
        memcpy(settings.key, s_wifi.key, sizeof(settings.key));
    }
    s_wifi = settings;
    esp_err_t saved = storage_save(RECORD_WIFI, &settings, sizeof(settings));
    wifi_apply(&settings);
    xSemaphoreGive(s_wifi_lock);
    return saved == ESP_OK ? STATUS_OK : STATUS_STORAGE;
}

static hand_status_t get_access(const proto_frame_t *request, source_t source, proto_frame_t *reply) {
    if (source != SOURCE_USB) {
        return STATUS_NOT_ALLOWED;
    }
    if (request->len != 0) {
        return STATUS_BAD_LENGTH;
    }
    char ssid[WIFI_SSID_MAX + 1];
    wifi_ap_name(ssid);
    size_t ssid_len = strlen(ssid);
    uint8_t *out = reply->payload + 1;
    out[0] = (uint8_t)ssid_len;
    memcpy(out + 1, ssid, ssid_len);
    memcpy(out + 1 + ssid_len, access_password(), ACCESS_PASSWORD_LEN);
    reply->len = (uint8_t)(2 + ssid_len + ACCESS_PASSWORD_LEN);
    return STATUS_OK;
}

size_t commands_run(const proto_frame_t *request, source_t source, uint8_t *out) {
    proto_frame_t reply = {.cmd = request->cmd | CMD_REPLY, .seq = request->seq, .len = 1};
    hand_settings_t settings;
    bool changed = false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    bool admitted = admit(source);
    bool for_hand = request->cmd < CMD_SET_WIFI;
    if (admitted && for_hand) {
        changed = hand_handle(&s_hand, request, now_ms(), &reply);
        settings = s_hand.settings;
    } else if (admitted) {
        s_hand.last_frame_ms = now_ms();
    }
    xSemaphoreGive(s_lock);

    if (!admitted) {
        reply.payload[0] = STATUS_BUSY;
    } else if (for_hand) {
        // Outside the lock: writing the flash takes long, and the servos must keep moving.
        if (changed && storage_save(RECORD_HAND, &settings, sizeof(settings)) != ESP_OK) {
            reply.payload[0] = STATUS_STORAGE;
        }
    } else if (request->cmd == CMD_SET_WIFI) {
        reply.payload[0] = set_wifi(request, source);
        if (reply.payload[0] == STATUS_OK || reply.payload[0] == STATUS_STORAGE) {
            reply.len += wifi_status(reply.payload + 1);
        }
    } else if (request->cmd == CMD_GET_WIFI) {
        reply.payload[0] = request->len == 0 ? STATUS_OK : STATUS_BAD_LENGTH;
        if (reply.payload[0] == STATUS_OK) {
            reply.len += wifi_status(reply.payload + 1);
        }
    } else if (request->cmd == CMD_GET_ACCESS) {
        reply.payload[0] = get_access(request, source, &reply);
    } else {
        reply.payload[0] = STATUS_BAD_CMD;
    }
    return proto_encode(&reply, out);
}

void commands_step(uint32_t period_ms, uint16_t angle[HAND_SERVOS]) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
    hand_step(&s_hand, now_ms(), period_ms);
    memcpy(angle, s_hand.current, sizeof(s_hand.current));
    xSemaphoreGive(s_lock);
}
