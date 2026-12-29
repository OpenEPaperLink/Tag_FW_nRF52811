#include "radio.h"

#include <Arduino.h>

#include "../hal/Newton_M3_nRF52811/HAL_Newton_M3.h"
#include "net.h"

uint32_t radioRxCount, radioRxDropped, radioRxBad, radioAcks, radioCcaBusy;

static struct RxBuf mBuf[RX_BUFS] __attribute__((aligned(4)));
static struct RxBuf *mFree[RX_BUFS], *mQueue[RX_QUEUE];
static volatile uint8_t mFreeN, mHead, mTail;
static struct RxBuf *mCur, *mNext;  // being received; set up for after that
static bool mOn, mConfigured;
static uint8_t mAck[8] __attribute__((aligned(4))) = {5, 0x02, 0x00, 0};
static uint8_t mTx[128] __attribute__((aligned(4)));

#define SHORTS_RX (RADIO_SHORTS_READY_START_Msk | RADIO_SHORTS_END_START_Msk | RADIO_SHORTS_ADDRESS_RSSISTART_Msk)
#define SHORTS_TX (RADIO_SHORTS_READY_START_Msk | RADIO_SHORTS_PHYEND_DISABLE_Msk)
#define SHORTS_CCA_TX (RADIO_SHORTS_RXREADY_CCASTART_Msk | RADIO_SHORTS_CCAIDLE_TXEN_Msk | RADIO_SHORTS_CCABUSY_DISABLE_Msk | RADIO_SHORTS_TXREADY_START_Msk | RADIO_SHORTS_PHYEND_DISABLE_Msk)
#define ACK_TURNAROUND_US 192  // from the end of the frame to the start of its ACK
#define TX_RAMP_US 40

static uint32_t mRandom = 1;
void radioSeed(uint32_t s) { mRandom = s ? s : 1; }

static uint32_t random32(void) {  // for the waits only
    mRandom ^= mRandom << 13;
    mRandom ^= mRandom >> 17;
    return mRandom ^= mRandom << 5;
}

static void disable(void) {
    NRF_RADIO->SHORTS = 0;
    if (NRF_RADIO->STATE == RADIO_STATE_STATE_Disabled) return;
    NRF_RADIO->EVENTS_DISABLED = 0;
    NRF_RADIO->TASKS_DISABLE = 1;
    while (!NRF_RADIO->EVENTS_DISABLED);
}

// from the disabled state
static void startRx(void) {
    NRF_RADIO->SHORTS = SHORTS_RX;
    NRF_RADIO->PACKETPTR = (uint32_t)mCur;
    NRF_RADIO->EVENTS_READY = 0;
    NRF_RADIO->EVENTS_END = 0;
    NRF_RADIO->TASKS_RXEN = 1;
    while (!NRF_RADIO->EVENTS_READY);  // 40 us. Started now, so the pointer may be set for the next frame
    NRF_RADIO->PACKETPTR = (uint32_t)mNext;
}

static bool txDone(void) {
    uint32_t t = micros();
    while (!NRF_RADIO->EVENTS_DISABLED)
        if (micros() - t > 8000) {
            disable();
            return false;
        }
    return true;
}

static void sendAck(uint8_t seq) {
    disable();
    mAck[3] = seq;
    NRF_RADIO->SHORTS = SHORTS_TX;
    NRF_RADIO->PACKETPTR = (uint32_t)mAck;
    delayMicroseconds(ACK_TURNAROUND_US - TX_RAMP_US - 8);
    NRF_RADIO->EVENTS_DISABLED = 0;
    NRF_RADIO->TASKS_TXEN = 1;
    txDone();
    radioAcks++;
    startRx();
}

static bool forUs(const struct RxBuf *b) {
    const uint8_t *f = b->data;
    return b->len >= 21 + 1 + 2 && b->len <= 127 && (f[0] & ~0x20) == 0x41 && f[1] == 0xCC && rd16(f + 3) == OEPL2_PAN && !memcmp(f + 5, mSelfMac, 8);
}

extern "C" void RADIO_IRQHandler(void) {
    if (!NRF_RADIO->EVENTS_END) return;  // by now the short has started the receiver on the next buffer
    NRF_RADIO->EVENTS_END = 0;
    bool ok = NRF_RADIO->CRCSTATUS & 1;
    struct RxBuf *b = mCur;
    mCur = mNext;  // reception into it has started
    if (ok && forUs(b)) {
        if (mFreeN) {
            uint32_t lqi = b->data[b->len - 2] * 4;  // the radio puts it where the FCS was
            b->rssi = -(int8_t)NRF_RADIO->RSSISAMPLE;
            b->lqi = lqi > 255 ? 255 : lqi;
            mQueue[mHead % RX_QUEUE] = b;
            mHead++;
            mNext = mFree[--mFreeN];
            NRF_RADIO->PACKETPTR = (uint32_t)mNext;
            radioRxCount++;
            if (b->data[0] & 0x20) sendAck(b->data[2]);
            (void)NRF_RADIO->EVENTS_END;
            return;
        }
        radioRxDropped++;
    }
    if (!ok) radioRxBad++;
    mNext = b;
    NRF_RADIO->PACKETPTR = (uint32_t)mNext;
    (void)NRF_RADIO->EVENTS_END;
}

static void resetBufs(void) {
    mHead = mTail = mFreeN = 0;
    mCur = &mBuf[0];
    mNext = &mBuf[1];
    for (int i = 2; i < RX_BUFS; i++) mFree[mFreeN++] = &mBuf[i];
}

static void configure(void) {
    NRF_RADIO->POWER = 0;
    (void)NRF_RADIO->POWER;
    NRF_RADIO->POWER = 1;
    NRF_RADIO->MODE = RADIO_MODE_MODE_Ieee802154_250Kbit << RADIO_MODE_MODE_Pos;
    NRF_RADIO->CRCCNF = (RADIO_CRCCNF_SKIPADDR_Ieee802154 << RADIO_CRCCNF_SKIPADDR_Pos) | (RADIO_CRCCNF_LEN_Two << RADIO_CRCCNF_LEN_Pos);
    NRF_RADIO->CRCPOLY = 0x11021;
    NRF_RADIO->CRCINIT = 0;
    NRF_RADIO->SFD = 0xA7 << RADIO_SFD_SFD_Pos;
    NRF_RADIO->PCNF0 = (8 << RADIO_PCNF0_LFLEN_Pos) | (RADIO_PCNF0_PLEN_32bitZero << RADIO_PCNF0_PLEN_Pos) | RADIO_PCNF0_CRCINC_Msk;
    NRF_RADIO->PCNF1 = 127 << RADIO_PCNF1_MAXLEN_Pos;
    NRF_RADIO->MODECNF0 = (RADIO_MODECNF0_DTX_Center << RADIO_MODECNF0_DTX_Pos) | (RADIO_MODECNF0_RU_Fast << RADIO_MODECNF0_RU_Pos);
    NRF_RADIO->TXPOWER = RADIO_TXPOWER_TXPOWER_Pos4dBm << RADIO_TXPOWER_TXPOWER_Pos;
    NRF_RADIO->CCACTRL = (RADIO_CCACTRL_CCAMODE_EdMode << RADIO_CCACTRL_CCAMODE_Pos) | (20 << RADIO_CCACTRL_CCAEDTHRES_Pos);  // about -72 dBm
    mConfigured = true;
}

void radioOn(uint8_t channel) {
    NVIC_DisableIRQ(RADIO_IRQn);
    startHFCLK();
    if (!mConfigured) configure();
    disable();
    resetBufs();
    NRF_RADIO->FREQUENCY = 5 * (channel - 10);
    NRF_RADIO->INTENCLR = 0xFFFFFFFF;
    NRF_RADIO->INTENSET = RADIO_INTENSET_END_Msk;
    startRx();
    mOn = true;
    NVIC_SetPriority(RADIO_IRQn, 1);
    NVIC_ClearPendingIRQ(RADIO_IRQn);
    NVIC_EnableIRQ(RADIO_IRQn);
}

void radioOff(void) {
    if (!mOn) return;
    NVIC_DisableIRQ(RADIO_IRQn);
    disable();
    mOn = false;
    NRF_CLOCK->TASKS_HFCLKSTOP = 1;
}

// called by the HAL before sleeping
bool radioRxEnable(bool on) {
    if (!on) radioOff();
    return true;
}

bool radioSend(const uint8_t *f, uint8_t len) {
    bool ok = false;
    if (!mOn) return false;
    mTx[0] = len + 2;
    memcpy(mTx + 1, f, len);
    NVIC_DisableIRQ(RADIO_IRQn);
    for (int i = 0; i < 8 && !ok; i++) {
        disable();
        NRF_RADIO->SHORTS = SHORTS_CCA_TX;
        NRF_RADIO->PACKETPTR = (uint32_t)mTx;
        NRF_RADIO->EVENTS_CCABUSY = 0;
        NRF_RADIO->EVENTS_DISABLED = 0;
        NRF_RADIO->TASKS_RXEN = 1;
        if (!txDone()) continue;
        ok = !NRF_RADIO->EVENTS_CCABUSY;
        if (!ok) {
            radioCcaBusy++;
            delayMicroseconds(320 + (random32() & 7) * 160);
        }
    }
    disable();
    startRx();
    NVIC_ClearPendingIRQ(RADIO_IRQn);
    NVIC_EnableIRQ(RADIO_IRQn);
    return ok;
}

struct RxBuf *radioGet(void) {
    if (mTail == mHead) return 0;
    struct RxBuf *b = mQueue[mTail % RX_QUEUE];
    mTail++;
    return b;
}

void radioGive(struct RxBuf *b) {
    if (!mOn) return;  // (all buffers are free after the next radioOn())
    NVIC_DisableIRQ(RADIO_IRQn);
    mFree[mFreeN++] = b;
    NVIC_EnableIRQ(RADIO_IRQn);
}

void radioFlush(void) {
    struct RxBuf *b;
    while ((b = radioGet())) radioGive(b);
}
