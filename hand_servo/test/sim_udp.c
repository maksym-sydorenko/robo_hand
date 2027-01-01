// The hand without the hardware: the firmware's logic behind a UDP port. Linux:
//   gcc -Wall -Wextra -I../main sim_udp.c ../main/{protocol,hand,secure_link}.c -o sim_udp && ./sim_udp
// The key is the bytes 00 01 .. 0F. For tests only: anyone may know it.
#include <arpa/inet.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#include "hand.h"
#include "hmac_sha256.h"
#include "secure_link.h"

static uint32_t now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint32_t)(t.tv_sec * 1000 + t.tv_nsec / 1000000);
}

static void random_bytes(uint8_t *out, size_t len) {
    FILE *f = fopen("/dev/urandom", "rb");
    if (!f || fread(out, 1, len, f) != len) abort();
    fclose(f);
}

int main(void) {
    uint8_t key[SL_KEY_SIZE];
    for (int i = 0; i < SL_KEY_SIZE; ++i) key[i] = (uint8_t)i;
    static secure_link_t link;
    sl_init(&link, key, hmac_sha256, random_bytes);
    static hand_t hand;
    hand_settings_t settings;
    hand_default_settings(&settings);
    hand_init(&hand, &settings);

    int sock = socket(AF_INET, SOCK_DGRAM, 0);
    struct sockaddr_in addr = {.sin_family = AF_INET, .sin_port = htons(4210)};
    if (bind(sock, (struct sockaddr *)&addr, sizeof(addr))) { perror("bind"); return 1; }
    printf("listening\n");
    fflush(stdout);

    uint32_t next = now_ms(), last_print = 0;
    bool was_safe = true;
    while (true) {
        int wait = (int)(next - now_ms());
        struct pollfd p = {.fd = sock, .events = POLLIN};
        if (poll(&p, 1, wait > 0 ? wait : 0) > 0) {
            uint8_t rx[SL_MAX_DATAGRAM + 1], out[SL_MAX_DATAGRAM], sealed[SL_MAX_DATAGRAM], reply_bytes[PROTO_MAX_FRAME];
            struct sockaddr_in from;
            socklen_t from_len = sizeof(from);
            ssize_t len = recvfrom(sock, rx, sizeof(rx), 0, (struct sockaddr *)&from, &from_len);
            size_t out_len = 0;
            sl_result_t r = len > 0 ? sl_receive(&link, rx, (size_t)len, now_ms(), out, &out_len) : SL_IGNORE;
            if (r == SL_WELCOME) sendto(sock, out, out_len, 0, (struct sockaddr *)&from, from_len);
            proto_parser_t parser = {0};
            proto_frame_t request, reply;
            for (size_t i = 0; r == SL_FRAME && i < out_len; ++i) {
                proto_push(&parser, out[i]);
                while (proto_next(&parser, &request)) {
                    hand_handle(&hand, &request, now_ms(), &reply);
                    size_t n = sl_seal(&link, reply_bytes, proto_encode(&reply, reply_bytes), sealed);
                    sendto(sock, sealed, n, 0, (struct sockaddr *)&from, from_len);
                }
            }
        }
        if ((int)(next - now_ms()) <= 0) {
            hand_step(&hand, now_ms(), 20);
            next += 20;
            if (hand.safe_pose != was_safe || now_ms() - last_print > 1000) {
                was_safe = hand.safe_pose;
                last_print = now_ms();
                printf("%s", hand.safe_pose ? "SAFE" : "    ");
                for (int i = 0; i < HAND_SERVOS; ++i) printf(" %4u", hand.current[i]);
                printf("\n");
                fflush(stdout);
            }
        }
    }
}
