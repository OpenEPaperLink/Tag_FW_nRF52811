#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define CODE_DATA 15                                                      // random letters of the pairing code
void deriveKp(const char *code, const uint8_t *mac, uint8_t *kp);         // pairing key from the code
void deriveKa(const uint8_t *kt, const uint8_t *ap, uint8_t *ka);         // key with one AP
void deriveKmac(const uint8_t *ka, uint8_t *kmac);                        // block MACs of authenticated-only transfers
#ifdef __cplusplus
}
#endif
