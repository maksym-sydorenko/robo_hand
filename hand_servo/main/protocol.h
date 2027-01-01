// Protocol v2 framing (see PROTOCOL.md). No ESP-IDF dependencies: host-testable
// and shared by every transport (UART now, Wi-Fi and Bluetooth later).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// FE A2 | CMD | SEQ | LEN | PAYLOAD[LEN] | CRC16 (little-endian, over CMD..PAYLOAD)
#define PROTO_SYNC0 0xFE
#define PROTO_SYNC1 0xA2
#define PROTO_HEADER_SIZE 5
#define PROTO_CRC_SIZE 2
#define PROTO_MAX_PAYLOAD 128
#define PROTO_MAX_FRAME (PROTO_HEADER_SIZE + PROTO_MAX_PAYLOAD + PROTO_CRC_SIZE)

typedef struct {
    uint8_t cmd;
    uint8_t seq;
    uint8_t len;
    uint8_t payload[PROTO_MAX_PAYLOAD];
} proto_frame_t;

// One parser per transport. Zero-initialise before use.
typedef struct {
    uint8_t buf[PROTO_MAX_FRAME];
    size_t len;
} proto_parser_t;

// CRC-16/CCITT-FALSE: poly 0x1021, init 0xFFFF. "123456789" -> 0x29B1.
uint16_t proto_crc16(const uint8_t *data, size_t len);

// Add one byte, then call proto_next() until it returns false.
void proto_push(proto_parser_t *p, uint8_t byte);

// Take the next valid frame out of the buffer. Damaged data is skipped one byte
// at a time, so a good frame that follows a bad one is not lost.
bool proto_next(proto_parser_t *p, proto_frame_t *out);

// The line went quiet: give up on the unfinished frame at the head of the buffer.
// Call proto_next() until false, then this, while it returns true.
bool proto_drop_partial(proto_parser_t *p);

// Serialise a frame; out must hold PROTO_MAX_FRAME bytes. Returns the size.
size_t proto_encode(const proto_frame_t *frame, uint8_t *out);

static inline uint16_t proto_get_u16(const uint8_t *p) {
    return (uint16_t)(p[0] | (p[1] << 8));
}

static inline void proto_put_u16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)(v & 0xFF);
    p[1] = (uint8_t)(v >> 8);
}
