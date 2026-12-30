// The web page and its WebSocket.
#pragma once

#include "esp_err.h"

// Needs esp_netif and the default event loop. Serves every interface, whenever it comes up.
esp_err_t web_start(void);
