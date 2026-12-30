#include <string.h>

#include "driver/gpio.h"
#include "driver/mcpwm_prelude.h"
#include "driver/uart.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "nvs_flash.h"

#include "hand.h"
#include "protocol.h"
#include "wifi.h"

#define UART_NUM UART_NUM_0
#define TXD_PIN GPIO_NUM_1
#define RXD_PIN GPIO_NUM_3
#define UART_BAUD 115200
#define UART_RX_BUF_SIZE 2048
#define UART_TX_BUF_SIZE 1024
#define USB_PRIORITY_MS 1000      // Wi-Fi is ignored for this long after a request over USB
#define UART_IDLE_MS 100          // silence after which an unfinished frame is dropped

#define SERVO_MIN_PULSEWIDTH_US 500
#define SERVO_MAX_PULSEWIDTH_US 2500
#define SERVO_TIMEBASE_RESOLUTION_HZ 1000000
#define SERVO_PERIOD_MS 20

static const char *TAG = "hand";
static const int SERVO_GPIO[HAND_SERVOS] = {15, 2, 0, 4, 16};

static mcpwm_cmpr_handle_t s_comparator[HAND_SERVOS];
static hand_t s_hand;
static SemaphoreHandle_t s_hand_lock;
static volatile uint32_t s_usb_request_ms;
static volatile bool s_usb_used;

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

// ---- Settings in flash ----

#define NVS_NAMESPACE "hand"
#define NVS_KEY_HAND "settings"
#define NVS_KEY_WIFI "wifi"

static esp_err_t settings_init(void) {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_RETURN_ON_ERROR(nvs_flash_erase(), TAG, "nvs erase");
        err = nvs_flash_init();
    }
    return err;
}

static esp_err_t settings_load(const char *key, void *settings, size_t expected) {
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs);
    if (err != ESP_OK) {
        return err;               // ESP_ERR_NVS_NOT_FOUND on the first boot
    }
    size_t size = expected;
    err = nvs_get_blob(nvs, key, settings, &size);
    nvs_close(nvs);
    if (err == ESP_OK && size != expected) {
        err = ESP_ERR_INVALID_SIZE;
    }
    return err;
}

static esp_err_t settings_save(const char *key, const void *settings, size_t size) {
    nvs_handle_t nvs;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_blob(nvs, key, settings, size);
    if (err == ESP_OK) {
        err = nvs_commit(nvs);
    }
    nvs_close(nvs);
    return err;
}

// ---- Servos ----

static uint32_t angle_to_us(uint16_t angle) {
    return SERVO_MIN_PULSEWIDTH_US +
           (uint32_t)angle * (SERVO_MAX_PULSEWIDTH_US - SERVO_MIN_PULSEWIDTH_US) / HAND_ANGLE_MAX;
}

static void servo_init(int id, uint16_t angle) {
    // An MCPWM group has three timers and operators, so five servos need both groups.
    int group = id / 3;

    mcpwm_timer_handle_t timer;
    mcpwm_timer_config_t timer_cfg = {
        .group_id = group,
        .clk_src = MCPWM_TIMER_CLK_SRC_DEFAULT,
        .resolution_hz = SERVO_TIMEBASE_RESOLUTION_HZ,
        .period_ticks = SERVO_PERIOD_MS * 1000,
        .count_mode = MCPWM_TIMER_COUNT_MODE_UP,
    };
    ESP_ERROR_CHECK(mcpwm_new_timer(&timer_cfg, &timer));

    mcpwm_oper_handle_t oper;
    mcpwm_operator_config_t oper_cfg = {.group_id = group};
    ESP_ERROR_CHECK(mcpwm_new_operator(&oper_cfg, &oper));
    ESP_ERROR_CHECK(mcpwm_operator_connect_timer(oper, timer));

    mcpwm_comparator_config_t cmp_cfg = {.flags.update_cmp_on_tez = true};
    ESP_ERROR_CHECK(mcpwm_new_comparator(oper, &cmp_cfg, &s_comparator[id]));
    ESP_ERROR_CHECK(mcpwm_comparator_set_compare_value(s_comparator[id], angle_to_us(angle)));

    mcpwm_gen_handle_t generator;
    mcpwm_generator_config_t gen_cfg = {.gen_gpio_num = SERVO_GPIO[id]};
    ESP_ERROR_CHECK(mcpwm_new_generator(oper, &gen_cfg, &generator));
    ESP_ERROR_CHECK(mcpwm_generator_set_action_on_timer_event(generator,
        MCPWM_GEN_TIMER_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, MCPWM_TIMER_EVENT_EMPTY, MCPWM_GEN_ACTION_HIGH)));
    ESP_ERROR_CHECK(mcpwm_generator_set_action_on_compare_event(generator,
        MCPWM_GEN_COMPARE_EVENT_ACTION(MCPWM_TIMER_DIRECTION_UP, s_comparator[id], MCPWM_GEN_ACTION_LOW)));

    ESP_ERROR_CHECK(mcpwm_timer_enable(timer));
    ESP_ERROR_CHECK(mcpwm_timer_start_stop(timer, MCPWM_TIMER_START_NO_STOP));
}

static void servo_task(void *arg) {
    TickType_t wake = xTaskGetTickCount();
    while (true) {
        uint16_t angle[HAND_SERVOS];
        xSemaphoreTake(s_hand_lock, portMAX_DELAY);
        hand_step(&s_hand, now_ms(), SERVO_PERIOD_MS);
        memcpy(angle, s_hand.current, sizeof(angle));
        xSemaphoreGive(s_hand_lock);

        for (int id = 0; id < HAND_SERVOS; ++id) {
            mcpwm_comparator_set_compare_value(s_comparator[id], angle_to_us(angle[id]));
        }
        vTaskDelayUntil(&wake, pdMS_TO_TICKS(SERVO_PERIOD_MS));
    }
}

// ---- Commands ----

static hand_status_t set_wifi(const proto_frame_t *request) {
    wifi_settings_t settings;
    if (!wifi_settings_parse(request->payload, request->len, &settings)) {
        return STATUS_BAD_VALUE;
    }
    esp_err_t saved = settings_save(NVS_KEY_WIFI, &settings, sizeof(settings));
    if (wifi_apply(&settings) != ESP_OK) {
        return STATUS_FAILED;
    }
    return saved == ESP_OK ? STATUS_OK : STATUS_STORAGE;
}

static size_t process_wifi_request(const proto_frame_t *request, bool usb, uint8_t *out) {
    proto_frame_t reply = {.cmd = request->cmd | CMD_REPLY, .seq = request->seq, .len = 1};
    if (request->cmd == CMD_SET_WIFI) {
        // Whoever sets the key owns the hand: that takes the cable.
        reply.payload[0] = usb ? set_wifi(request) : STATUS_NOT_ALLOWED;
    } else {
        reply.payload[0] = request->len == 0 ? STATUS_OK : STATUS_BAD_LENGTH;
    }
    if (reply.payload[0] == STATUS_OK || reply.payload[0] == STATUS_STORAGE) {
        reply.len += wifi_status(reply.payload + 1);
    }

    xSemaphoreTake(s_hand_lock, portMAX_DELAY);
    s_hand.last_frame_ms = now_ms();
    xSemaphoreGive(s_hand_lock);
    return proto_encode(&reply, out);
}

// Common to all transports: run the request, save the settings if they changed,
// and serialise the reply into out (PROTO_MAX_FRAME bytes).
static size_t process_request(const proto_frame_t *request, bool usb, uint8_t *out) {
    if (request->cmd == CMD_SET_WIFI || request->cmd == CMD_GET_WIFI) {
        return process_wifi_request(request, usb, out);
    }

    proto_frame_t reply;
    hand_settings_t settings;

    xSemaphoreTake(s_hand_lock, portMAX_DELAY);
    bool changed = hand_handle(&s_hand, request, now_ms(), &reply);
    settings = s_hand.settings;
    xSemaphoreGive(s_hand_lock);

    if (changed && settings_save(NVS_KEY_HAND, &settings, sizeof(settings)) != ESP_OK) {
        reply.payload[0] = STATUS_STORAGE;
    }
    return proto_encode(&reply, out);
}

// Two controllers at once would pull the fingers to and fro: the cable wins.
static size_t on_wifi_request(const proto_frame_t *request, uint8_t *out) {
    if (s_usb_used && now_ms() - s_usb_request_ms < USB_PRIORITY_MS) {
        return 0;
    }
    return process_request(request, false, out);
}

static void uart_init(void) {
    const uart_config_t uart_config = {
        .baud_rate = UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM, UART_RX_BUF_SIZE, UART_TX_BUF_SIZE, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(UART_NUM, &uart_config));
    ESP_ERROR_CHECK(uart_set_pin(UART_NUM, TXD_PIN, RXD_PIN, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
}

static void uart_handle_frames(proto_parser_t *parser) {
    proto_frame_t request;
    uint8_t out[PROTO_MAX_FRAME];
    while (proto_next(parser, &request)) {
        s_usb_request_ms = now_ms();
        s_usb_used = true;
        size_t size = process_request(&request, true, out);
        uart_write_bytes(UART_NUM, out, size);
    }
}

static void uart_task(void *arg) {
    static proto_parser_t parser;
    uint8_t rx[64];
    while (true) {
        // Wait for one byte, then take whatever else has arrived.
        int len = uart_read_bytes(UART_NUM, rx, 1, pdMS_TO_TICKS(UART_IDLE_MS));
        if (len <= 0) {
            while (proto_drop_partial(&parser)) {
                uart_handle_frames(&parser);
            }
            continue;
        }
        int more = uart_read_bytes(UART_NUM, rx + 1, sizeof(rx) - 1, 0);
        if (more > 0) {
            len += more;
        }
        for (int i = 0; i < len; ++i) {
            proto_push(&parser, rx[i]);
            uart_handle_frames(&parser);
        }
    }
}

void app_main(void) {
    hand_settings_t settings;
    esp_err_t err = settings_init();
    if (err == ESP_OK) {
        err = settings_load(NVS_KEY_HAND, &settings, sizeof(settings));
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "default settings: %s", esp_err_to_name(err));
        hand_default_settings(&settings);
    }
    hand_init(&s_hand, &settings);

    s_hand_lock = xSemaphoreCreateMutex();
    ESP_ERROR_CHECK(s_hand_lock ? ESP_OK : ESP_ERR_NO_MEM);

    for (int id = 0; id < HAND_SERVOS; ++id) {
        servo_init(id, s_hand.current[id]);
    }
    uart_init();

    // The hand must work over USB even if Wi-Fi does not.
    ESP_ERROR_CHECK(wifi_init(on_wifi_request));
    wifi_settings_t wifi;
    if (settings_load(NVS_KEY_WIFI, &wifi, sizeof(wifi)) == ESP_OK) {
        wifi.ssid[WIFI_SSID_MAX] = 0;
        wifi.password[WIFI_PASSWORD_MAX] = 0;
        err = wifi_apply(&wifi);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Wi-Fi: %s", esp_err_to_name(err));
        }
    }

    // UART0 is also the console: from here on it carries the protocol only.
    ESP_LOGI(TAG, "ready, firmware %s", HAND_FW_VERSION);
    esp_log_level_set("*", ESP_LOG_NONE);

    // The servo task has the higher priority, so traffic cannot delay the movement.
    BaseType_t ok = xTaskCreate(servo_task, "servo", 3072, NULL, 11, NULL);
    ESP_ERROR_CHECK(ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
    ok = xTaskCreate(uart_task, "uart_rx", 6144, NULL, 10, NULL);
    ESP_ERROR_CHECK(ok == pdPASS ? ESP_OK : ESP_ERR_NO_MEM);
}
