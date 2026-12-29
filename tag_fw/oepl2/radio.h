#pragma once
// 802.15.4 radio. Reception never pauses between frames: while one comes in, the buffer for the next is already set.
#include <stdbool.h>
#include <stdint.h>
struct RxBuf {
    uint8_t len;         // with FCS
    uint8_t data[127];
    int8_t rssi;         // dBm
    uint8_t lqi;
    uint8_t rsv[2];
};
#define RX_BUFS 10
#define RX_QUEUE 16  // a power of two, at least RX_BUFS
extern uint32_t radioRxCount, radioRxDropped, radioRxBad, radioAcks, radioCcaBusy;
void radioOn(uint8_t channel);            // and receive
void radioOff(void);
void radioSeed(uint32_t s);               // for the random waits
bool radioSend(const uint8_t *f, uint8_t len);  // len without FCS; checks for a free channel first
struct RxBuf *radioGet(void);             // the oldest received frame for us, or 0. To be given back
void radioGive(struct RxBuf *b);
void radioFlush(void);
