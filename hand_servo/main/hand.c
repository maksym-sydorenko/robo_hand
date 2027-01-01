#include "hand.h"

#include <string.h>

static uint16_t clamp(uint16_t v, uint16_t lo, uint16_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static uint16_t bounded(const hand_t *hand, int id, uint16_t angle) {
    uint16_t open = hand->settings.open[id], closed = hand->settings.closed[id];
    return open < closed ? clamp(angle, open, closed) : clamp(angle, closed, open);
}

static bool calibration_valid(uint16_t open, uint16_t closed) {
    return open <= HAND_ANGLE_MAX && closed <= HAND_ANGLE_MAX &&
           (open + HAND_MIN_RANGE <= closed || closed + HAND_MIN_RANGE <= open);
}

// The open finger; the middle while it is not known where that is.
static uint16_t safe_angle(const hand_t *hand, int id) {
    bool calibrated = hand->settings.open[id] != 0 || hand->settings.closed[id] != HAND_ANGLE_MAX;
    return calibrated ? hand->settings.open[id] : HAND_ANGLE_MIDDLE;
}

static bool config_valid(uint16_t speed, uint16_t timeout_ms) {
    return speed >= HAND_SPEED_MIN && speed <= HAND_SPEED_MAX &&
           timeout_ms >= HAND_TIMEOUT_MIN && timeout_ms <= HAND_TIMEOUT_MAX;
}

static void go_safe(hand_t *hand) {
    for (int id = 0; id < HAND_SERVOS; ++id) {
        hand->target[id] = safe_angle(hand, id);
    }
    hand->safe_pose = true;
}

void hand_default_settings(hand_settings_t *settings) {
    for (int id = 0; id < HAND_SERVOS; ++id) {
        settings->open[id] = 0;
        settings->closed[id] = HAND_ANGLE_MAX;
    }
    settings->speed = HAND_SPEED_DEFAULT;
    settings->timeout_ms = HAND_TIMEOUT_DEFAULT;
}

bool hand_settings_valid(const hand_settings_t *settings) {
    for (int id = 0; id < HAND_SERVOS; ++id) {
        if (!calibration_valid(settings->open[id], settings->closed[id])) {
            return false;
        }
    }
    return config_valid(settings->speed, settings->timeout_ms);
}

void hand_init(hand_t *hand, const hand_settings_t *settings) {
    memset(hand, 0, sizeof(*hand));
    if (hand_settings_valid(settings)) {
        hand->settings = *settings;
    } else {
        hand_default_settings(&hand->settings);
    }
    go_safe(hand);
    memcpy(hand->current, hand->target, sizeof(hand->current));
}

// Servo ids are 1-based on the wire. Returns the index, or -1.
static int servo_index(uint8_t id) {
    return (id >= 1 && id <= HAND_SERVOS) ? id - 1 : -1;
}

static void reply_u8(proto_frame_t *reply, uint8_t v) {
    reply->payload[reply->len++] = v;
}

static void reply_u16(proto_frame_t *reply, uint16_t v) {
    proto_put_u16(reply->payload + reply->len, v);
    reply->len += 2;
}

static hand_status_t execute(hand_t *hand, const proto_frame_t *rq, proto_frame_t *reply, bool *changed) {
    static const uint8_t request_len[] = {
        [CMD_GET_INFO] = 0,
        [CMD_SET_SERVO] = 3,
        [CMD_GET_SERVO] = 1,
        [CMD_SET_ALL] = 2 * HAND_SERVOS,
        [CMD_GET_ALL] = 0,
        [CMD_SET_CALIBRATION] = 5,
        [CMD_GET_CALIBRATION] = 1,
        [CMD_SET_CONFIG] = 4,
        [CMD_GET_CONFIG] = 0,
    };
    if (rq->cmd >= sizeof(request_len)) {
        return STATUS_BAD_CMD;
    }
    if (rq->len != request_len[rq->cmd]) {
        return STATUS_BAD_LENGTH;
    }

    hand_settings_t *s = &hand->settings;
    int id = -1;
    if (rq->cmd == CMD_SET_SERVO || rq->cmd == CMD_GET_SERVO ||
        rq->cmd == CMD_SET_CALIBRATION || rq->cmd == CMD_GET_CALIBRATION) {
        id = servo_index(rq->payload[0]);
        if (id < 0) {
            return STATUS_BAD_VALUE;
        }
    }

    switch (rq->cmd) {
        case CMD_GET_INFO:
            reply_u8(reply, HAND_SERVOS);
            reply_u8(reply, hand->reset_reason);
            memcpy(reply->payload + reply->len, HAND_FW_VERSION, strlen(HAND_FW_VERSION));
            reply->len += (uint8_t)strlen(HAND_FW_VERSION);
            break;

        case CMD_SET_SERVO: {
            uint16_t angle = proto_get_u16(rq->payload + 1);
            if (angle > HAND_ANGLE_MAX) {
                return STATUS_BAD_VALUE;
            }
            hand->target[id] = bounded(hand, id, angle);
            hand->safe_pose = false;
        }
        // fall through - the reply is the servo's state
        case CMD_GET_SERVO:
            reply_u8(reply, rq->payload[0]);
            reply_u16(reply, hand->target[id]);
            reply_u16(reply, hand->current[id]);
            break;

        case CMD_SET_ALL:
            // All or nothing: check every angle before moving anything.
            for (int i = 0; i < HAND_SERVOS; ++i) {
                if (proto_get_u16(rq->payload + 2 * i) > HAND_ANGLE_MAX) {
                    return STATUS_BAD_VALUE;
                }
            }
            for (int i = 0; i < HAND_SERVOS; ++i) {
                hand->target[i] = bounded(hand, i, proto_get_u16(rq->payload + 2 * i));
            }
            hand->safe_pose = false;
            break;

        case CMD_GET_ALL:
            reply_u8(reply, hand->safe_pose ? HAND_FLAG_SAFE_POSE : 0);
            for (int i = 0; i < HAND_SERVOS; ++i) {
                reply_u16(reply, hand->target[i]);
                reply_u16(reply, hand->current[i]);
            }
            reply_u8(reply, hand->boot);
            break;

        case CMD_SET_CALIBRATION: {
            uint16_t open = proto_get_u16(rq->payload + 1);
            uint16_t closed = proto_get_u16(rq->payload + 3);
            if (!calibration_valid(open, closed)) {
                return STATUS_BAD_VALUE;
            }
            *changed = s->open[id] != open || s->closed[id] != closed;
            s->open[id] = open;
            s->closed[id] = closed;
            // A servo left outside the new range moves in at the limited speed.
            hand->target[id] = bounded(hand, id, hand->target[id]);
        }
        // fall through - the reply is the servo's calibration
        case CMD_GET_CALIBRATION:
            reply_u8(reply, rq->payload[0]);
            reply_u16(reply, s->open[id]);
            reply_u16(reply, s->closed[id]);
            break;

        case CMD_SET_CONFIG: {
            uint16_t speed = proto_get_u16(rq->payload);
            uint16_t timeout_ms = proto_get_u16(rq->payload + 2);
            if (!config_valid(speed, timeout_ms)) {
                return STATUS_BAD_VALUE;
            }
            *changed = s->speed != speed || s->timeout_ms != timeout_ms;
            s->speed = speed;
            s->timeout_ms = timeout_ms;
        }
        // fall through - the reply is the configuration
        case CMD_GET_CONFIG:
            reply_u16(reply, s->speed);
            reply_u16(reply, s->timeout_ms);
            break;
    }
    return STATUS_OK;
}

bool hand_handle(hand_t *hand, const proto_frame_t *request, uint32_t now_ms, proto_frame_t *reply) {
    bool changed = false;
    hand->last_frame_ms = now_ms;

    reply->cmd = request->cmd | CMD_REPLY;
    reply->seq = request->seq;
    reply->len = 1;
    reply->payload[0] = execute(hand, request, reply, &changed);
    return changed;
}

void hand_step(hand_t *hand, uint32_t now_ms, uint32_t period_ms) {
    // Unsigned difference: correct across the 49-day wrap of the clock.
    if (!hand->safe_pose && now_ms - hand->last_frame_ms > hand->settings.timeout_ms) {
        go_safe(hand);
    }

    // degrees/s * ms / 100 = tenths of a degree; at least one, so slow speeds still move.
    uint32_t step = hand->settings.speed * period_ms / 100;
    uint32_t moving = 0;
    for (int id = 0; id < HAND_SERVOS; ++id) {
        moving += hand->target[id] != hand->current[id];
    }
    if (moving * 100 > HAND_TOTAL_SPEED_PERCENT) {
        step = step * HAND_TOTAL_SPEED_PERCENT / (moving * 100);
    }
    if (step == 0) {
        step = 1;
    }
    for (int id = 0; id < HAND_SERVOS; ++id) {
        int32_t diff = (int32_t)hand->target[id] - hand->current[id];
        if (diff > (int32_t)step) {
            diff = step;
        } else if (diff < -(int32_t)step) {
            diff = -(int32_t)step;
        }
        hand->current[id] = (uint16_t)(hand->current[id] + diff);
    }
}
