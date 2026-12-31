#include "net.h"

#include <Arduino.h>

#include "../hal/Newton_M3_nRF52811/HAL_Newton_M3.h"
#include "app.h"
#include "crypto.h"
#include "radio.h"
#include "store.h"

#define HDR 21       // MAC header of a frame with two long addresses
#define SEC_HDR 26   // + type + counter: what the MIC covers besides the body

uint8_t mSelfMac[8];
uint32_t netCtr, netRxForged;
static uint8_t mTx[127], mTxLen, mSeq;
static struct RxBuf *mHeld;

void netFlush(void) {
    if (mHeld) radioGive(mHeld);
    mHeld = 0;
    radioFlush();
}

void netRadioOn(uint8_t channel) {
    mHeld = 0;
    radioOn(channel);
}

void netRadioOff(void) {
    mHeld = 0;
    radioOff();
}

static uint8_t header(const uint8_t *dst) {
    uint8_t *p = mTx;
    p[0] = 0x41;
    p[1] = dst ? 0xCC : 0xC8;
    p[2] = ++mSeq;
    wr16(p + 3, OEPL2_PAN);
    if (dst) memcpy(p + 5, dst, 8);
    else wr16(p + 5, 0xFFFF);
    p += dst ? 13 : 7;
    memcpy(p, mSelfMac, 8);
    return p + 8 - mTx;
}

#ifndef EPOCH_LEN
#define EPOCH_LEN 0x10000  // messages (a power of 2)
#endif
static uint32_t nextCtr(void) {
    uint32_t c = netCtr++;
    if (!(netCtr & (EPOCH_LEN - 1))) {
        uint16_t e = storeNextEpoch();
        printf("epoch %d\n", e);
        if (e != (c >> 16) + 1) reboot();  // not stored, or the key is gone: start() deals with it
        netCtr = (uint32_t)e << 16;
    }
    return c;
}

bool netSendJoinReq(uint8_t hwType, uint16_t fw, uint16_t w, uint16_t h, uint8_t colors, uint8_t rejects, uint8_t flags,
                    const char *model) {
    uint8_t n = header(0), *p = mTx + n;
    p[0] = MSG_JOIN_REQ;
    p[1] = 2;  // protocol version
    p[2] = hwType;
    wr16(p + 3, fw);
    wr16(p + 5, w);
    wr16(p + 7, h);
    p[9] = colors;
    p[10] = 1 | flags;  // bit 0: a rejects byte follows; bit 1 SETUP (spec/14); bit 2 MODEL: the label's model code follows
    p[11] = rejects;
    uint8_t len = 12;
    if (model && model[0]) {  // a hardware fact, sent in the clear while the tag looks for a coordinator (spec/14)
        p[10] |= 0x04;
        for (int i = 0; i < 10; i++) p[len++] = model[i];
    }
    return radioSend(mTx, n + len);
}

uint32_t netSendDiscover(void) {
    uint8_t n = header(0), *p = mTx + n;
    uint32_t c = nextCtr();
    p[0] = MSG_DISCOVER;
    wr32(p + 1, c);
    p[5] = 0;
    radioSend(mTx, n + 6);
    return c;
}

static void makeNonce(uint8_t *n, const uint8_t *src, uint32_t ctr, uint8_t keyId) {
    memcpy(n, src, 8);
    wr32(n + 8, ctr);
    n[12] = keyId;
}

uint32_t netSeal(uint8_t type, const uint8_t *dst, const uint8_t *key, uint8_t keyId, const uint8_t *body, uint8_t len, uint8_t *ackToken) {
    uint8_t nonce[13], n = header(dst);
    uint32_t c = nextCtr();
    mTx[n] = type;
    wr32(mTx + n + 1, c);
    makeNonce(nonce, mSelfMac, c, keyId);
    ccmEncrypt(key, nonce, mTx, n + 5, body, len, mTx + n + 5);
    mTxLen = n + 5 + len + CCM_MIC_LEN;
    if (ackToken) ccmS0Tail(key, nonce, ackToken);
    return c;
}

bool netSendSealed(void) { return radioSend(mTx, mTxLen); }

bool netNext(struct Frame *f) {
    if (mHeld) radioGive(mHeld);
    mHeld = radioGet();
    if (!mHeld) return false;
    f->raw = mHeld->data;
    f->rawLen = mHeld->len - 2;
    f->rssi = mHeld->rssi;
    f->lqi = mHeld->lqi;
    f->src = f->raw + 13;
    f->type = f->raw[HDR];
    f->len = 0;
    f->body = f->raw + SEC_HDR;
    if (f->type < 0x40) {
        f->body = f->raw + HDR + 1;
        f->len = f->rawLen - HDR - 1;
    }
    return true;
}

bool netReceive(struct Frame *f, uint32_t t0, uint32_t ms) {
    while (1) {
        if (netNext(f)) return true;
        uint32_t gone = millis() - t0;
        if (gone >= ms) return false;
        initRTC0(ms - gone);
        __WFE();  // the radio's interrupt or the timer
    }
}

bool netOpen(struct Frame *f, const uint8_t *key, uint8_t keyId) {
    uint8_t nonce[13];
    if (f->rawLen < SEC_HDR + CCM_MIC_LEN) return false;
    f->len = f->rawLen - SEC_HDR - CCM_MIC_LEN;
    makeNonce(nonce, f->src, rd32(f->raw + HDR + 1), keyId);
    if (ccmDecrypt(key, nonce, f->raw, SEC_HDR, f->body, f->len, f->body)) return true;
    f->len = 0;
    netRxForged++;
    return false;
}
