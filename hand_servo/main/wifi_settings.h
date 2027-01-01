// Wi-Fi settings and the decisions that follow from them. No ESP-IDF dependencies.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "secure_link.h"

#define WIFI_SSID_MAX 32
#define WIFI_PASSWORD_MIN 8
#define WIFI_PASSWORD_MAX 63

#define WIFI_MODE_OFF 0
#define WIFI_MODE_AP_ONLY 1                    // only the hand's own network
#define WIFI_MODE_STATION 2                    // join a network; the own one when that fails

// What is kept in flash.
typedef struct {
    uint8_t mode;
    bool has_key;                              // without a key there is no control over UDP
    char ssid[WIFI_SSID_MAX + 1];
    char password[WIFI_PASSWORD_MAX + 1];      // empty: open network
    uint8_t key[SL_KEY_SIZE];
} wifi_settings_t;

// SET_WIFI payload: mode; for a station also ssid length, ssid, password length, password;
// then, unless the mode is off, optionally the key.
bool wifi_settings_parse(const uint8_t *payload, uint8_t len, wifi_settings_t *out);

// Whether what was read from flash can be used.
bool wifi_settings_valid(const wifi_settings_t *settings);

// ---- When to try the network and when to open the own one ----

#define WIFI_AP_AFTER_MS 30000                 // without the network
#define WIFI_AP_CLOSE_MS 60000                 // with the network and nobody in the own one
#define WIFI_RETRY_MS 3000
#define WIFI_RETRY_AP_USED_MS 60000            // an attempt moves the own network to another channel
#define WIFI_ATTEMPT_MS 20000

typedef enum {
    WIFI_DO_NOTHING,
    WIFI_DO_CONNECT,
    WIFI_DO_ABORT,                             // the attempt takes too long
} wifi_action_t;

typedef struct {
    bool ap;                                   // the own network is wanted
    uint32_t lost_ms;                          // when the network was last there
    uint32_t used_ms;                          // when the own one was last needed
    uint32_t try_ms;                           // when the last attempt began or ended
} wifi_policy_t;

// New settings: try at once; the own network, if open, stays open for whoever set them.
void wifi_policy_start(wifi_policy_t *policy, uint8_t mode, uint32_t now_ms);

wifi_action_t wifi_policy_step(wifi_policy_t *policy, uint8_t mode, bool connected, bool connecting,
                               int ap_clients, uint32_t now_ms);
