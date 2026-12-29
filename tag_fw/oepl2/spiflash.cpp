#include "spiflash.h"

#include <Arduino.h>

#include "../include/wdt.h"
#include "../hal/Newton_M3_nRF52811/HAL_Newton_M3.h"

uint32_t sfErases;
static uint32_t mSize, mId;
static bool mOn;

#define CS_LOW() (NRF_P0->OUTCLR = 1UL << FLASH_CS)
#define CS_HIGH() (NRF_P0->OUTSET = 1UL << FLASH_CS)

// both buffers in RAM
static void dma(const void *tx, uint32_t txLen, void *rx, uint32_t rxLen) {
    NRF_SPIM1->TXD.PTR = (uint32_t)tx;
    NRF_SPIM1->TXD.MAXCNT = txLen;
    NRF_SPIM1->RXD.PTR = (uint32_t)rx;
    NRF_SPIM1->RXD.MAXCNT = rxLen;
    NRF_SPIM1->EVENTS_END = 0;
    NRF_SPIM1->TASKS_START = 1;
    while (!NRF_SPIM1->EVENTS_END);
}

static void command(uint8_t c) {
    uint8_t b[1] = {c};
    CS_LOW();
    dma(b, 1, 0, 0);
    CS_HIGH();
}

static void address(uint8_t c, uint32_t addr) {
    uint8_t b[4] = {c, (uint8_t)(addr >> 16), (uint8_t)(addr >> 8), (uint8_t)addr};
    dma(b, 4, 0, 0);
}

static void identify(void) {
    uint8_t b[1] = {0x9F}, id[3];
    CS_LOW();
    dma(b, 1, 0, 0);
    dma(0, 0, id, 3);
    CS_HIGH();
    mId = id[0] << 16 | id[1] << 8 | id[2];
    mSize = id[0] != 0 && id[0] != 0xFF && id[2] >= 0x12 && id[2] <= 0x18 ? 1UL << id[2] : 0;
    if (mSize) return;
    // no usable size in the ID: the SFDP table has it, in bits
    uint8_t c[5] = {0x5A, 0, 0, 0, 0}, h[16];
    CS_LOW();
    dma(c, 5, 0, 0);
    dma(0, 0, h, 16);
    CS_HIGH();
    if (memcmp(h, "SFDP", 4)) return;
    uint32_t at = h[12] | h[13] << 8 | h[14] << 16, bits;
    c[1] = at >> 16;
    c[2] = (at + 4) >> 8;
    c[3] = at + 4;
    CS_LOW();
    dma(c, 5, 0, 0);
    dma(0, 0, &bits, 4);
    CS_HIGH();
    if (!(bits & 0x80000000) && bits < 0x08000000) mSize = (bits + 1) / 8;
}

bool sfOn(void) {
    if (mOn) return mSize != 0;
    CS_HIGH();
    pinMode(FLASH_CS, OUTPUT);
    pinMode(FLASH_CLK, OUTPUT);
    pinMode(FLASH_MOSI, OUTPUT);
    pinMode(FLASH_MISO, INPUT);
    NRF_SPIM1->PSEL.SCK = FLASH_CLK;
    NRF_SPIM1->PSEL.MOSI = FLASH_MOSI;
    NRF_SPIM1->PSEL.MISO = FLASH_MISO;
    NRF_SPIM1->FREQUENCY = SPIM_FREQUENCY_FREQUENCY_M8;
    NRF_SPIM1->CONFIG = 0;
    NRF_SPIM1->ORC = 0xFF;
    NRF_SPIM1->ENABLE = SPIM_ENABLE_ENABLE_Enabled;
    mOn = true;
    command(0xAB);
    delayMicroseconds(60);
    if (!mSize) {
        command(0xAB);
        delay(1);
        identify();
    }
    return mSize != 0;
}

void sfOff(void) {
    if (!mOn) return;
    sfWait();
    command(0xB9);
    NRF_SPIM1->ENABLE = SPIM_ENABLE_ENABLE_Disabled;
    // nothing drives the chip's output any more: keep the pin from floating
    digitalWrite(FLASH_MISO, HIGH);
    pinMode(FLASH_MISO, OUTPUT);
    mOn = false;
}

uint32_t sfSize(void) { return mSize; }
uint32_t sfId(void) { return mId; }

void sfRead(uint32_t addr, void *buf, uint32_t len) {
    uint8_t *p = (uint8_t *)buf;
    if (!len) return;
    CS_LOW();
    address(0x03, addr);
    while (len) {
        uint32_t n = len < 8192 ? len : 8192;
        dma(0, 0, p, n);
        p += n;
        len -= n;
    }
    CS_HIGH();
}

bool sfBusy(void) {
    uint8_t b[1] = {0x05}, s[1];
    CS_LOW();
    dma(b, 1, 0, 0);
    dma(0, 0, s, 1);
    CS_HIGH();
    return s[0] & 1;
}

bool sfWait(void) {
    uint32_t t = millis();
    while (sfBusy()) {
        if (millis() - t > 3000) {
            printf("flash: stays busy\n");
            return false;
        }
    }
    return true;
}

void sfEraseStart(uint32_t addr) {
    command(0x06);
    CS_LOW();
    address(0x20, addr);
    CS_HIGH();
    sfErases++;
}

void sfProgramStart(uint32_t addr, const void *buf, uint32_t len) {
    command(0x06);
    CS_LOW();
    address(0x02, addr);
    dma(buf, len, 0, 0);
    CS_HIGH();
}

bool sfClean(uint32_t addr, uint32_t len) {
    uint32_t b[32];
    while (len) {
        uint32_t n = len < sizeof(b) ? len : sizeof(b);
        memset(b, 0xFF, sizeof(b));
        sfRead(addr, b, n);
        for (uint32_t i = 0; i < 32; i++)
            if (b[i] != 0xFFFFFFFF) return false;
        addr += n;
        len -= n;
    }
    return true;
}

bool sfErase(uint32_t addr, uint32_t len) {
    for (uint32_t o = 0; o < len; o += SF_SECTOR) {
        wdt30s();
        if (sfClean(addr + o, SF_SECTOR)) continue;
        sfEraseStart(addr + o);
        if (!sfWait()) return false;
    }
    return true;
}

bool sfCompare(uint32_t addr, const void *buf, uint32_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    uint8_t b[64];
    while (len) {
        uint32_t n = len < sizeof(b) ? len : sizeof(b);
        sfRead(addr, b, n);
        if (memcmp(b, p, n)) return false;
        addr += n;
        p += n;
        len -= n;
    }
    return true;
}

bool sfWrite(uint32_t addr, const void *buf, uint32_t len) {
    const uint8_t *p = (const uint8_t *)buf;
    uint8_t b[64];  // DMA can't read the internal flash
    uint32_t a = addr;
    for (uint32_t o = 0; o < len;) {
        uint32_t n = SF_PAGE - (a & (SF_PAGE - 1));
        if (n > sizeof(b)) n = sizeof(b);
        if (n > len - o) n = len - o;
        memcpy(b, p + o, n);
        sfProgramStart(a, b, n);
        if (!sfWait()) return false;
        a += n;
        o += n;
    }
    return sfCompare(addr, buf, len);
}
