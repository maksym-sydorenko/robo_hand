#include "access.h"

#include <string.h>

#include "bootloader_random.h"
#include "esp_log.h"
#include "esp_random.h"
#include "mbedtls/md.h"

#include "storage.h"

#define RECORD "access"

static char s_password[ACCESS_PASSWORD_LEN + 1];

void access_init(void) {
    if (storage_load(RECORD, s_password, sizeof(s_password)) == ESP_OK &&
        strnlen(s_password, sizeof(s_password)) == ACCESS_PASSWORD_LEN) {
        return;
    }
    // 32 characters that are not mistaken for one another: 60 bits.
    static const char alphabet[] = "abcdefghjkmnpqrstuvwxyz023456789";
    _Static_assert(sizeof(alphabet) == 33, "32 characters");
    uint8_t random[ACCESS_PASSWORD_LEN];
    // Without the radio the generator needs this source to be truly random.
    bootloader_random_enable();
    esp_fill_random(random, sizeof(random));
    bootloader_random_disable();
    for (int i = 0; i < ACCESS_PASSWORD_LEN; ++i) {
        s_password[i] = alphabet[random[i] % 32];
    }
    s_password[ACCESS_PASSWORD_LEN] = 0;
    if (storage_save(RECORD, s_password, sizeof(s_password)) != ESP_OK) {
        ESP_LOGE("access", "password not saved: it will be another one after a restart");
    }
}

const char *access_password(void) {
    return s_password;
}

void access_hmac(const uint8_t *key, size_t key_len, const uint8_t *data, size_t len, uint8_t out[32]) {
    // Fails only on bad arguments; then the result must not be predictable.
    if (mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), key, key_len, data, len, out) != 0) {
        esp_fill_random(out, 32);
    }
}
