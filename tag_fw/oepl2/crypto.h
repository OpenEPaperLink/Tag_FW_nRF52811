#pragma once
// AES-128 and AES-128-CCM (RFC 3610, M = 8, L = 2, 13-byte nonce) on the nRF52's ECB peripheral (its CCM block only does BLE frames)
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define CCM_MIC_LEN 8
#define CCM_NONCE_LEN 13
void aesKey(const uint8_t *key);                         // for the aesRun() calls that follow
void aesRun(uint8_t *block);                             // one ECB encryption, in place
void aesBlock(const uint8_t *key, uint8_t *block);       // both
// out = ciphertext(dlen) | MIC(8); out may equal data
void ccmEncrypt(const uint8_t *key, const uint8_t *nonce, const uint8_t *aad, uint32_t alen, const uint8_t *data, uint32_t dlen, uint8_t *out);
// in = ciphertext(dlen) | MIC(8); out = plaintext, may equal in. False, and out zeroed, when the MIC is wrong
bool ccmDecrypt(const uint8_t *key, const uint8_t *nonce, const uint8_t *aad, uint32_t alen, const uint8_t *in, uint32_t dlen, uint8_t *out);
void ccmS0Tail(const uint8_t *key, const uint8_t *nonce, uint8_t *out8);  // S0[8..15]: the token of the AP's short ACK
#ifdef __cplusplus
}
#endif
