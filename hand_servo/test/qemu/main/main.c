#include <stdio.h>
#include <string.h>

#include "esp_eth.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "access.h"
#include "commands.h"
#include "storage.h"
#include "web.h"
#include "wifi.h"

// ---- Instead of wifi.c ----

static wifi_settings_t s_wifi;

void wifi_apply(const wifi_settings_t *settings) {
    s_wifi = *settings;
    printf("wifi: mode %d, ssid \"%s\", password of %d, key %d\n", s_wifi.mode, s_wifi.ssid, (int)strlen(s_wifi.password), s_wifi.has_key);
}

uint8_t wifi_status(uint8_t *out) {
    static const uint8_t connected[] = {WIFI_STATE_CONNECTED, 0, 192, 168, 1, 57, (uint8_t)-58, 0};
    memcpy(out, connected, sizeof(connected));
    if (s_wifi.mode != WIFI_MODE_STATION) {
        memset(out + 1, 0, 6);
        out[0] = s_wifi.mode == WIFI_MODE_OFF ? WIFI_STATE_OFF : WIFI_STATE_AP_ONLY;
    }
    memcpy(out + 8, s_wifi.ssid, strlen(s_wifi.ssid));
    return 8 + strlen(s_wifi.ssid);
}

void wifi_ap_name(char *out) {
    strcpy(out, "RoboHand-QEMU");
}

// ---- Emulator ----

static void start_ethernet(void) {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_config_t netif_config = ESP_NETIF_DEFAULT_ETH();
    esp_netif_t *netif = esp_netif_new(&netif_config);
    eth_mac_config_t mac_config = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t phy_config = ETH_PHY_DEFAULT_CONFIG();
    phy_config.autonego_timeout_ms = 100;
    esp_eth_config_t config = ETH_DEFAULT_CONFIG(esp_eth_mac_new_openeth(&mac_config), esp_eth_phy_new_dp83848(&phy_config));
    esp_eth_handle_t eth;
    ESP_ERROR_CHECK(esp_eth_driver_install(&config, &eth));
    ESP_ERROR_CHECK(esp_netif_attach(netif, esp_eth_new_netif_glue(eth)));
    ESP_ERROR_CHECK(esp_eth_start(eth));
}

void app_main(void) {
    ESP_ERROR_CHECK(storage_init());
    access_init();
    commands_init();
    start_ethernet();
    ESP_ERROR_CHECK(web_start());
    printf("password: %s\n", access_password());

    uint16_t angle[HAND_SERVOS], shown[HAND_SERVOS] = {0};
    TickType_t wake = xTaskGetTickCount();
    for (int i = 0;; ++i) {
        commands_step(20, angle);
        if (i % 10 == 0 && memcmp(angle, shown, sizeof(angle)) != 0) {
            memcpy(shown, angle, sizeof(angle));
            printf("angles %u %u %u %u %u\n", angle[0], angle[1], angle[2], angle[3], angle[4]);
        }
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(20));
    }
}
