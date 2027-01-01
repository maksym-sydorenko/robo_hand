// The password of this hand's access point and web page, and what is computed with it.
#pragma once

#include <stddef.h>
#include <stdint.h>

#define ACCESS_PASSWORD_LEN 12

// Load the password; the first time, make a random one. Call before the radio starts.
void access_init(void);

const char *access_password(void);

void access_hmac(const uint8_t *key, size_t key_len, const uint8_t *data, size_t len, uint8_t out[32]);
