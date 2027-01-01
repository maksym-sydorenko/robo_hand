#include "web.h"

#include <string.h>
#include <unistd.h>

#include "esp_check.h"
#include "esp_http_server.h"
#include "esp_random.h"

#include "access.h"
#include "commands.h"

// The WebSocket carries protocol v2 frames, as the other transports do, once the page has
// proved that it knows the password: it sends one byte 00, gets a nonce, and sends 01 and
// the first 16 bytes of HMAC-SHA256(password, "web" + nonce). The answer is 01.
#define NONCE_SIZE 16
#define PROOF_SIZE 16
#define MAX_MESSAGE 512
#define MAX_CLIENTS 4

static const char *TAG = "web";

extern const uint8_t s_page_start[] asm("_binary_index_html_start");
extern const uint8_t s_page_end[] asm("_binary_index_html_end");

typedef enum {
    CLIENT_NEW,
    CLIENT_ASKED,                              // has its nonce
    CLIENT_ADMITTED,
} client_state_t;

// Used from the server's task only.
static struct {
    int fd;
    client_state_t state;
    uint8_t nonce[NONCE_SIZE];
} s_clients[MAX_CLIENTS];

static esp_err_t send_binary(httpd_req_t *req, uint8_t *data, size_t len) {
    httpd_ws_frame_t frame = {.final = true, .type = HTTPD_WS_TYPE_BINARY, .payload = data, .len = len};
    return httpd_ws_send_frame(req, &frame);
}

static bool proof_valid(const uint8_t *nonce, const uint8_t *proof) {
    uint8_t text[3 + NONCE_SIZE] = {'w', 'e', 'b'}, mac[32];
    memcpy(text + 3, nonce, NONCE_SIZE);
    access_hmac((const uint8_t *)access_password(), ACCESS_PASSWORD_LEN, text, sizeof(text), mac);
    uint8_t diff = 0;
    for (int i = 0; i < PROOF_SIZE; ++i) {
        diff |= mac[i] ^ proof[i];
    }
    return diff == 0;
}

static esp_err_t on_message(httpd_req_t *req) {
    int fd = httpd_req_to_sockfd(req), id = 0;
    if (req->method == HTTP_GET) {             // the handshake: a new client, maybe on an old fd
        while (id < MAX_CLIENTS && s_clients[id].fd != fd) {
            ++id;
        }
        for (int i = 0; id == MAX_CLIENTS && i < MAX_CLIENTS; ++i) {
            if (s_clients[i].fd < 0) {
                id = i;
            }
        }
        if (id == MAX_CLIENTS) {
            return ESP_FAIL;
        }
        s_clients[id].fd = fd;
        s_clients[id].state = CLIENT_NEW;
        return ESP_OK;
    }
    while (id < MAX_CLIENTS && s_clients[id].fd != fd) {
        ++id;
    }

    static uint8_t message[MAX_MESSAGE];
    httpd_ws_frame_t frame = {0};
    ESP_RETURN_ON_ERROR(httpd_ws_recv_frame(req, &frame, 0), TAG, "frame");
    if (id == MAX_CLIENTS || frame.len > sizeof(message)) {
        return ESP_FAIL;                       // closes the connection
    }
    if (frame.len > 0) {
        frame.payload = message;
        ESP_RETURN_ON_ERROR(httpd_ws_recv_frame(req, &frame, frame.len), TAG, "frame");
    }
    if (frame.type == HTTPD_WS_TYPE_PONG) {
        return ESP_OK;                         // some clients send it unasked, to keep the connection
    }
    if (frame.type == HTTPD_WS_TYPE_PING || frame.type == HTTPD_WS_TYPE_CLOSE) {
        frame.type = frame.type == HTTPD_WS_TYPE_PING ? HTTPD_WS_TYPE_PONG : HTTPD_WS_TYPE_CLOSE;
        frame.final = true;
        return httpd_ws_send_frame(req, &frame);
    }
    if (frame.type != HTTPD_WS_TYPE_BINARY) {
        return ESP_FAIL;
    }

    if (s_clients[id].state == CLIENT_NEW) {
        if (frame.len != 1 || message[0] != 0) {
            return ESP_FAIL;
        }
        esp_fill_random(s_clients[id].nonce, NONCE_SIZE);
        s_clients[id].state = CLIENT_ASKED;
        return send_binary(req, s_clients[id].nonce, NONCE_SIZE);
    }
    if (s_clients[id].state == CLIENT_ASKED) {
        s_clients[id].state = CLIENT_NEW;      // a nonce serves once
        uint8_t ok = frame.len == 1 + PROOF_SIZE && message[0] == 1 && proof_valid(s_clients[id].nonce, message + 1);
        if (ok) {
            s_clients[id].state = CLIENT_ADMITTED;
        }
        return send_binary(req, &ok, 1);
    }

    proto_parser_t parser = {0};
    proto_frame_t request;
    uint8_t reply[PROTO_MAX_FRAME];
    for (size_t i = 0; i < frame.len; ++i) {
        proto_push(&parser, message[i]);
        while (proto_next(&parser, &request)) {
            size_t size = commands_run(&request, SOURCE_WEB, reply);
            ESP_RETURN_ON_ERROR(send_binary(req, reply, size), TAG, "reply");
        }
    }
    return ESP_OK;
}

static esp_err_t on_page(httpd_req_t *req) {
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    httpd_resp_set_hdr(req, "X-Frame-Options", "DENY");
    return httpd_resp_send(req, (const char *)s_page_start, s_page_end - s_page_start);
}

static void on_close(httpd_handle_t server, int fd) {
    for (int i = 0; i < MAX_CLIENTS; ++i) {
        if (s_clients[i].fd == fd) {
            s_clients[i].fd = -1;
        }
    }
    close(fd);
}

esp_err_t web_start(void) {
    for (int i = 0; i < MAX_CLIENTS; ++i) {
        s_clients[i].fd = -1;
    }
    httpd_handle_t server;
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.stack_size = 6144;
    config.max_open_sockets = MAX_CLIENTS;
    config.lru_purge_enable = true;            // a phone that went away must not hold its place
    config.recv_wait_timeout = 2;
    config.send_wait_timeout = 2;
    config.close_fn = on_close;
    ESP_RETURN_ON_ERROR(httpd_start(&server, &config), TAG, "start");
    const httpd_uri_t page = {.uri = "/", .method = HTTP_GET, .handler = on_page};
    // Control frames too: the server leaves most of a PONG unread and then loses the framing.
    const httpd_uri_t socket = {.uri = "/ws", .method = HTTP_GET, .handler = on_message, .is_websocket = true,
                                .handle_ws_control_frames = true};
    ESP_RETURN_ON_ERROR(httpd_register_uri_handler(server, &page), TAG, "page");
    return httpd_register_uri_handler(server, &socket);
}
