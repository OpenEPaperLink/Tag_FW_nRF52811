#pragma once
// Small records in the SPI flash that survive a power loss at any moment: appended to one 4 KB sector, moved to the other when it is full.
#include <stdbool.h>
#include <stdint.h>
enum { KV_KEY = 1, KV_CODE = 2, KV_SETTINGS = 3, KV_EPOCH = 4, KV_IMAGE = 5, KV_ICONS = 6, KV_SLOT0 = 8, KV_NAME = 16, KV_TYPES = 17 };
// (7 is KV_SETUP in setup.cpp; 8-15 the image slots. 0241-0244 had KV_NAME = 9: image slot 1's record)
#define KV_MAX 64
void kvInit(void);
int kvGet(uint8_t type, void *buf, uint32_t len);         // length stored, 0 when there is none
bool kvPut(uint8_t type, const void *buf, uint32_t len);  // len 0 deletes. Writes nothing when nothing changes

#define CODE_LEN 16  // 15 random letters and a check letter
struct KeyRec {
    uint8_t key[16];  // Kt
    uint8_t coord[8];
    uint8_t channel;
    uint8_t rsv;
    uint16_t interval;
};
struct SetRec {
    uint8_t mac[8];   // air order; all 00 or FF: not set
    uint8_t flags;
    uint8_t batt;     // the battery type (BATTERY, spec/06): 0 primary cells, 1 NiMH. Was reserved (0) before 0247
    uint8_t rsv[6];
};
#ifndef EPOCH_MAX
#define EPOCH_MAX 0xFFFF
#endif
uint16_t storeNextEpoch(void);  // counts up in flash, so message counters never repeat. 0: could not be stored, so do not send.
                                // Forgets the key and starts from 1 when it cannot count up
