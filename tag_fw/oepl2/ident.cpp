// The identify packet: what this tag is and can do (PROTOCOL.md "Identify")
#include <Arduino.h>

#include "../hal/Newton_M3_nRF52811/HAL_Newton_M3.h"
#include "../../shared/oepl-definitions.h"
#include "app.h"
#include "board.h"
#include "net.h"
#include "radio.h"
#include "spiflash.h"
#include "setup.h"

#define PART 80
static uint8_t mBlob[240];  // 3 parts of PART (spec/07: up to 8); tlv() drops what does not fit, so keep room
static uint8_t mLen;

static void tlv(uint8_t type, uint8_t len, const void *v) {
    if (mLen + 2 + len > (int)sizeof(mBlob)) return;
    mBlob[mLen++] = type;
    mBlob[mLen++] = len;
    memcpy(mBlob + mLen, v, len);
    mLen += len;
}

// Quarter turns from the picture to the display's memory: "rotatebuffer" in OpenEPaperLink's resources/tagtypes.
// Checked on a display: 2F, 31, 37 (116B)
static uint8_t quarterTurns(uint8_t type) {
    switch (type) {
        case 0x29: case 0x2A: case 0x2B: case 0x2C: case 0x2F: case 0x31: case 0x32: case 0x33: case 0x40:
        case 0x45: case 0x46: case 0x47: case 0x4B: case 0x4E: case 0x4F:
            return 3;
        case 0x37:  // there are two 11.6" panels; seen on the second one only
            return tag.solumType == STYPE_SIZE_116B ? 0 : 2;
        case 0x2D: case 0x2E: case 0x38:
            return 2;
        case 0x44: case 0x48:
            return 1;
        default:
            return 0;
    }
}

static void build(void) {
    static const char ota[] = "oepl2-nrf52811-" BUILD_NAME, name[] = BUILD_NAME;
    uint8_t b[24];
    bool two = imagePlanes() == 2;
    mLen = 0;
    tlv(0x01, 1, &tag.OEPLtype);
    wr16(b, FW_VERSION2);
    tlv(0x02, 2, b);
    uint8_t turns = tag.custom ? tag.customTurns : quarterTurns(tag.OEPLtype);
    wr16(b, turns & 1 ? epd->effectiveYRes : epd->effectiveXRes);  // the picture; the lines in memory are effectiveXRes long
    wr16(b + 2, turns & 1 ? epd->effectiveXRes : epd->effectiveYRes);
    tlv(0x03, 4, b);
    uint8_t layout[4] = {turns, 0, imagePlanes(), 1};  // quarter turns, MSB first, planes, 1 = ink
    tlv(0x04, 4, layout);
    static const uint8_t rgb[] = {0, 255, 255, 255, 0, 0, 0, 255, 0, 0, 255, 255, 0};  // white, black, red, yellow
    memcpy(b, rgb, sizeof(rgb));
    b[0] = uiColors();
    if (tag.OEPLtype == 0x3C || (tag.custom && tag.thirdColor == 2)) b[8] = 255;  // yellow instead of red
    tlv(0x05, 1 + 3 * b[0], b);
    uint8_t formats[3] = {(uint8_t)(two ? 0x0A : 0x09), 0, ZLIB_WBITS};  // raw, zlib
    tlv(0x06, 3, formats);
    uint8_t transfer[5] = {12, 88, 64, 0, RX_BUFS};  // max block shift, max part, burst, min gap, receive buffers
    tlv(0x07, 5, transfer);
    tlv(0x08, sizeof(ota) - 1, ota);
    // temperature, battery voltage, REDRAW, MEASURE, STORAGE, BOOT_UPDATE and DIAG commands; button; NFC chip and content; LED
    bool boot = bootCarried();
    wr16(b, 1 << 4 | 1 << 5 | 1 << 6 | 1 << 8 | 1 << 9 | (boot ? 1 << 10 : 0) | 1 << 11 | 1 << 12 | 1 << 13 | (boardButtons() ? 1 : 0) | (S.nfcAddr ? 1 << 1 | 1 << 7 : 0) | (tag.hasLED ? 1 << 2 : 0));
    tlv(0x0A, 2, b);
    tlv(0x0B, sizeof(name) - 1, name);
    if (tag.model[0] || tag.typeName[0]) {  // TLV 15 MODEL: the label's model code, 0, the type name
        uint8_t m[28], n = 0;
        for (int i = 0; i < 10 && tag.model[i]; i++) m[n++] = tag.model[i];
        m[n++] = 0;
        for (int i = 0; i < 16 && tag.typeName[i]; i++) m[n++] = tag.typeName[i];
        tlv(0x15, n, m);
    }
    if (!setupActive()) {  // TLV 16 NAME: the most it keeps, its name (encrypted, as all of identify)
        uint8_t nm[21] = {20};
        memcpy(nm + 1, S.name, strlen(S.name));
        tlv(0x16, 1 + strlen(S.name), nm);
    }
    if (setupActive()) {  // TLV 14 SETUP_REPORT (spec/14): the infopage as it is, not as staged
        uint8_t r[2 + 32 + 3 + 24], used = 0;
        r[0] = 0x01, r[1] = 32;  // STOCK: the factory part, 0x00-0x1F
        for (int i = 0; i < 32; i++) r[2 + i] = ((const volatile uint8_t *)NRF_UICR->CUSTOMER)[i];
        for (int i = 0; i < 128; i++)  // USED: bit n = the 16 bytes at n*16 are not all erased
            if (((const volatile uint8_t *)NRF_UICR->CUSTOMER)[i] != 0xFF) used |= 1 << (i / 16);
        r[34] = 0x02, r[35] = 1, r[36] = used;
        tlv(0x14, 37 + setupReport(r + 37), r);  // + PROBE's BUSY, the flash and NFC chips
    }
    wr32(b, sfSize());
    tlv(0x0C, 4, b);
    if (boot) {  // bootloader: state, version carried, result of the last BOOT_UPDATE
        b[0] = bootState();
        wr16(b + 1, BOOT_VERSION);
        b[3] = bootLast;
        tlv(0x13, bootLast == 0xFF ? 3 : 4, b);
    }
    if (boardButtons()) {
        wr16(b, boardButtons());
        tlv(0x10, 2, b);
    }
    if (tag.hasLED) {
        // red, green and blue; then what a flash costs (POWER.md): a wake-up in 10 nC, and in 50 uA the current of the chip
        // while it is lit and that of the three LEDs at their brightest
        static const uint8_t led[8] = {7, LED_MAX_ON, LED_FLASHES, 13, 9, 82, 46, 34};
        tlv(0x11, 8, led);
    }
    static const uint8_t power[3] = {16, 1240 & 0xFF, 1240 >> 8};  // sleep in 0.1 uA, a check-in in 0.1 uC (POWER.md)
    tlv(0x12, 3, power);
    // Battery types (spec/07 TLV 19): the one in use, the entry length, then per type: type, capacity in mAh (0: this
    // firmware doesn't know which cells the tag has), the icon's threshold at rest, no updates and off under load
    b[0] = setRec.batt;
    b[1] = 9;
    for (uint8_t t = 0; t < BATT_TYPES; t++) {
        uint8_t *e = b + 2 + 9 * t;
        e[0] = t;
        wr16(e + 1, 0);
        wr16(e + 3, kBattLowMv[t]);
        wr16(e + 5, LOAD_UPDATE_MV);
        wr16(e + 7, LOAD_EMPTY_MV);
    }
    tlv(0x19, 2 + 9 * BATT_TYPES, b);
    // What pictures cost (spec/07 TLV 1A; POWER.md): 0.75 mC per KB on air, 0.13 mC for the rest of an image. The
    // refresh was measured on one display only, the 2.2" black/white/red (22 s, 57.7 mC): other displays differ, so
    // for them it is left out (not known)
    wr16(b, 750);
    wr16(b + 2, 130);
    b[4] = 0;
    if (two && ((epd->Xres == 296 && epd->Yres == 160) || (epd->Xres == 160 && epd->Yres == 296))) {
        b[4] = 1;
        b[5] = 0;  // mode 0: this firmware has no refresh modes (no TLV 0F)
        wr16(b + 6, 577);
    }
    tlv(0x1A, 5 + 3 * b[4], b);
    if (S.nfcAddr) {
        b[0] = S.nfcAddr;
        b[1] = 2;  // bit-banged
        uint8_t n = nfcReadId(b + 2);
        tlv(0x0D, 2 + n, b);
    }
}

// Round 1 sends every part; each later round the parts the AP's ASSOC_ACK did not list, and the last part when no
// ASSOC_ACK came (the AP answers after the last part, or when a part completes its set). Any ASSOC_ACK that echoes a
// counter of this identify counts, and the masks add up. The AP keeps a set it could not complete: when the first part
// was lost, the next round's first part completes that set and the AP acknowledges it with that part's counter, while
// the last part, sent again with it, starts a new set that the AP reports as incomplete. Taking only the echo of the
// last part (fw <= 0227) never saw the identify acknowledged: it was sent again at every check-in, the identify loop.
bool identSend(void) {
    struct Frame f;
    uint8_t body[2 + PART], have = 0, all, total, round;
    bool acked = false;
    build();
    total = (mLen + PART - 1) / PART;
    all = (1 << total) - 1;
    netRadioOn(S.channel);
    uint32_t first = netCtr, ctr = 0;  // every part of this identify has a counter from here on
    for (round = 0; round < 3 && have != all; round++) {
        for (int i = 0; i < total; i++) {
            uint8_t n = i == total - 1 ? mLen - i * PART : PART;
            if ((have & (1 << i)) && (acked || i != total - 1)) continue;
#ifdef IDENT_DROP0  // test build: the first part of every identify "lost" in its first round
            if (!round && !i) continue;
#endif
            body[0] = i;
            body[1] = total;
            memcpy(body + 2, mBlob + i * PART, n);
            ctr = netSeal(MSG_ASSOC, S.ap, S.ka, KEYID_TAG, body, 2 + n, 0);
            netSendSealed();
        }
        acked = false;
        uint32_t t = millis();
        while (have != all && netReceive(&f, t, 40)) {
            if (f.type != MSG_ASSOC_ACK || !netOpen(&f, S.ka, KEYID_TAG) || f.len < 5) continue;
            uint32_t echo = rd32(f.body);
            if (echo < first || echo > ctr) continue;  // not about this identify
            have |= f.body[4];
            acked = true;
        }
    }
    netRadioOff();
    printf("ident: %d bytes, %s in %d rounds\n", mLen, have == all ? "acknowledged" : "NOT acknowledged", round);
    return have == all;
}
