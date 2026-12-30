#include "wifi.h"

#include <string.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"
#include "mbedtls/md.h"

#define RECONNECT_US (2 * 1000 * 1000)

static const char *TAG = "wifi";

static wifi_request_t s_on_request;
static SemaphoreHandle_t s_lock;              // guards the variables below
static secure_link_t s_link;
static char s_ssid[WIFI_SSID_MAX + 1];
static wifi_state_t s_state;
static uint8_t s_reason;
static uint32_t s_ip;                         // network byte order

static bool s_started;                        // used by wifi_apply() only
static esp_timer_handle_t s_reconnect;

static void hmac_sha256(const uint8_t *key, size_t key_len, const uint8_t *data, size_t len, uint8_t out[32]) {
    // Fails only on bad arguments; then the tag must not be predictable.
    if (mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, key_len, data, len, out) != 0) {
        esp_fill_random(out, 32);
    }
}

static void random_bytes(uint8_t *out, size_t len) {
    esp_fill_random(out, len);
}

static void lock(void) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock(void) {
    xSemaphoreGive(s_lock);
}

static void reconnect(void *arg) {
    lock();
    bool wanted = s_state == WIFI_STATE_CONNECTING;
    unlock();
    if (wanted) {
        esp_wifi_connect();
    }
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *event = data;
        lock();
        bool wanted = s_state != WIFI_STATE_OFF;
        if (wanted) {
            s_state = WIFI_STATE_CONNECTING;
        }
        s_reason = event->reason;
        s_ip = 0;
        unlock();
        if (wanted) {
            // Keep trying for ever, but not in a tight loop.
            esp_timer_stop(s_reconnect);
            esp_timer_start_once(s_reconnect, RECONNECT_US);
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = data;
        lock();
        if (s_state != WIFI_STATE_OFF) {
            s_state = WIFI_STATE_CONNECTED;
            s_ip = event->ip_info.ip.addr;
        }
        unlock();
    }
}

static void handle_datagram(int sock, const uint8_t *data, size_t len, const struct sockaddr_in *from) {
    static uint8_t payload[SL_MAX_DATAGRAM], out[SL_MAX_DATAGRAM];
    size_t payload_len = 0;

    lock();
    // The key is all zeros until one is set: such a link must accept nothing.
    sl_result_t result = s_state == WIFI_STATE_OFF ? SL_IGNORE
        : sl_receive(&s_link, data, len, (uint32_t)(esp_timer_get_time() / 1000), payload, &payload_len);
    unlock();

    if (result == SL_WELCOME) {
        sendto(sock, payload, payload_len, 0, (const struct sockaddr *)from, sizeof(*from));
    }
    if (result != SL_FRAME) {
        return;
    }

    proto_parser_t parser = {0};
    proto_frame_t request;
    uint8_t reply[PROTO_MAX_FRAME];
    for (size_t i = 0; i < payload_len; ++i) {
        proto_push(&parser, payload[i]);
        while (proto_next(&parser, &request)) {
            size_t size = s_on_request(&request, reply);
            if (size > 0) {
                lock();
                size = sl_seal(&s_link, reply, size, out);
                unlock();
                sendto(sock, out, size, 0, (const struct sockaddr *)from, sizeof(*from));
            }
        }
    }
}

static void udp_task(void *arg) {
    static uint8_t rx[SL_MAX_DATAGRAM + 1];   // one more, to tell oversized datagrams
    while (true) {
        int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
        struct sockaddr_in addr = {
            .sin_family = AF_INET,
            .sin_port = htons(WIFI_UDP_PORT),
            .sin_addr.s_addr = htonl(INADDR_ANY),
        };
        if (sock >= 0 && bind(sock, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
            while (true) {
                struct sockaddr_in from;
                socklen_t from_len = sizeof(from);
                int len = recvfrom(sock, rx, sizeof(rx), 0, (struct sockaddr *)&from, &from_len);
                if (len < 0) {
                    break;
                }
                handle_datagram(sock, rx, len, &from);
            }
        }
        if (sock >= 0) {
            close(sock);
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

esp_err_t wifi_init(wifi_request_t on_request) {
    s_on_request = on_request;
    s_lock = xSemaphoreCreateMutex();
    ESP_RETURN_ON_FALSE(s_lock, ESP_ERR_NO_MEM, TAG, "mutex");
    const esp_timer_create_args_t timer = {.callback = reconnect, .name = "wifi_reconnect"};
    return esp_timer_create(&timer, &s_reconnect);
}

// The radio and its memory are only taken once Wi-Fi is wanted.
static esp_err_t start_driver(void) {
    static bool initialised;
    if (!initialised) {
        ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif");
        ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "event loop");
        ESP_RETURN_ON_FALSE(esp_netif_create_default_wifi_sta(), ESP_FAIL, TAG, "sta");
        wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
        ESP_RETURN_ON_ERROR(esp_wifi_init(&config), TAG, "init");
        ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, NULL), TAG, "events");
        ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_wifi_event, NULL), TAG, "events");
        // The settings are kept in our own record.
        ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "storage");
        ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "mode");
        ESP_RETURN_ON_FALSE(xTaskCreate(udp_task, "udp", 5120, NULL, 10, NULL) == pdPASS, ESP_ERR_NO_MEM, TAG, "task");
        initialised = true;
    }
    return ESP_OK;
}

esp_err_t wifi_apply(const wifi_settings_t *settings) {
    bool on = settings->ssid[0] != 0;

    // Off first: the events of leaving the old network must not start a reconnection.
    lock();
    s_state = WIFI_STATE_OFF;
    s_reason = 0;
    s_ip = 0;
    unlock();
    esp_timer_stop(s_reconnect);
    if (s_started) {
        ESP_RETURN_ON_ERROR(esp_wifi_stop(), TAG, "stop");
        s_started = false;
    }

    lock();
    sl_init(&s_link, settings->key, hmac_sha256, random_bytes);
    strlcpy(s_ssid, settings->ssid, sizeof(s_ssid));
    unlock();
    if (!on) {
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(start_driver(), TAG, "driver");
    wifi_config_t config = {0};
    // Both fields may be filled to the end, without a terminating zero.
    memcpy(config.sta.ssid, settings->ssid, strlen(settings->ssid));
    memcpy(config.sta.password, settings->password, strlen(settings->password));
    config.sta.threshold.authmode = settings->password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
    ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &config), TAG, "config");

    lock();
    s_state = WIFI_STATE_CONNECTING;
    unlock();
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start");
    s_started = true;
    // Power saving holds incoming packets back for 100 ms and more.
    return esp_wifi_set_ps(WIFI_PS_NONE);
}

uint8_t wifi_status(uint8_t *out) {
    lock();
    bool connected = s_state == WIFI_STATE_CONNECTED;
    out[0] = s_state;
    out[1] = s_reason;
    memcpy(out + 2, &s_ip, 4);
    size_t ssid_len = strlen(s_ssid);
    memcpy(out + 7, s_ssid, ssid_len);
    unlock();

    wifi_ap_record_t ap;
    out[6] = (connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) ? (uint8_t)ap.rssi : 0;
    return (uint8_t)(7 + ssid_len);
}
