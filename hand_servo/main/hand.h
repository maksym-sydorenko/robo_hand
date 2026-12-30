// Hand state and command handling. No ESP-IDF dependencies and no locking:
// the caller serialises access and drives the hardware.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "protocol.h"

#define HAND_FW_VERSION "v2.3"
#define HAND_SERVOS 5

// Angles are in tenths of a degree, 0..1800; 900 is the middle.
#define HAND_ANGLE_MAX 1800
#define HAND_ANGLE_MIDDLE 900
#define HAND_MIN_RANGE 10         // least distance between open and closed

#define HAND_SPEED_MIN 10         // degrees per second
#define HAND_SPEED_MAX 1000
#define HAND_SPEED_DEFAULT 90      // faster moves draw more current than USB can give
// All servos together move at most this many times the speed of one, in percent: they share
// one supply. One may move at full speed; five slow down to less than a third of it.
#define HAND_TOTAL_SPEED_PERCENT 150
#define HAND_TIMEOUT_MIN 200      // ms without a valid frame before the safe pose
#define HAND_TIMEOUT_MAX 60000
#define HAND_TIMEOUT_DEFAULT 1000

typedef enum {
    CMD_GET_INFO = 0x00,
    CMD_SET_SERVO = 0x01,
    CMD_GET_SERVO = 0x02,
    CMD_SET_ALL = 0x03,
    CMD_GET_ALL = 0x04,
    CMD_SET_CALIBRATION = 0x05,
    CMD_GET_CALIBRATION = 0x06,
    CMD_SET_CONFIG = 0x07,
    CMD_GET_CONFIG = 0x08,
    CMD_SET_WIFI = 0x10,          // from here on: commands.c
    CMD_GET_WIFI = 0x11,
    CMD_GET_ACCESS = 0x12,
    CMD_REPLY = 0x80,             // set in replies
} hand_cmd_t;

typedef enum {
    STATUS_OK = 0,
    STATUS_BAD_CMD = 1,
    STATUS_BAD_LENGTH = 2,
    STATUS_BAD_VALUE = 3,
    STATUS_STORAGE = 4,           // applied, but not saved to flash
    STATUS_NOT_ALLOWED = 5,       // not over this transport
    STATUS_BUSY = 6,              // somebody with a higher priority controls the hand
} hand_status_t;

// GET_ALL flag: no angle was set since boot or since the link was lost.
#define HAND_FLAG_SAFE_POSE 0x01

// What is kept in flash.
typedef struct {
    // Angles of the open and the closed finger, in either order: it depends on how the
    // string is wound. The servo stays between them. 0 and 1800 mean not calibrated.
    uint16_t open[HAND_SERVOS];
    uint16_t closed[HAND_SERVOS];
    uint16_t speed;               // degrees per second
    uint16_t timeout_ms;
} hand_settings_t;

typedef struct {
    hand_settings_t settings;
    uint16_t target[HAND_SERVOS];
    uint16_t current[HAND_SERVOS]; // commanded position on the way to the target
    uint32_t last_frame_ms;
    bool safe_pose;
    uint8_t boot;                 // changes with every start, so that clients notice one
    uint8_t reset_reason;         // of the last start, esp_reset_reason_t
} hand_t;

void hand_default_settings(hand_settings_t *settings);
bool hand_settings_valid(const hand_settings_t *settings);

// Start in the safe pose. Invalid settings are replaced with the defaults.
void hand_init(hand_t *hand, const hand_settings_t *settings);

// Handle one request and fill the reply. Returns true if the settings changed
// and have to be saved.
bool hand_handle(hand_t *hand, const proto_frame_t *request, uint32_t now_ms, proto_frame_t *reply);

// Advance current[] towards target[] by one period; on link loss go to the safe pose.
void hand_step(hand_t *hand, uint32_t now_ms, uint32_t period_ms);
