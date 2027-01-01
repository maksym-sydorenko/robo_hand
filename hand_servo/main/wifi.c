#include "wifi.h"

#include <stdio.h>
#include <string.h>

#include "esp_check.h"
#include "esp_event.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/sockets.h"

#include "access.h"
#include "commands.h"
#include "web.h"

#define APPLY_DELAY_MS 500
#define STEP_MS 250
#define AP_CHANNEL 1
#define AP_CLIENTS 3

static const char *TAG = "wifi";

static SemaphoreHandle_t s_lock;              // guards the variables below
static secure_link_t s_link;
static bool s_link_open;
static wifi_settings_t s_settings;
static bool s_settings_new;
static uint32_t s_settings_ms;
static bool s_connected, s_connecting, s_ap_open, s_error;
static uint8_t s_reason;
static uint32_t s_ip;                         // network byte order

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

static void lock(void) {
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

static void unlock(void) {
    xSemaphoreGive(s_lock);
}

// ---- UDP ----

static void random_bytes(uint8_t *out, size_t len) {
    esp_fill_random(out, len);
}

static void handle_datagram(int sock, const uint8_t *data, size_t len, const struct sockaddr_in *from) {
    static uint8_t payload[SL_MAX_DATAGRAM], out[SL_MAX_DATAGRAM];
    size_t payload_len = 0;

    lock();
    sl_result_t result = s_link_open ? sl_receive(&s_link, data, len, now_ms(), payload, &payload_len) : SL_IGNORE;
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
            size_t size = commands_run(&request, SOURCE_UDP, reply);
            lock();
            size = sl_seal(&s_link, reply, size, out);
            unlock();
            sendto(sock, out, size, 0, (const struct sockaddr *)from, sizeof(*from));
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

// ---- Driver: used by wifi_task only ----

static bool s_started;

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data) {
    lock();
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *event = data;
        s_connected = s_connecting = false;
        s_ip = 0;
        if (event->reason != WIFI_REASON_ASSOC_LEAVE) { // that one is our own doing
            s_reason = event->reason;
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *event = data;
        s_connected = true;
        s_connecting = false;
        s_reason = 0;
        s_ip = event->ip_info.ip.addr;
    } else if (base == IP_EVENT && id == IP_EVENT_STA_LOST_IP) {
        s_connected = false;
        s_ip = 0;
    }
    unlock();
}

// The radio and its memory are only taken once Wi-Fi is wanted.
static esp_err_t init_driver(void) {
    static bool done;
    if (done) {
        return ESP_OK;
    }
    ESP_RETURN_ON_ERROR(esp_netif_init(), TAG, "netif");
    ESP_RETURN_ON_ERROR(esp_event_loop_create_default(), TAG, "event loop");
    esp_netif_t *station = esp_netif_create_default_wifi_sta();
    ESP_RETURN_ON_FALSE(station && esp_netif_create_default_wifi_ap(), ESP_FAIL, TAG, "interfaces");
    esp_netif_set_hostname(station, "robohand"); // many routers then resolve http://robohand
    wifi_init_config_t config = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&config), TAG, "init");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL), TAG, "events");
    ESP_RETURN_ON_ERROR(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_event, NULL), TAG, "events");
    // The settings are kept in our own record.
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "storage");
    ESP_RETURN_ON_FALSE(xTaskCreate(udp_task, "udp", 5120, NULL, 10, NULL) == pdPASS, ESP_ERR_NO_MEM, TAG, "udp");
    ESP_RETURN_ON_ERROR(web_start(), TAG, "web");
    done = true;
    return ESP_OK;
}

static esp_err_t set_mode(bool station, bool ap) {
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(station && ap ? WIFI_MODE_APSTA : ap ? WIFI_MODE_AP : WIFI_MODE_STA), TAG, "mode");
    if (ap) {
        wifi_config_t config = {.ap = {
            .channel = AP_CHANNEL,
            .max_connection = AP_CLIENTS,
            .authmode = WIFI_AUTH_WPA2_PSK,
        }};
        char name[WIFI_SSID_MAX + 1];
        wifi_ap_name(name);
        config.ap.ssid_len = strlen(name);
        memcpy(config.ap.ssid, name, config.ap.ssid_len);
        strlcpy((char *)config.ap.password, access_password(), sizeof(config.ap.password));
        ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_AP, &config), TAG, "access point");
    }
    lock();
    s_ap_open = ap;
    unlock();
    return ESP_OK;
}

static esp_err_t apply(const wifi_settings_t *settings, bool ap) {
    bool station = settings->mode == WIFI_MODE_STATION;
    lock();
    s_connected = s_connecting = s_error = false;
    s_reason = 0;
    s_ip = 0;
    s_link_open = settings->has_key;
    sl_init(&s_link, settings->key, access_hmac, random_bytes);
    unlock();

    if (settings->mode == WIFI_MODE_OFF) {
        lock();
        s_ap_open = false;
        unlock();
        if (s_started) {
            s_started = false;
            return esp_wifi_stop();
        }
        return ESP_OK;
    }

    ESP_RETURN_ON_ERROR(init_driver(), TAG, "driver");
    if (s_started) {
        esp_wifi_disconnect();                // fails if there is nothing to leave
    }
    ESP_RETURN_ON_ERROR(set_mode(station, ap), TAG, "mode");
    if (station) {
        wifi_config_t config = {0};
        // Both fields may be filled to the end, without a terminating zero.
        memcpy(config.sta.ssid, settings->ssid, strlen(settings->ssid));
        memcpy(config.sta.password, settings->password, strlen(settings->password));
        config.sta.threshold.authmode = settings->password[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
        config.sta.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
        ESP_RETURN_ON_ERROR(esp_wifi_set_config(WIFI_IF_STA, &config), TAG, "station");
    }
    if (!s_started) {
        ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start");
        s_started = true;
    }
    // Power saving holds incoming packets back for 100 ms and more.
    return esp_wifi_set_ps(WIFI_PS_NONE);
}

static void wifi_task(void *arg) {
    static wifi_settings_t settings;          // in force
    wifi_policy_t policy = {0};
    bool ap = false;
    while (true) {
        vTaskDelay(pdMS_TO_TICKS(STEP_MS));

        lock();
        bool take = s_settings_new && now_ms() - s_settings_ms >= APPLY_DELAY_MS;
        if (take) {
            settings = s_settings;
            s_settings_new = false;
        }
        unlock();
        if (take) {
            wifi_policy_start(&policy, settings.mode, now_ms());
            ap = policy.ap;
            if (apply(&settings, ap) != ESP_OK) {
                lock();
                s_error = true;
                unlock();
            }
        }

        lock();
        bool connected = s_connected, connecting = s_connecting, error = s_error;
        unlock();
        if (error || !s_started) {
            continue;
        }
        wifi_sta_list_t clients = {0};
        if (ap) {
            esp_wifi_ap_get_sta_list(&clients);
        }
        wifi_action_t action = wifi_policy_step(&policy, settings.mode, connected, connecting, clients.num, now_ms());
        if (policy.ap != ap && set_mode(true, policy.ap) == ESP_OK) {
            ap = policy.ap;
        }
        if (action == WIFI_DO_CONNECT) {
            lock();
            s_connecting = true;              // before the call: its events may come at once
            unlock();
            if (esp_wifi_connect() != ESP_OK) {
                lock();
                s_connecting = false;
                unlock();
            }
        } else if (action == WIFI_DO_ABORT) {
            esp_wifi_disconnect();
            lock();
            s_connecting = false;
            unlock();
        }
    }
}

void wifi_apply(const wifi_settings_t *settings) {
    static bool running;
    if (!running) {
        s_lock = xSemaphoreCreateMutex();
        ESP_ERROR_CHECK(s_lock ? ESP_OK : ESP_ERR_NO_MEM);
    }
    lock();
    s_settings = *settings;
    s_settings_new = true;
    s_settings_ms = now_ms();
    unlock();
    if (!running) {
        ESP_ERROR_CHECK(xTaskCreate(wifi_task, "wifi_ctl", 4096, NULL, 5, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
        running = true;
    }
}

uint8_t wifi_status(uint8_t *out) {
    lock();
    bool connected = s_connected && !s_settings_new;
    out[0] = s_settings.mode == WIFI_MODE_OFF ? WIFI_STATE_OFF
        : s_error && !s_settings_new ? WIFI_STATE_ERROR
        : s_settings.mode == WIFI_MODE_AP_ONLY ? WIFI_STATE_AP_ONLY
        : connected ? WIFI_STATE_CONNECTED : WIFI_STATE_CONNECTING;
    out[1] = s_settings_new ? 0 : s_reason;
    memcpy(out + 2, &s_ip, 4);
    out[7] = s_ap_open;
    size_t ssid_len = strlen(s_settings.ssid);
    memcpy(out + 8, s_settings.ssid, ssid_len);
    unlock();

    wifi_ap_record_t ap;
    out[6] = (connected && esp_wifi_sta_get_ap_info(&ap) == ESP_OK) ? (uint8_t)ap.rssi : 0;
    return (uint8_t)(8 + ssid_len);
}

void wifi_ap_name(char *out) {
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    snprintf(out, WIFI_SSID_MAX + 1, "RoboHand-%02X%02X", mac[4], mac[5]);
}
