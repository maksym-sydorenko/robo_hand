#include "secure_link.h"

#include <string.h>

#define MAGIC 0xA3
#define TYPE_HELLO 0x01                        // client nonce, tag
#define TYPE_WELCOME 0x02                      // client nonce, server nonce, tag
#define TYPE_TO_HAND 0x03                      // counter, frame, tag
#define TYPE_FROM_HAND 0x04                    // the same; another type, so it cannot be reflected

static uint32_t get_u32(const uint8_t *p) {
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void put_u32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

static void put_tag(const secure_link_t *link, const uint8_t *key, size_t key_len, uint8_t *data, size_t len) {
    uint8_t mac[32];
    link->hmac(key, key_len, data, len, mac);
    memcpy(data + len, mac, SL_TAG_SIZE);
}

// The tag is the last SL_TAG_SIZE bytes; len includes it.
static bool tag_valid(const secure_link_t *link, const uint8_t *key, size_t key_len, const uint8_t *data, size_t len) {
    uint8_t mac[32];
    size_t body = len - SL_TAG_SIZE;
    link->hmac(key, key_len, data, body, mac);
    uint8_t diff = 0;                          // constant time: must not tell where it differs
    for (int i = 0; i < SL_TAG_SIZE; ++i) {
        diff |= mac[i] ^ data[body + i];
    }
    return diff == 0;
}

void sl_init(secure_link_t *link, const uint8_t key[SL_KEY_SIZE], sl_hmac_t hmac, sl_random_t random) {
    memset(link, 0, sizeof(*link));
    memcpy(link->key, key, SL_KEY_SIZE);
    link->hmac = hmac;
    link->random = random;
}

static sl_result_t receive_hello(secure_link_t *link, const uint8_t *data, size_t len, uint8_t *out, size_t *out_len) {
    if (len != 2 + SL_NONCE_SIZE + SL_TAG_SIZE || !tag_valid(link, link->key, SL_KEY_SIZE, data, len)) {
        return SL_IGNORE;
    }
    const uint8_t *nonce = data + 2;
    // One greeting may arrive several times (it is broadcast on every network): same answer.
    if (!link->pending.valid || memcmp(link->client_nonce, nonce, SL_NONCE_SIZE) != 0) {
        static const char label[] = {'s', 'e', 's', 's', 'i', 'o', 'n'};
        uint8_t seed[sizeof(label) + 2 * SL_NONCE_SIZE];
        memcpy(link->client_nonce, nonce, SL_NONCE_SIZE);
        link->random(link->server_nonce, SL_NONCE_SIZE);
        memcpy(seed, label, sizeof(label));
        memcpy(seed + sizeof(label), link->client_nonce, SL_NONCE_SIZE);
        memcpy(seed + sizeof(label) + SL_NONCE_SIZE, link->server_nonce, SL_NONCE_SIZE);
        link->hmac(link->key, SL_KEY_SIZE, seed, sizeof(seed), link->pending.key);
        link->pending.rx = 0;
        link->pending.tx = 0;
        link->pending.valid = true;
    }
    out[0] = MAGIC;
    out[1] = TYPE_WELCOME;
    memcpy(out + 2, link->client_nonce, SL_NONCE_SIZE);
    memcpy(out + 2 + SL_NONCE_SIZE, link->server_nonce, SL_NONCE_SIZE);
    put_tag(link, link->key, SL_KEY_SIZE, out, SL_WELCOME_SIZE - SL_TAG_SIZE);
    *out_len = SL_WELCOME_SIZE;
    return SL_WELCOME;
}

static sl_result_t receive_data(secure_link_t *link, const uint8_t *data, size_t len, uint32_t now_ms,
                                uint8_t *out, size_t *out_len) {
    if (len <= SL_DATA_HEADER + SL_TAG_SIZE || len > SL_MAX_DATAGRAM) {
        return SL_IGNORE;
    }
    if (!link->active.valid || !tag_valid(link, link->active.key, sizeof(link->active.key), data, len)) {
        // A replayed greeting gets this far at most: without the key there is no data to follow.
        if (!link->pending.valid || !tag_valid(link, link->pending.key, sizeof(link->pending.key), data, len) ||
            (link->active.valid && now_ms - link->last_rx_ms <= SL_TAKEOVER_MS)) {
            return SL_IGNORE;
        }
        link->active = link->pending;
        link->pending.valid = false;
    }
    // Replayed, or overtaken by a newer one: an old angle is worse than none.
    uint32_t counter = get_u32(data + 2);
    if (counter <= link->active.rx) {
        return SL_IGNORE;
    }
    link->active.rx = counter;
    link->last_rx_ms = now_ms;
    *out_len = len - SL_DATA_HEADER - SL_TAG_SIZE;
    memcpy(out, data + SL_DATA_HEADER, *out_len);
    return SL_FRAME;
}

sl_result_t sl_receive(secure_link_t *link, const uint8_t *data, size_t len, uint32_t now_ms,
                       uint8_t *out, size_t *out_len) {
    if (len < 2 || data[0] != MAGIC) {
        return SL_IGNORE;
    }
    switch (data[1]) {
        case TYPE_HELLO:
            return receive_hello(link, data, len, out, out_len);
        case TYPE_TO_HAND:
            return receive_data(link, data, len, now_ms, out, out_len);
        default:
            return SL_IGNORE;
    }
}

size_t sl_seal(secure_link_t *link, const uint8_t *frame, size_t len, uint8_t *out) {
    out[0] = MAGIC;
    out[1] = TYPE_FROM_HAND;
    put_u32(out + 2, ++link->active.tx);
    memcpy(out + SL_DATA_HEADER, frame, len);
    put_tag(link, link->active.key, sizeof(link->active.key), out, SL_DATA_HEADER + len);
    return SL_DATA_HEADER + len + SL_TAG_SIZE;
}
