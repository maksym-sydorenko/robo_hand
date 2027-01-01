// Requests from all transports: who may control the hand, the hand itself and its settings.
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "hand.h"
#include "protocol.h"

// In the order of priority. Two controllers at once would pull the fingers to and fro, so
// one is refused for a second after each request of a higher one.
typedef enum {
    SOURCE_WEB,
    SOURCE_UDP,
    SOURCE_USB,
    SOURCE_COUNT,
} source_t;

// Load the settings; the hand starts in the safe pose.
void commands_init(void);

// Run a request and put the reply into out (PROTO_MAX_FRAME bytes). Returns its size.
size_t commands_run(const proto_frame_t *request, source_t source, uint8_t *out);

// Advance the movement by one period; gives the angles to set.
void commands_step(uint32_t period_ms, uint16_t angle[HAND_SERVOS]);
