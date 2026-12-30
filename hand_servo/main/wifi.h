// Wi-Fi station and the UDP transport.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "protocol.h"
#include "wifi_settings.h"

#define WIFI_UDP_PORT 4210

typedef enum {
    WIFI_STATE_OFF = 0,
    WIFI_STATE_CONNECTING = 1,
    WIFI_STATE_CONNECTED = 2,
} wifi_state_t;

// Runs a request that came over Wi-Fi. Returns the size of the reply in out
// (PROTO_MAX_FRAME bytes), 0 for no reply.
typedef size_t (*wifi_request_t)(const proto_frame_t *request, uint8_t *out);

// Call once, before the others.
esp_err_t wifi_init(wifi_request_t on_request);

// Join the network, or turn Wi-Fi off if the ssid is empty. Returns without waiting.
esp_err_t wifi_apply(const wifi_settings_t *settings);

// GET_WIFI data: state, reason of the last disconnection, IPv4 address (4), RSSI (signed), ssid.
// Returns the size.
uint8_t wifi_status(uint8_t *out);
