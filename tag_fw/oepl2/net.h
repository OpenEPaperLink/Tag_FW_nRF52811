#pragma once
// OEPL2 frames: building, sending, sealing and opening (PROTOCOL.md in the oepl2net project)
#include <stdbool.h>
#include <stdint.h>
#define OEPL2_PAN 0x4F32
enum {
    MSG_JOIN_REQ = 0x01, MSG_JOIN_WAIT = 0x02, MSG_DISCOVER = 0x03, MSG_PART_AUTH = 0x05, MSG_ACK = 0x06, MSG_BLOCK_WAIT = 0x07,
    MSG_JOIN_ACCEPT = 0x41, MSG_AP_HERE = 0x42, MSG_REPLY = 0x52, MSG_BLOCK_REQ = 0x53, MSG_PART = 0x54, MSG_ASSOC = 0x55,
    MSG_ASSOC_ACK = 0x56, MSG_CHECKIN = 0x57
};
#define KEYID_PAIR 1
#define KEYID_TAG 2

// A received frame, still in the radio's buffer: valid until the next netNext()
struct Frame {
    uint8_t type, len;    // body length: of secured frames only after netOpen()
    int8_t rssi;          // dBm
    uint8_t lqi, rawLen;  // without FCS
    uint8_t *raw, *src, *body;
};

extern uint8_t mSelfMac[8];  // air order (least significant byte first)
extern uint32_t netCtr;      // next message counter
extern uint32_t netRxForged;

void netRadioOn(uint8_t channel);
void netRadioOff(void);
bool netSendJoinReq(uint8_t hwType, uint16_t fw, uint16_t w, uint16_t h, uint8_t colors, uint8_t rejects, uint8_t flags,
                    const char *model);
uint32_t netSendDiscover(void);
// seals into the transmit buffer; returns the counter used
uint32_t netSeal(uint8_t type, const uint8_t *dst, const uint8_t *key, uint8_t keyId, const uint8_t *body, uint8_t len, uint8_t *ackToken);
bool netSendSealed(void);
bool netNext(struct Frame *f);                    // next frame for us, does not wait
bool netReceive(struct Frame *f, uint32_t t0, uint32_t ms);  // waits until ms after t0 (millis), asleep
bool netOpen(struct Frame *f, const uint8_t *key, uint8_t keyId);
void netFlush(void);

static inline uint16_t rd16(const uint8_t *p) { return p[0] | p[1] << 8; }
static inline uint32_t rd32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static inline void wr16(uint8_t *p, uint16_t v) { p[0] = v; p[1] = v >> 8; }
static inline void wr32(uint8_t *p, uint32_t v) { wr16(p, v); wr16(p + 2, v >> 16); }
