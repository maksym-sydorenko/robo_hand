// Host tests for the firmware logic (no ESP-IDF needed):
//   gcc -Wall -Wextra -I../main test_host.c ../main/{protocol,hand,secure_link,wifi_settings}.c -o test_host && ./test_host
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hand.h"
#include "hmac_sha256.h"
#include "protocol.h"
#include "secure_link.h"
#include "wifi_settings.h"

static int s_failed;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __func__, __LINE__, #c); s_failed++; } } while (0)

static int feed(proto_parser_t *p, const uint8_t *data, size_t len, proto_frame_t *last) {
    int frames = 0;
    for (size_t i = 0; i < len; ++i) {
        proto_push(p, data[i]);
        while (proto_next(p, last)) frames++;
    }
    return frames;
}

static proto_frame_t frame(uint8_t cmd, const uint8_t *payload, uint8_t len) {
    proto_frame_t f = {.cmd = cmd, .seq = 7, .len = len};
    if (len) memcpy(f.payload, payload, len);
    return f;
}

static proto_frame_t call(hand_t *h, uint8_t cmd, const uint8_t *payload, uint8_t len, uint32_t now, bool *changed) {
    proto_frame_t rq = frame(cmd, payload, len), reply;
    bool c = hand_handle(h, &rq, now, &reply);
    if (changed) *changed = c;
    CHECK(reply.cmd == (cmd | CMD_REPLY) && reply.seq == 7);
    return reply;
}

static void new_hand(hand_t *h) {
    hand_settings_t s;
    hand_default_settings(&s);
    hand_init(h, &s);
}

static void test_encoding(void) {
    CHECK(proto_crc16((const uint8_t *)"123456789", 9) == 0x29B1);
    // The same bytes are checked in the PC tests (PacketTests.cs).
    const uint8_t expected[] = {0xFE, 0xA2, 0x01, 0x07, 0x03, 0x02, 0x84, 0x03, 0xE7, 0x3E};
    uint8_t out[PROTO_MAX_FRAME];
    proto_frame_t f = frame(CMD_SET_SERVO, (const uint8_t[]){2, 0x84, 0x03}, 3);
    size_t n = proto_encode(&f, out);
    printf("vector:");
    for (size_t i = 0; i < n; ++i) printf(" %02X", out[i]);
    printf("\n");
    CHECK(n == sizeof(expected) && memcmp(out, expected, n) == 0);
}

static void test_parser(void) {
    proto_parser_t p = {0};
    proto_frame_t f = frame(CMD_GET_ALL, NULL, 0), got;
    uint8_t good[PROTO_MAX_FRAME], bad[PROTO_MAX_FRAME], v1[] = {0xFE, 0x01, 0x02, 0x00, 0x02, 0x6E};
    size_t n = proto_encode(&f, good);

    CHECK(feed(&p, good, n, &got) == 1 && got.cmd == CMD_GET_ALL && got.len == 0);
    CHECK(feed(&p, (const uint8_t *)"boot \xFE\xFE", 7, &got) == 0);
    CHECK(feed(&p, good, n, &got) == 1);
    CHECK(feed(&p, v1, sizeof(v1), &got) == 0);
    CHECK(feed(&p, good, n, &got) == 1);

    // Any single damaged byte: rejected, and the parser recovers.
    for (size_t i = 0; i < n; ++i) {
        memcpy(bad, good, n);
        bad[i] ^= 0x10;
        CHECK(feed(&p, bad, n, &got) == 0);
        int frames = 0;
        for (int k = 0; k < 12; ++k) frames += feed(&p, good, n, &got);
        while (proto_drop_partial(&p)) while (proto_next(&p, &got)) frames++;
        CHECK(frames == 12);
    }

    // Oversized length must not block the parser (v1 hung here until a reboot).
    CHECK(feed(&p, (const uint8_t[]){0xFE, 0xA2, 0x01, 0x00, 0xFF}, 5, &got) == 0);
    CHECK(feed(&p, good, n, &got) == 1);

    // A full-size frame fits.
    f.len = PROTO_MAX_PAYLOAD;
    memset(f.payload, 0xFE, sizeof(f.payload));
    n = proto_encode(&f, good);
    CHECK(n == PROTO_MAX_FRAME && feed(&p, good, n, &got) == 1 && got.len == PROTO_MAX_PAYLOAD);
}

static void test_noise(void) {
    proto_parser_t p = {0};
    proto_frame_t f = frame(CMD_GET_ALL, NULL, 0), got;
    uint8_t good[PROTO_MAX_FRAME];
    size_t n = proto_encode(&f, good);
    hand_t h;
    new_hand(&h);
    srand(1);
    for (int i = 0; i < 2000000; ++i) {
        // Mostly sync bytes and small values, to get deep into the parser.
        int r = rand();
        uint8_t b = (r % 4 == 0) ? 0xFE : (r % 4 == 1) ? 0xA2 : (uint8_t)(rand() >> 3);
        proto_push(&p, b);
        while (proto_next(&p, &got)) {
            proto_frame_t reply;
            hand_handle(&h, &got, i, &reply);
            CHECK(reply.len <= PROTO_MAX_PAYLOAD);
        }
        CHECK(p.len < PROTO_MAX_FRAME);
    }
    while (proto_drop_partial(&p)) while (proto_next(&p, &got)) {}
    CHECK(feed(&p, good, n, &got) == 1);
}

static void test_commands(void) {
    hand_t h;
    new_hand(&h);
    bool changed;

    proto_frame_t r = call(&h, CMD_GET_INFO, NULL, 0, 0, NULL);
    CHECK(r.payload[0] == STATUS_OK && r.payload[1] == HAND_SERVOS && r.len == 3 + strlen(HAND_FW_VERSION));
    r = call(&h, CMD_GET_ALL, NULL, 0, 0, NULL);
    CHECK(r.len == 23 && r.payload[1] == HAND_FLAG_SAFE_POSE && proto_get_u16(r.payload + 2) == 900);

    CHECK(call(&h, 0x55, NULL, 0, 0, NULL).payload[0] == STATUS_BAD_CMD);
    CHECK(call(&h, CMD_SET_SERVO, (const uint8_t[]){1, 0}, 2, 0, NULL).payload[0] == STATUS_BAD_LENGTH);
    CHECK(call(&h, CMD_SET_SERVO, (const uint8_t[]){0, 0, 0}, 3, 0, NULL).payload[0] == STATUS_BAD_VALUE);
    CHECK(call(&h, CMD_SET_SERVO, (const uint8_t[]){6, 0, 0}, 3, 0, NULL).payload[0] == STATUS_BAD_VALUE);
    CHECK(call(&h, CMD_SET_SERVO, (const uint8_t[]){1, 0x09, 0x07}, 3, 0, NULL).payload[0] == STATUS_BAD_VALUE); // 1801
    CHECK(h.safe_pose && h.target[0] == 900);

    // One bad angle: nothing moves.
    uint8_t all[10];
    for (int i = 0; i < 5; ++i) proto_put_u16(all + 2 * i, 100 * i);
    proto_put_u16(all + 8, 0xFFFF);
    CHECK(call(&h, CMD_SET_ALL, all, 10, 0, NULL).payload[0] == STATUS_BAD_VALUE && h.target[1] == 900);
    proto_put_u16(all + 8, 1800);
    CHECK(call(&h, CMD_SET_ALL, all, 10, 0, NULL).payload[0] == STATUS_OK && h.target[1] == 100 && h.target[4] == 1800);
    CHECK(!h.safe_pose);

    // Calibration: applied to the target at once, later angles are clamped.
    uint8_t b[5] = {5};
    proto_put_u16(b + 1, 300);
    proto_put_u16(b + 3, 1200);
    r = call(&h, CMD_SET_CALIBRATION, b, 5, 0, &changed);
    CHECK(r.payload[0] == STATUS_OK && changed && h.target[4] == 1200);
    call(&h, CMD_SET_CALIBRATION, b, 5, 0, &changed);
    CHECK(!changed);
    r = call(&h, CMD_SET_SERVO, (const uint8_t[]){5, 0, 0}, 3, 0, NULL);
    CHECK(r.len == 6 && proto_get_u16(r.payload + 2) == 300);
    proto_put_u16(b + 3, 305);
    CHECK(call(&h, CMD_SET_CALIBRATION, b, 5, 0, &changed).payload[0] == STATUS_BAD_VALUE && !changed);
    CHECK(h.settings.closed[4] == 1200);

    // A finger wound the other way: open above closed.
    proto_put_u16(b + 1, 1500);
    proto_put_u16(b + 3, 400);
    CHECK(call(&h, CMD_SET_CALIBRATION, b, 5, 0, &changed).payload[0] == STATUS_OK && changed);
    call(&h, CMD_SET_SERVO, (const uint8_t[]){5, 0, 0}, 3, 0, NULL);
    CHECK(h.target[4] == 400);
    hand_step(&h, 5000, 20);
    CHECK(h.safe_pose && h.target[4] == 1500 && h.target[0] == 900); // open; not calibrated: middle

    uint8_t c[4];
    proto_put_u16(c, 5);
    proto_put_u16(c + 2, 1000);
    CHECK(call(&h, CMD_SET_CONFIG, c, 4, 0, &changed).payload[0] == STATUS_BAD_VALUE && !changed);
    proto_put_u16(c, 100);
    CHECK(call(&h, CMD_SET_CONFIG, c, 4, 0, &changed).payload[0] == STATUS_OK && changed && h.settings.speed == 100);
}

static void test_motion(void) {
    hand_t h;
    new_hand(&h);
    h.settings.speed = 360;
    uint32_t t = 0xFFFFFF00u; // across the clock wrap
    call(&h, CMD_SET_SERVO, (const uint8_t[]){1, 0, 0}, 3, t, NULL);
    hand_step(&h, t, 20);
    CHECK(h.current[0] == 900 - 72); // 360 deg/s: 7.2 degrees in 20 ms
    for (int i = 0; i < 12; ++i) hand_step(&h, t += 20, 20);
    CHECK(h.current[0] == 0);

    // Any valid frame keeps the pose; silence brings the safe one.
    call(&h, CMD_GET_ALL, NULL, 0, t += 900, NULL);
    hand_step(&h, t += 1000, 20);
    CHECK(!h.safe_pose && h.current[0] == 0);
    hand_step(&h, ++t, 20);
    CHECK(h.safe_pose && h.target[0] == 900 && h.current[0] == 72);
}

static void test_total_speed(void) {
    // Tenths of a degree in 20 ms at 90 deg/s, by the number of servos moving.
    static const int expected[] = {0, 18, 18, 15, 11, 9};
    for (int n = 1; n <= HAND_SERVOS; ++n) {
        hand_t h;
        new_hand(&h);
        for (int i = 0; i < n; ++i) h.target[i] = i % 2 ? 0 : 1800;
        hand_step(&h, 0, 20);
        for (int i = 0; i < HAND_SERVOS; ++i) CHECK(abs(h.current[i] - 900) == (i < n ? expected[n] : 0));
        // Everything arrives, even at the lowest speed.
        h.settings.speed = HAND_SPEED_MIN;
        for (int k = 0; k < 1000; ++k) hand_step(&h, 0, 20);
        CHECK(memcmp(h.current, h.target, sizeof(h.current)) == 0);
    }
}

static void test_settings(void) {
    hand_settings_t s;
    hand_t h;
    memset(&s, 0xFF, sizeof(s));
    hand_init(&h, &s);
    CHECK(h.settings.speed == HAND_SPEED_DEFAULT && h.settings.closed[0] == 1800);
    s = h.settings;
    s.open[2] = 1000;
    hand_init(&h, &s);
    CHECK(h.current[2] == 1000); // starts with the finger open
}

// ---- secure_link ----

static void fixed_random(uint8_t *out, size_t len) { memset(out, 0x22, len); }
static uint8_t s_random;
static void counting_random(uint8_t *out, size_t len) { memset(out, ++s_random, len); }

// A client's datagrams, made as the PC makes them.
typedef struct { uint8_t key[32]; uint32_t tx; } client_t;

static size_t client_hello(uint8_t nonce, const uint8_t *key, uint8_t *out) {
    uint8_t mac[32];
    out[0] = 0xA3; out[1] = 1;
    memset(out + 2, nonce, 16);
    hmac_sha256(key, 16, out, 18, mac);
    memcpy(out + 18, mac, 16);
    return 34;
}

static void client_welcome(client_t *c, const uint8_t *key, const uint8_t *welcome) {
    uint8_t seed[39] = {'s', 'e', 's', 's', 'i', 'o', 'n'};
    memcpy(seed + 7, welcome + 2, 32);
    hmac_sha256(key, 16, seed, 39, c->key);
    c->tx = 0;
}

static size_t client_data(client_t *c, uint8_t *out) {
    uint8_t mac[32];
    uint32_t n = ++c->tx;
    out[0] = 0xA3; out[1] = 3;
    for (int i = 0; i < 4; ++i) out[2 + i] = (uint8_t)(n >> (8 * i));
    memcpy(out + 6, "frame", 5);
    hmac_sha256(c->key, 32, out, 11, mac);
    memcpy(out + 11, mac, 16);
    return 27;
}

static void test_secure_vectors(void) {
    // Made with Python's hmac; the same bytes are checked in the PC tests (SecureLinkTests.cs).
    static const uint8_t hello[] = {0xA3, 0x01, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E, 0x81, 0x0D, 0x2F, 0x9F, 0x82, 0xEB, 0x6C, 0x80, 0x38, 0xC8, 0xE3, 0xA8, 0x52, 0xA9, 0x28};
    static const uint8_t welcome[] = {0xA3, 0x02, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0x22, 0xA3, 0x65, 0x27, 0xB7, 0x7B, 0xD6, 0x74, 0x3F, 0xAE, 0x76, 0xDC, 0xB4, 0x9A, 0xC6, 0xA1, 0x51};
    static const uint8_t to_hand[] = {0xA3, 0x03, 0x01, 0x00, 0x00, 0x00, 0xFE, 0xA2, 0x01, 0x07, 0x03, 0x02, 0x84, 0x03, 0xE7, 0x3E, 0xA6, 0x6E, 0x12, 0xE7, 0xA2, 0x14, 0xC2, 0x5B, 0x11, 0xFD, 0x8A, 0x1A, 0x9F, 0xDE, 0x51, 0x26};
    static const uint8_t from_hand[] = {0xA3, 0x04, 0x01, 0x00, 0x00, 0x00, 0xFE, 0xA2, 0x01, 0x07, 0x03, 0x02, 0x84, 0x03, 0xE7, 0x3E, 0xCB, 0x89, 0x41, 0xFB, 0x43, 0xB7, 0xE5, 0xF7, 0x0F, 0xD9, 0x49, 0x8B, 0xCD, 0xA0, 0x2C, 0x0D};
    uint8_t key[16], out[SL_MAX_DATAGRAM];
    size_t n = 0;
    secure_link_t l;
    for (int i = 0; i < 16; ++i) key[i] = (uint8_t)i;
    sl_init(&l, key, hmac_sha256, fixed_random);
    CHECK(sl_receive(&l, hello, sizeof(hello), 0, out, &n) == SL_WELCOME && n == sizeof(welcome) && !memcmp(out, welcome, n));
    CHECK(sl_receive(&l, to_hand, sizeof(to_hand), 0, out, &n) == SL_FRAME && n == 10 && !memcmp(out, to_hand + 6, n));
    CHECK(sl_seal(&l, to_hand + 6, 10, out) == sizeof(from_hand) && !memcmp(out, from_hand, sizeof(from_hand)));
}

static void test_secure_link(void) {
    uint8_t key[16] = {1, 2, 3}, wrong[16] = {1, 2, 4}, d[SL_MAX_DATAGRAM + 1], first[64], out[SL_MAX_DATAGRAM];
    size_t n, len;
    secure_link_t l;
    client_t a, b;
    sl_init(&l, key, hmac_sha256, counting_random);

    len = client_hello(5, wrong, d);
    CHECK(sl_receive(&l, d, len, 0, out, &n) == SL_IGNORE);
    memset(&a, 0, sizeof(a));
    len = client_data(&a, d);
    CHECK(sl_receive(&l, d, len, 0, out, &n) == SL_IGNORE); // no session: an all-zero key is not one

    len = client_hello(5, key, d);
    CHECK(sl_receive(&l, d, len, 0, out, &n) == SL_WELCOME);
    memcpy(first, out, n);
    CHECK(sl_receive(&l, d, len, 0, out, &n) == SL_WELCOME && !memcmp(first, out, n)); // broadcast twice
    client_welcome(&a, key, out);

    size_t len1 = client_data(&a, first);
    CHECK(sl_receive(&l, first, len1, 100, out, &n) == SL_FRAME && n == 5 && !memcmp(out, "frame", 5));
    CHECK(sl_receive(&l, first, len1, 100, out, &n) == SL_IGNORE); // replayed
    len = client_data(&a, d);
    for (size_t i = 0; i < len; ++i) {
        d[i] ^= 1;
        CHECK(sl_receive(&l, d, len, 100, out, &n) == SL_IGNORE);
        d[i] ^= 1;
    }
    CHECK(sl_receive(&l, d, len, 100, out, &n) == SL_FRAME);
    for (size_t i = 0; i < len; ++i) CHECK(sl_receive(&l, d, i, 100, out, &n) == SL_IGNORE); // cut short
    CHECK(sl_receive(&l, d, sizeof(d), 100, out, &n) == SL_IGNORE);

    // A second client greets: the first one stays until it has been silent.
    len = client_hello(6, key, d);
    CHECK(sl_receive(&l, d, len, 200, out, &n) == SL_WELCOME);
    client_welcome(&b, key, out);
    len = client_data(&b, d);
    CHECK(sl_receive(&l, d, len, 300, out, &n) == SL_IGNORE);
    len = client_data(&a, d);
    CHECK(sl_receive(&l, d, len, 400, out, &n) == SL_FRAME);
    len = client_data(&b, d);
    CHECK(sl_receive(&l, d, len, 400 + SL_TAKEOVER_MS + 1, out, &n) == SL_FRAME);
    len = client_data(&a, d);
    CHECK(sl_receive(&l, d, len, 9000, out, &n) == SL_IGNORE); // the old session is over

    // An old greeting replayed later gives nothing: the session key is another one.
    len = client_hello(5, key, d);
    CHECK(sl_receive(&l, d, len, 90000, out, &n) == SL_WELCOME);
    CHECK(sl_receive(&l, first, len1, 90000, out, &n) == SL_IGNORE);
}

static void test_wifi_settings(void) {
    wifi_settings_t s;
    uint8_t p[PROTO_MAX_PAYLOAD] = {0};
    CHECK(!wifi_settings_parse(p, 0, &s));
    CHECK(wifi_settings_parse(p, 1, &s) && s.mode == WIFI_MODE_OFF && !s.has_key);
    CHECK(!wifi_settings_parse(p, 17, &s));                        // off takes no key
    p[0] = WIFI_MODE_AP_ONLY;
    CHECK(wifi_settings_parse(p, 1, &s) && !s.has_key);
    CHECK(wifi_settings_parse(p, 17, &s) && s.has_key);
    CHECK(!wifi_settings_parse(p, 16, &s));

    // The longest: 32 + 63 characters and the key.
    p[0] = WIFI_MODE_STATION;
    p[1] = 32; memset(p + 2, 's', 32);
    p[34] = 63; memset(p + 35, 'p', 63);
    memset(p + 98, 0x77, 16);
    CHECK(wifi_settings_parse(p, 114, &s) && strlen(s.ssid) == 32 && strlen(s.password) == 63 && s.has_key && s.key[15] == 0x77);
    CHECK(wifi_settings_parse(p, 98, &s) && !s.has_key);
    for (int len = 1; len < 128; ++len) CHECK(len == 114 || len == 98 || !wifi_settings_parse(p, (uint8_t)len, &s));
    p[34] = 7;
    CHECK(!wifi_settings_parse(p, 42, &s));                        // password too short
    p[34] = 0;
    CHECK(wifi_settings_parse(p, 35, &s) && s.password[0] == 0);   // open network
    p[34] = 63; p[5] = 0;
    CHECK(!wifi_settings_parse(p, 98, &s));
    p[1] = 33; p[5] = 's';
    CHECK(!wifi_settings_parse(p, 99, &s));
    p[1] = 0;
    CHECK(!wifi_settings_parse(p, 3, &s));
    p[0] = 3;
    CHECK(!wifi_settings_parse(p, 1, &s));
    memset(&s, 0xFF, sizeof(s));
    CHECK(!wifi_settings_valid(&s));
}

static void test_wifi_policy(void) {
    const uint8_t st = WIFI_MODE_STATION;
    wifi_policy_t p = {0};
    uint32_t t = 0xFFFFF000u; // across the clock wrap
    wifi_policy_start(&p, st, t);
    CHECK(wifi_policy_step(&p, st, false, false, 0, t) == WIFI_DO_CONNECT && !p.ap);
    CHECK(wifi_policy_step(&p, st, false, true, 0, t + 5000) == WIFI_DO_NOTHING);
    CHECK(wifi_policy_step(&p, st, false, true, 0, t + 20000) == WIFI_DO_ABORT);
    CHECK(wifi_policy_step(&p, st, false, false, 0, t + 22000) == WIFI_DO_NOTHING);
    CHECK(wifi_policy_step(&p, st, false, false, 0, t + 23000) == WIFI_DO_CONNECT && !p.ap);
    wifi_policy_step(&p, st, false, true, 0, t + 30000);
    CHECK(p.ap);
    // Somebody is in the own network: attempts are rare.
    wifi_policy_step(&p, st, false, true, 1, t += 43000);
    CHECK(wifi_policy_step(&p, st, false, false, 1, t + 59000) == WIFI_DO_NOTHING);
    CHECK(wifi_policy_step(&p, st, false, false, 1, t + 60000) == WIFI_DO_CONNECT);
    // Connected: the own network closes a minute after the last one has left.
    wifi_policy_step(&p, st, true, false, 1, t += 70000);
    wifi_policy_step(&p, st, true, false, 0, t + 59000);
    CHECK(p.ap);
    wifi_policy_step(&p, st, true, false, 0, t + 60000);
    CHECK(!p.ap);
    // Lost again: tried at once, the own network only after 30 s.
    CHECK(wifi_policy_step(&p, st, false, false, 0, t += 63000) == WIFI_DO_CONNECT && !p.ap);
    // Changed from the web page: the page's network stays.
    p.ap = true;
    wifi_policy_start(&p, st, t);
    CHECK(p.ap && wifi_policy_step(&p, st, false, false, 1, t) == WIFI_DO_CONNECT);
    wifi_policy_start(&p, WIFI_MODE_OFF, t);
    CHECK(!p.ap);
    wifi_policy_start(&p, WIFI_MODE_AP_ONLY, t);
    CHECK(p.ap && wifi_policy_step(&p, WIFI_MODE_AP_ONLY, false, false, 0, t + 99999) == WIFI_DO_NOTHING && p.ap);
}

int main(void) {
    test_encoding();
    test_parser();
    test_noise();
    test_commands();
    test_motion();
    test_total_speed();
    test_settings();
    test_secure_vectors();
    test_secure_link();
    test_wifi_settings();
    test_wifi_policy();
    printf(s_failed ? "%d FAILED\n" : "all passed\n", s_failed);
    return s_failed != 0;
}
