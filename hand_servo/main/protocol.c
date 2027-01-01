#include "protocol.h"

#include <string.h>

uint16_t proto_crc16(const uint8_t *data, size_t len) {
    uint16_t crc = 0xFFFF;
    for (size_t i = 0; i < len; ++i) {
        crc ^= (uint16_t)(data[i] << 8);
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021) : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

static void discard(proto_parser_t *p, size_t count) {
    p->len -= count;
    memmove(p->buf, p->buf + count, p->len);
}

void proto_push(proto_parser_t *p, uint8_t byte) {
    // Cannot be full if proto_next() was drained: a partial frame is always shorter.
    if (p->len == sizeof(p->buf)) {
        discard(p, 1);
    }
    p->buf[p->len++] = byte;
}

bool proto_next(proto_parser_t *p, proto_frame_t *out) {
    while (p->len > 0) {
        if (p->buf[0] != PROTO_SYNC0 ||
            (p->len > 1 && p->buf[1] != PROTO_SYNC1) ||
            (p->len > 4 && p->buf[4] > PROTO_MAX_PAYLOAD)) {
            discard(p, 1);
            continue;
        }
        if (p->len < PROTO_HEADER_SIZE) {
            return false;
        }

        uint8_t payload_len = p->buf[4];
        size_t body = PROTO_HEADER_SIZE + payload_len;
        if (p->len < body + PROTO_CRC_SIZE) {
            return false;
        }
        if (proto_crc16(p->buf + 2, body - 2) != proto_get_u16(p->buf + body)) {
            discard(p, 1);
            continue;
        }

        out->cmd = p->buf[2];
        out->seq = p->buf[3];
        out->len = payload_len;
        memcpy(out->payload, p->buf + PROTO_HEADER_SIZE, payload_len);
        discard(p, body + PROTO_CRC_SIZE);
        return true;
    }
    return false;
}

bool proto_drop_partial(proto_parser_t *p) {
    if (p->len == 0) {
        return false;
    }
    discard(p, 1);
    return true;
}

size_t proto_encode(const proto_frame_t *frame, uint8_t *out) {
    size_t body = PROTO_HEADER_SIZE + frame->len;
    out[0] = PROTO_SYNC0;
    out[1] = PROTO_SYNC1;
    out[2] = frame->cmd;
    out[3] = frame->seq;
    out[4] = frame->len;
    memcpy(out + PROTO_HEADER_SIZE, frame->payload, frame->len);
    proto_put_u16(out + body, proto_crc16(out + 2, body - 2));
    return body + PROTO_CRC_SIZE;
}
