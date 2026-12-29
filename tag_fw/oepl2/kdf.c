#include "kdf.h"

#include <string.h>

#include "crypto.h"

void deriveKp(const char *code, const uint8_t *mac, uint8_t *kp) {
    uint8_t x[16];
    memcpy(kp, code, CODE_DATA);
    kp[15] = 0;
    for (int r = 0; r < 1024; r++) {
        memcpy(x, mac, 8);
        memcpy(x + 8, "OEPL2KDF", 8);
        aesBlock(kp, x);
        for (int i = 0; i < 16; i++) kp[i] ^= x[i];
    }
}

void deriveKa(const uint8_t *kt, const uint8_t *ap, uint8_t *ka) {
    memcpy(ka, "OEPL2AP", 8);
    memcpy(ka + 8, ap, 8);
    aesBlock(kt, ka);
}

void deriveKmac(const uint8_t *ka, uint8_t *kmac) {
    memcpy(kmac, "OEPL2-BLOCK-MAC", 16);
    aesBlock(ka, kmac);
}
