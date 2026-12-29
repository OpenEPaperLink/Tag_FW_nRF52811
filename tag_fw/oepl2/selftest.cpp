// Checks on the tag itself: make B=build-test D=-DSELF_TEST. Writes only the NFC content sector of the SPI flash.
#ifdef SELF_TEST
#include <Arduino.h>

#include "../hal/Newton_M3_nRF52811/HAL_Newton_M3.h"
#include "../include/wdt.h"
#include "app.h"
#include "crypto.h"
#include "flashmap.h"
#include "kdf.h"
#include "spiflash.h"
#include "test_vectors.h"

static int mBad;
static void check(const char *what, bool ok) {
    if (!ok) mBad++;
    if (!ok) printf("TEST FAILED: %s\n", what);
}

void selfTest(void) {
    uint8_t out[108], tail[8], k[16];
    uint32_t t;
    startHFCLK();
    for (uint32_t i = 0; i < sizeof(kCcm) / sizeof(kCcm[0]); i++) {
        const auto &v = kCcm[i];
        ccmEncrypt(v.key, v.nonce, v.aad, v.alen, v.pt, v.dlen, out);
        check("ccm encrypt", !memcmp(out, v.ct, v.dlen + 8));
        ccmS0Tail(v.key, v.nonce, tail);
        check("ccm token", !memcmp(tail, v.s0, 8));
        check("ccm decrypt", ccmDecrypt(v.key, v.nonce, v.aad, v.alen, out, v.dlen, out) && !memcmp(out, v.pt, v.dlen));
        memcpy(out, v.ct, v.dlen + 8);
        out[v.dlen] ^= 1;
        check("ccm forged", !ccmDecrypt(v.key, v.nonce, v.aad, v.alen, out, v.dlen, out));
    }
    t = micros();
    deriveKp(kCode, kMac, k);
    printf("test: pairing key %lu us\n", micros() - t);
    check("kp", !memcmp(k, kKp, 16));
    deriveKa(kKt, kAp, k);
    check("ka", !memcmp(k, kKa, 16));
    deriveKmac(kKa, k);
    check("kmac", !memcmp(k, kKmac, 16));
    memset(out, 0, sizeof(out));
    t = micros();
    for (int i = 0; i < 100; i++) ccmDecrypt(kKa, kCcm[0].nonce, kCcm[1].aad, 26, out, 91, out);
    printf("test: a full encrypted part %lu us\n", (micros() - t) / 100);
    aesKey(kKa);
    t = micros();
    for (int i = 0; i < 1000; i++) aesRun(k);
    printf("test: AES block %lu ns\n", micros() - t);

    check("flash", sfOn());
    printf("test: flash id %06lx, %lu KB\n", sfId(), sfSize() / 1024);
    uint8_t *b = (uint8_t *)malloc(4096), *c = (uint8_t *)malloc(4096);
    check("memory", b && c);
    if (b && c) {
        uint32_t x = micros() | 1;
        for (int i = 0; i < 4096; i++) x = x * 1664525 + 1013904223, b[i] = x >> 24;
        t = micros();
        bool wasClean = sfClean(SF_AUX, 4096);
        printf("test: clean check %lu us (%s)\n", micros() - t, wasClean ? "clean" : "used");
        t = micros();
        check("erase", sfErase(SF_AUX, 4096));
        printf("test: erase %lu us\n", micros() - t);
        check("erased", sfClean(SF_AUX, 4096));
        t = micros();
        for (int o = 0; o < 4096; o += 256) sfProgramStart(SF_AUX + o, b + o, 256), sfWait();
        printf("test: program 4 KB %lu us\n", micros() - t);
        t = micros();
        sfRead(SF_AUX, c, 4096);
        printf("test: read 4 KB %lu us\n", micros() - t);
        check("read back", !memcmp(b, c, 4096));
        check("compare", sfCompare(SF_AUX, b, 4096));
        sfErase(SF_AUX, 4096);
        check("small write", sfWrite(SF_AUX + 250, kCcm, 300) && sfCompare(SF_AUX + 250, kCcm, 300));
        sfOff();
        sfOn();
        check("after power-down", sfCompare(SF_AUX + 250, kCcm, 300));
        sfErase(SF_AUX, 4096);
    }
    free(b);
    free(c);
    uint8_t *h[24];
    int n = 0;
    while (n < 24 && (h[n] = (uint8_t *)malloc(1024))) n++;
    printf("test: %d KB of heap\n", n);
    while (n) free(h[--n]);
    printf("TESTS %s\n", mBad ? "FAILED" : "passed");
    delay(50);
}
#endif
