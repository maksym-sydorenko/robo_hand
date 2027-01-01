// Authenticated datagrams for transports that others can reach (Wi-Fi). See PROTOCOL.md.
// The hand's side: one session at a time. No ESP-IDF dependencies; the caller serialises access.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "protocol.h"

#define SL_KEY_SIZE 16
#define SL_NONCE_SIZE 16
#define SL_TAG_SIZE 16
#define SL_DATA_HEADER 6                       // A3 | type | counter
#define SL_WELCOME_SIZE (2 + 2 * SL_NONCE_SIZE + SL_TAG_SIZE)
#define SL_MAX_DATAGRAM (SL_DATA_HEADER + PROTO_MAX_FRAME + SL_TAG_SIZE)

// A session that is in use is not replaced by another one until it is silent this long.
#define SL_TAKEOVER_MS 2000

typedef void (*sl_hmac_t)(const uint8_t *key, size_t key_len, const uint8_t *data, size_t len, uint8_t out[32]);
typedef void (*sl_random_t)(uint8_t *out, size_t len);

typedef struct {
    bool valid;
    uint8_t key[32];
    uint32_t rx;                               // last counter accepted
    uint32_t tx;                               // last counter sent
} sl_session_t;

typedef struct {
    sl_hmac_t hmac;
    sl_random_t random;
    uint8_t key[SL_KEY_SIZE];
    sl_session_t active;
    sl_session_t pending;                      // greeted, but has not proved to be live yet
    uint8_t client_nonce[SL_NONCE_SIZE];       // of the pending session
    uint8_t server_nonce[SL_NONCE_SIZE];
    uint32_t last_rx_ms;
} secure_link_t;

typedef enum {
    SL_IGNORE,                                 // not for us, damaged, forged or replayed
    SL_WELCOME,                                // send out[0..out_len) back
    SL_FRAME,                                  // out[0..out_len) is what the datagram carried
} sl_result_t;

void sl_init(secure_link_t *link, const uint8_t key[SL_KEY_SIZE], sl_hmac_t hmac, sl_random_t random);

// Handle a datagram; out must hold SL_MAX_DATAGRAM bytes.
sl_result_t sl_receive(secure_link_t *link, const uint8_t *data, size_t len, uint32_t now_ms,
                       uint8_t *out, size_t *out_len);

// Wrap a frame for the active session; out must hold SL_MAX_DATAGRAM bytes. Returns the size.
size_t sl_seal(secure_link_t *link, const uint8_t *frame, size_t len, uint8_t *out);
