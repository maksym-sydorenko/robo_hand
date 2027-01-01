// Wi-Fi: a station, the hand's own access point, and the UDP transport.
#pragma once

#include <stdint.h>

#include "wifi_settings.h"

#define WIFI_UDP_PORT 4210

typedef enum {
    WIFI_STATE_OFF = 0,
    WIFI_STATE_CONNECTING = 1,
    WIFI_STATE_CONNECTED = 2,
    WIFI_STATE_AP_ONLY = 3,
    WIFI_STATE_ERROR = 4,                      // the driver did not start
} wifi_state_t;

// Take new settings, on the first call too. Returns at once; they come into force half a
// second later, so that the reply can still leave over the present network.
void wifi_apply(const wifi_settings_t *settings);

// GET_WIFI data: state, reason of the last failure, IPv4 address in the network (4), RSSI
// (signed), whether the own network is open, ssid. Returns the size.
uint8_t wifi_status(uint8_t *out);

// Name of the hand's own network; out must hold WIFI_SSID_MAX + 1 bytes.
void wifi_ap_name(char *out);
