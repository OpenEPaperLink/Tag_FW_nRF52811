// The NFC chip, on bit-banged I2C: an NXP NTAG I2C 1k at 0x55 (NFC Forum type 2) or a 3ALogics TNB132M at 0x30 (type 3, a
// phone calls it FeliCa). It works without supply: the tag only switches it on to read or write it. Its field detect output
// wakes the tag (board.cpp).
// How to open the TNB132M's memory was found by Jonas Niesner (OpenDisplay/Firmware_Silabs), by way of Tag_FW_EFR32xG22.
#include <Arduino.h>

#include "../hal/Newton_M3_nRF52811/HAL_Newton_M3.h"
#include "../include/wdt.h"
#include "app.h"
#include "board.h"
#include "spiflash.h"

#define ADDR 0x55
#define USER_BLOCKS 55  // blocks 1..0x37 of 16 bytes; 0x38 is half lock bytes
#define CC_1K 0x6D      // capability container: NDEF area / 8

#define T3_ADDR 0x30    // registers; the memory is at 0x40 to 0x43, 256 bytes each
#define T3_MEM 0x40
#define T3_BLOCKS 51    // blocks 1..51 of 16 bytes. The chip says 60, but Solum keeps data (the MAC, among others) from 0x340

// ---- I2C, open drain with pull-ups ------------------------------------------------------------------------------
#define LOW_(pin) (NRF_P0->DIRSET = 1UL << (pin))
#define HIGH_(pin) (NRF_P0->DIRCLR = 1UL << (pin))
#define IS(pin) (NRF_P0->IN >> (pin) & 1)

static void half(void) { delayMicroseconds(4); }

static void sclHigh(void) {
    HIGH_(NFC_I2C_SCL);
    for (int i = 0; i < 500 && !IS(NFC_I2C_SCL); i++) delayMicroseconds(1);  // the chip may hold it
    half();
}

static void i2cStart(void) {
    HIGH_(NFC_I2C_SDA);
    half();
    sclHigh();
    LOW_(NFC_I2C_SDA);
    half();
    LOW_(NFC_I2C_SCL);
}

static void i2cStop(void) {
    LOW_(NFC_I2C_SDA);
    half();
    sclHigh();
    HIGH_(NFC_I2C_SDA);
    half();
}

static bool i2cBit(bool out) {
    if (out) HIGH_(NFC_I2C_SDA);
    else LOW_(NFC_I2C_SDA);
    half();
    sclHigh();
    bool in = IS(NFC_I2C_SDA);
    LOW_(NFC_I2C_SCL);
    return in;
}

static bool put(uint8_t b) {
    for (int i = 7; i >= 0; i--) i2cBit(b >> i & 1);
    return !i2cBit(1);
}

static uint8_t get(bool more) {
    uint8_t b = 0;
    for (int i = 0; i < 8; i++) b = b << 1 | i2cBit(1);
    i2cBit(!more);
    return b;
}

static bool i2cWrite(uint8_t addr, const uint8_t *d, uint32_t n) {
    i2cStart();
    bool ok = put(addr << 1);
    while (ok && n--) ok = put(*d++);
    i2cStop();
    return ok;
}

static bool i2cRead(uint8_t addr, uint8_t *d, uint32_t n) {
    i2cStart();
    bool ok = put(addr << 1 | 1);
    while (ok && n--) *d++ = get(n);
    i2cStop();
    return ok;
}

static void i2cOn(void) {
    digitalWrite(NFC_POWER, HIGH);
    pinMode(NFC_POWER, OUTPUT);
    NRF_P0->OUTCLR = 1UL << NFC_I2C_SDA | 1UL << NFC_I2C_SCL;
    pinMode(NFC_I2C_SDA, INPUT_PULLUP);
    pinMode(NFC_I2C_SCL, INPUT_PULLUP);
    NRF_P0->OUTCLR = 1UL << NFC_I2C_SDA | 1UL << NFC_I2C_SCL;
    delay(5);
}

static void i2cOff(void) {
    pinMode(NFC_I2C_SDA, INPUT);
    pinMode(NFC_I2C_SCL, INPUT);
    pinMode(NFC_POWER, INPUT_PULLDOWN);
    delay(1);
    if (boardWoken() == WAKE_GPIO) printf("(button ignored)\n");  // the chip's field pin may have moved because of this
}

// ---- the chip ---------------------------------------------------------------------------------------------------
static uint8_t nfcBlock0[16];

static bool readBlock(uint8_t b, uint8_t *d) { return i2cWrite(ADDR, &b, 1) && i2cRead(ADDR, d, 16); }

// The chip acknowledges its address while it is still writing its EEPROM, so an answer does not mean it is done.
// Losing the supply halfway wipes the block: in block 0 that is the I2C address. So always wait it out, also after an error.
static bool writeBlock(uint8_t b, const uint8_t *d) {
    uint8_t t[17];
    t[0] = b;
    memcpy(t + 1, d, 16);
    bool ok = i2cWrite(ADDR, t, 17);
    delay(10);
    return ok;
}

// ---- TNB132M ----------------------------------------------------------------------------------------------------
static bool t3Get(uint8_t dev, uint8_t at, uint8_t *d) {
    i2cStart();
    bool ok = put(dev << 1) && put(at);
    if (ok) {
        i2cStart();
        ok = put(dev << 1 | 1);
    }
    for (int i = 0; ok && i < 16; i++) d[i] = get(i < 15);
    i2cStop();
    return ok;
}

static bool t3Read(uint32_t block, uint8_t *d) { return t3Get(T3_MEM + (block >> 4), block << 4, d); }

static uint8_t t3Write(uint32_t block, const uint8_t *d) {  // and reads it back
    uint8_t t[17];
    t[0] = block << 4;
    memcpy(t + 1, d, 16);
    bool ok = i2cWrite(T3_MEM + (block >> 4), t, 17);
    delay(10);
    if (!ok || !t3Read(block, t)) return NFC_IO;
    return memcmp(t, d, 16) ? NFC_VERIFY : NFC_OK;
}

static bool t3Open(void) {  // I2C sees only FF in the memory until this; it lasts until the supply goes
    static const uint8_t cmd[2] = {0x21, 0x04};
    bool ok = i2cWrite(T3_ADDR, cmd, 2);
    delay(20);
    return ok;
}

static bool t3Present(void) {
    uint8_t d[16];
    return t3Get(T3_ADDR, 0x00, d) && d[0] == 0x02 && d[1] == 0xFE       // serial number of a type 3 tag
        && t3Get(T3_ADDR, 0x10, d) && d[0] == 0x12 && d[1] == 0xFC;      // NDEF system code
}

static void t3Sum(uint8_t *ai) {
    uint16_t sum = 0;
    for (int i = 0; i < 14; i++) sum += ai[i];
    ai[14] = sum >> 8;
    ai[15] = sum;
}

static void nfcGet(const uint8_t *buf, uint32_t flash, uint32_t at, uint8_t *d, uint32_t n) {
    if (buf) memcpy(d, buf + at, n);
    else sfRead(flash + at, d, n);
}

// Block 0 (attribute information) has the length of the message, the blocks after it the message itself. While the message
// is being changed block 0 says "write in progress", so a phone does not read half of it.
static uint8_t t3Message(const uint8_t *buf, uint32_t flash, uint32_t len) {
    uint8_t old[16], ai[16], d[16], c[16], st, written = 0;
    if (len > T3_BLOCKS * 16) return NFC_TOO_BIG;
    if (!t3Open() || !t3Read(0, old)) return NFC_IO;
    memcpy(ai, old, 16);
    t3Sum(ai);
    if (old[0] >> 4 != 1 || memcmp(ai, old, 16)) {  // not valid: the values the chip comes with. Phones can only read
        static const uint8_t blank[16] = {0x10, 2, 1, 0, 60};
        memcpy(ai, blank, 16);
    }
    ai[9] = 0x0F;
    ai[11] = 0;
    ai[12] = len >> 8;
    ai[13] = len;
    t3Sum(ai);
    for (uint32_t at = 0; at < len; at += 16) {
        memset(d, 0, 16);
        nfcGet(buf, flash, at, d, len - at < 16 ? len - at : 16);
        wdt30s();
        if (t3Read(1 + at / 16, c) && !memcmp(c, d, 16)) continue;
        if (!written++ && (st = t3Write(0, ai))) return st;
        if ((st = t3Write(1 + at / 16, d))) return st;
    }
    ai[9] = 0;
    t3Sum(ai);
    st = written || memcmp(ai, old, 16) ? t3Write(0, ai) : (uint8_t)NFC_OK;
    printf("nfc: message of %lu bytes, %d blocks written, status %d\n", len, written, st);
    return st;
}

// The content comes as an NDEF area, as a type 2 tag has it: 03, length, message, FE
static uint8_t t3Area(const uint8_t *buf, uint32_t flash, uint32_t len) {
    uint8_t h[4] = {0};
    nfcGet(buf, flash, 0, h, len < 4 ? len : 4);
    uint32_t skip = h[1] == 0xFF ? 4 : 2, n = h[1] == 0xFF ? h[2] << 8 | h[3] : h[1];
    if (h[0] != 0x03 || skip + n > len) return NFC_XFER;
    i2cOn();
    uint8_t st = t3Message(buf ? buf + skip : 0, flash + skip, n);
    i2cOff();
    if (st) printf("nfc: status %d\n", st);
    return st;
}

// ---- both -------------------------------------------------------------------------------------------------------
void nfcDetect(void) {
    S.nfcAddr = 0;
    if (!tag.hasNFC) return;
    i2cOn();
    if (readBlock(0, nfcBlock0) && nfcBlock0[0] == 0x04) S.nfcAddr = ADDR;  // 04: NXP
    else if (t3Present()) S.nfcAddr = T3_ADDR;
    else {
        printf("nfc: unknown chip;");
        for (uint8_t a = 8; a < 0x78; a++)
            if (i2cWrite(a, 0, 0)) printf(" something at %02x", a);
        printf("\n");
    }
    i2cOff();
}

uint8_t nfcReadId(uint8_t *b) {
    if (S.nfcAddr != ADDR) return 0;
    i2cOn();
    readBlock(0, b);
    i2cOff();
    return 16;
}

// `len` bytes from buf, or from flash when buf is 0. Writes only the blocks that change: saves the chip's EEPROM
uint8_t nfcWrite(const uint8_t *buf, uint32_t flash, uint32_t len) {
    uint8_t d[16], c[16], st = NFC_OK, written = 0;
    uint32_t n = (len + 15) / 16;
    if (!S.nfcAddr) return NFC_NO_CHIP;
    if (S.nfcAddr == T3_ADDR) return t3Area(buf, flash, len);
    if (!len || n > USER_BLOCKS) return NFC_TOO_BIG;
    i2cOn();
    if (!readBlock(0, d)) st = NFC_IO;
    if (!st && d[12] != 0xE1) {  // no capability container. An existing one stays: block 0 is risky to write
        d[0] = ADDR << 1;        // writing this byte sets the I2C address: keep it
        d[12] = 0xE1;
        d[13] = 0x10;
        d[14] = CC_1K;
        d[15] = 0;
        if (!writeBlock(0, d) || !readBlock(0, nfcBlock0) || nfcBlock0[12] != 0xE1) st = NFC_IO;
    }
    for (uint32_t i = 0; i < n && !st; i++) {
        uint32_t k = len - i * 16 < 16 ? len - i * 16 : 16;
        memset(d, 0, 16);
        if (buf) memcpy(d, buf + i * 16, k);
        else sfRead(flash + i * 16, d, k);
        wdt30s();
        if (readBlock(1 + i, c) && !memcmp(c, d, 16)) continue;
        written++;
        if (!writeBlock(1 + i, d) || !readBlock(1 + i, c)) st = NFC_IO;
        else if (memcmp(c, d, 16)) st = NFC_VERIFY;
    }
    i2cOff();
    printf("nfc: %lu bytes, %d blocks written, status %d\n", len, written, st);
    return st;
}

// one text record; a phone shows it when held against the tag
uint8_t nfcWriteText(const char *s) {
    uint8_t b[96];
    uint32_t n = strlen(s);
    if (n > 80) return NFC_TOO_BIG;
    b[0] = 0x03;  // NDEF message
    b[1] = 7 + n;
    b[2] = 0xD1;  // one short record, well-known type
    b[3] = 1;
    b[4] = 3 + n;
    b[5] = 'T';
    b[6] = 2;
    b[7] = 'e';
    b[8] = 'n';
    memcpy(b + 9, s, n);
    b[9 + n] = 0xFE;
    return nfcWrite(b, 0, 10 + n);
}
