#include "crypto.h"

#include <string.h>

#include "nrf.h"

static struct {
    uint32_t key[4], in[4], out[4];
} mEcb;

void aesKey(const uint8_t *key) {
    memcpy(mEcb.key, key, 16);
    NRF_ECB->ECBDATAPTR = (uint32_t)&mEcb;
}

void aesRun(uint8_t *block) {
    memcpy(mEcb.in, block, 16);
    do {
        NRF_ECB->EVENTS_ENDECB = 0;
        NRF_ECB->EVENTS_ERRORECB = 0;
        NRF_ECB->TASKS_STARTECB = 1;
        while (!NRF_ECB->EVENTS_ENDECB && !NRF_ECB->EVENTS_ERRORECB);
    } while (!NRF_ECB->EVENTS_ENDECB);
    memcpy(block, mEcb.out, 16);
}

void aesBlock(const uint8_t *key, uint8_t *block) {
    aesKey(key);
    aesRun(block);
}

static void xorIn(uint8_t *x, const uint8_t *d, uint32_t n) {
    while (n--) *x++ ^= *d++;
}

static void counterBlock(uint8_t *a, const uint8_t *nonce, uint16_t i) {
    a[0] = 1;
    memcpy(a + 1, nonce, CCM_NONCE_LEN);
    a[14] = i >> 8;
    a[15] = i;
}

// the CBC-MAC so far: B0 and the associated data (alen < 0xFF00)
static void macStart(uint8_t *x, const uint8_t *nonce, const uint8_t *aad, uint32_t alen, uint32_t dlen) {
    x[0] = (alen ? 0x40 : 0) | ((CCM_MIC_LEN - 2) / 2) << 3 | 1;
    memcpy(x + 1, nonce, CCM_NONCE_LEN);
    x[14] = dlen >> 8;
    x[15] = dlen;
    aesRun(x);
    if (!alen) return;
    x[0] ^= alen >> 8;
    x[1] ^= alen;
    for (uint32_t at = 2; alen; at = 0) {
        uint32_t n = alen < 16 - at ? alen : 16 - at;
        xorIn(x + at, aad, n);
        aesRun(x);
        aad += n;
        alen -= n;
    }
}

void ccmEncrypt(const uint8_t *key, const uint8_t *nonce, const uint8_t *aad, uint32_t alen, const uint8_t *data, uint32_t dlen, uint8_t *out) {
    uint8_t x[16], s[16];
    aesKey(key);
    macStart(x, nonce, aad, alen, dlen);
    for (uint32_t o = 0, i = 1; o < dlen; o += 16, i++) {
        uint32_t n = dlen - o < 16 ? dlen - o : 16;
        xorIn(x, data + o, n);
        aesRun(x);
        counterBlock(s, nonce, i);
        aesRun(s);
        for (uint32_t k = 0; k < n; k++) out[o + k] = data[o + k] ^ s[k];
    }
    counterBlock(s, nonce, 0);
    aesRun(s);
    for (uint32_t k = 0; k < CCM_MIC_LEN; k++) out[dlen + k] = x[k] ^ s[k];
}

bool ccmDecrypt(const uint8_t *key, const uint8_t *nonce, const uint8_t *aad, uint32_t alen, const uint8_t *in, uint32_t dlen, uint8_t *out) {
    uint8_t x[16], s[16], mic[CCM_MIC_LEN], diff = 0;
    memcpy(mic, in + dlen, CCM_MIC_LEN);
    aesKey(key);
    macStart(x, nonce, aad, alen, dlen);
    for (uint32_t o = 0, i = 1; o < dlen; o += 16, i++) {
        uint32_t n = dlen - o < 16 ? dlen - o : 16;
        counterBlock(s, nonce, i);
        aesRun(s);
        for (uint32_t k = 0; k < n; k++) out[o + k] = in[o + k] ^ s[k];
        xorIn(x, out + o, n);
        aesRun(x);
    }
    counterBlock(s, nonce, 0);
    aesRun(s);
    for (uint32_t k = 0; k < CCM_MIC_LEN; k++) diff |= mic[k] ^ x[k] ^ s[k];
    if (diff) memset(out, 0, dlen);
    return !diff;
}

void ccmS0Tail(const uint8_t *key, const uint8_t *nonce, uint8_t *out8) {
    uint8_t s[16];
    counterBlock(s, nonce, 0);
    aesBlock(key, s);
    memcpy(out8, s + 8, 8);
}
