// Host tests for protocol.c and hand.c (no ESP-IDF needed):
//   gcc -Wall -Wextra -I../main test_host.c ../main/protocol.c ../main/hand.c -o test_host && ./test_host
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hand.h"
#include "protocol.h"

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
    CHECK(r.payload[0] == STATUS_OK && r.payload[1] == HAND_SERVOS && r.len == 2 + strlen(HAND_FW_VERSION));
    r = call(&h, CMD_GET_ALL, NULL, 0, 0, NULL);
    CHECK(r.len == 22 && r.payload[1] == HAND_FLAG_SAFE_POSE && proto_get_u16(r.payload + 2) == 900);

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

int main(void) {
    test_encoding();
    test_parser();
    test_noise();
    test_commands();
    test_motion();
    test_settings();
    printf(s_failed ? "%d FAILED\n" : "all passed\n", s_failed);
    return s_failed != 0;
}
