#include "nfc.h"

#include <Arduino.h>
#include <SoftWire.h>
#include <stdio.h>
#include <string.h>

#include "HAL_Newton_M3.h"
#include "powermgt.h"
#include "wdt.h"
#include "../../../shared/oepl-definitions.h"

// 7-bit I2C addresses, each one a window into the chip
#define TNB_CONTROL 0x30
#define TNB_DATA 0x40
#define TNB_CACHE 0x43
#define TNB_ATTR 0x48

#define TNB_BLOCK 16
#define TNB_DATA_START 0x10  // the first NDEF block; the block with the attributes comes before it
#define TNB_MAX_NDEF 240     // the offset is a single byte, so 15 blocks can be reached

#define TNB_POWERUP_MS 40
#define TNB_WRITE_MS 10
#define TNB_ATTEMPTS 3
#define TNB_RETRY_MS 100

// The attribute information block of a Type 3 tag
#define ATTR_VERSION 0
#define ATTR_NMAXB 3   // 2 bytes, number of blocks available for NDEF data
#define ATTR_WRITEF 9  // 0x0F while a phone is writing
#define ATTR_RW 10     // 0x00: read-only for phones, 0x01: writable
#define ATTR_LEN 11    // 3 bytes
#define ATTR_SUM 14    // 2 bytes, sum of the bytes before

extern SoftWire sw;

void nfcBusEnable(bool enable) {
    if (enable) {
        pinMode(NFC_POWER, OUTPUT);
        digitalWrite(NFC_POWER, HIGH);
        sw.setDelay_us(5);  // below 100 kHz
        sw.setTimeout_ms(50);  // a stuck bus gives an error instead of a hang
        sw.enablePullups(true);
        sw.begin();
        delay(TNB_POWERUP_MS);
    } else {
        sw.end();
        digitalWrite(NFC_POWER, LOW);
        pinMode(NFC_POWER, INPUT_PULLDOWN);
    }
}

static bool tnbWrite(uint8_t addr, uint8_t reg, const uint8_t *data, uint8_t len) {
    bool ok = sw.startWrite(addr) == SoftWire::ack && sw.llWrite(reg) == SoftWire::ack;
    for (uint8_t c = 0; ok && c < len; c++) ok = sw.llWrite(data[c]) == SoftWire::ack;
    return (sw.stop() == SoftWire::ack) && ok;
}

static bool tnbRead(uint8_t addr, uint8_t reg, uint8_t *data, uint8_t len) {
    bool ok = sw.startWrite(addr) == SoftWire::ack && sw.llWrite(reg) == SoftWire::ack && sw.repeatedStartRead(addr) == SoftWire::ack;
    for (uint8_t c = 0; ok && c < len; c++) ok = sw.llRead(data[c], c < len - 1) == SoftWire::ack;
    return (sw.stop() == SoftWire::ack) && ok;
}

// Opens the memory for I2C. The answers don't matter, a missing chip shows when the attributes are read
static void tnbOpen() {
    uint8_t buf[TNB_BLOCK];
    const uint8_t open = 0x04;
    tnbWrite(TNB_CONTROL, 0x21, &open, 1);
    tnbRead(TNB_CONTROL, 0x25, buf, 1);
    delay(20);
    tnbRead(TNB_CACHE, 0x30, buf, TNB_BLOCK);
    delay(2);
}

static uint16_t attrSum(const uint8_t *attr) {
    uint16_t sum = 0;
    for (uint8_t c = 0; c < ATTR_SUM; c++) sum += attr[c];
    return sum;
}

static bool attrValid(const uint8_t *attr) {
    return (attr[ATTR_VERSION] & 0xF0) == 0x10 && attrSum(attr) == ((attr[ATTR_SUM] << 8) | attr[ATTR_SUM + 1]);
}

// Reads one block of NDEF data. The attributes have to be read before each one
static bool tnbReadData(uint8_t block, uint8_t *buf) {
    uint8_t attr[TNB_BLOCK];
    if (!tnbRead(TNB_ATTR, 0, attr, TNB_BLOCK)) return false;
    delay(1);
    return tnbRead(TNB_DATA, TNB_DATA_START + block * TNB_BLOCK, buf, TNB_BLOCK);
}

// An NDEF message: an optional record header, followed by the data from the AP
struct ndefMessage {
    uint8_t header[5];
    uint8_t headerLen;
    const uint8_t *body;
    uint16_t bodyLen;
    uint16_t size() const { return headerLen + bodyLen; }
    uint8_t at(uint16_t i) const {
        if (i < headerLen) return header[i];
        i -= headerLen;
        return i < bodyLen ? body[i] : 0;
    }
};

static bool buildMessage(ndefMessage &msg, uint8_t dataType, const uint8_t *data, uint16_t len) {
    msg.headerLen = 0;
    if (len >= 2 && data[0] == 0x03) {
        // made for a Type 2 tag: 03, length, message, FE. A Type 3 tag holds just the message
        uint16_t start = 2;
        uint16_t size = data[1];
        if (size == 0xFF) {
            if (len < 4) return false;
            size = (data[2] << 8) | data[3];
            start = 4;
        }
        if (size > len - start) return false;
        msg.body = data + start;
        msg.bodyLen = size;
    } else if (dataType == DATATYPE_NFC_URL_DIRECT) {
        msg.body = data;
        msg.bodyLen = strnlen((const char *)data, len);
        if (msg.bodyLen == 0 || msg.bodyLen > TNB_MAX_NDEF - sizeof(msg.header)) return false;
        msg.header[0] = 0xD1;  // the only record, short, well-known type
        msg.header[1] = 1;     // length of the type
        msg.header[2] = msg.bodyLen + 1;
        msg.header[3] = 'U';
        msg.header[4] = 0;  // no abbreviated prefix
        msg.headerLen = sizeof(msg.header);
    } else {
        msg.body = data;
        msg.bodyLen = len;
    }
    return msg.size() > 0 && msg.size() <= TNB_MAX_NDEF;
}

// Writes the message and reads it back. attr holds the attributes as they were read from the chip
static bool writeMessage(const ndefMessage &msg, uint8_t *attr) {
    uint8_t buf[TNB_BLOCK];
    uint8_t check[TNB_BLOCK];
    uint16_t size = msg.size();
    uint8_t blocks = (size + TNB_BLOCK - 1) / TNB_BLOCK;

    // only the length changes, everything else (such as the write access for phones) stays as it was
    attr[ATTR_WRITEF] = 0;
    attr[ATTR_LEN] = 0;
    attr[ATTR_LEN + 1] = size >> 8;
    attr[ATTR_LEN + 2] = size;
    uint16_t sum = attrSum(attr);
    attr[ATTR_SUM] = sum >> 8;
    attr[ATTR_SUM + 1] = sum;
    bool ok = tnbWrite(TNB_ATTR, 0, attr, TNB_BLOCK);
    delay(TNB_WRITE_MS);
    for (uint8_t b = 0; ok && b < blocks; b++) {
        for (uint8_t c = 0; c < TNB_BLOCK; c++) buf[c] = msg.at(b * TNB_BLOCK + c);
        ok = tnbWrite(TNB_DATA, TNB_DATA_START + b * TNB_BLOCK, buf, TNB_BLOCK);
        delay(TNB_WRITE_MS);
    }

    // read everything back
    ok = ok && tnbRead(TNB_ATTR, 0, check, TNB_BLOCK) && !memcmp(attr, check, TNB_BLOCK);
    for (uint8_t b = 0; ok && b < blocks; b++) {
        for (uint8_t c = 0; c < TNB_BLOCK; c++) buf[c] = msg.at(b * TNB_BLOCK + c);
        ok = tnbReadData(b, check) && !memcmp(buf, check, TNB_BLOCK);
    }
    return ok;
}

bool nfcStoreData(uint8_t dataType, const uint8_t *data, uint16_t len) {
    ndefMessage msg;
    if (!buildMessage(msg, dataType, data, len)) {
        printf("NFC: data invalid or too long, %u bytes\n", len);
        return false;
    }

    uint8_t attr[TNB_BLOCK];
    bool answered = false;
    bool known = false;  // valid attributes prove that this is the expected chip; without them nothing is written
    bool stored = false;
    wdt30s();
    // a phone that is using the chip at the same time can get in the way, so try again before giving up
    for (uint8_t attempt = 0; attempt < TNB_ATTEMPTS && !stored; attempt++) {
        if (attempt) delay(TNB_RETRY_MS);
        powerUp(INIT_I2C);
        tnbOpen();
        // once read, the attributes are kept: a failed write may have left invalid ones in the chip
        if (!known && tnbRead(TNB_ATTR, 0, attr, TNB_BLOCK)) {
            answered = true;
            known = attrValid(attr);
        }
        if (known) {
            if (msg.size() > ((attr[ATTR_NMAXB] << 8) | attr[ATTR_NMAXB + 1]) * TNB_BLOCK) {
                powerDown(INIT_I2C);
                printf("NFC: %u bytes don't fit in the chip\n", msg.size());
                return false;
            }
            stored = writeMessage(msg, attr);
        }
        powerDown(INIT_I2C);
    }

    if (stored) {
        printf("NFC: %u bytes written\n", msg.size());
    } else if (known) {
        printf("NFC: writing failed\n");
    } else if (answered) {
        printf("NFC: unknown chip, nothing written\n");
    } else {
        printf("NFC: chip doesn't answer, NFC disabled\n");
        capabilities &= ~CAPABILITY_HAS_NFC;
    }
    return stored;
}
