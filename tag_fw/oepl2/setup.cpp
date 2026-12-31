// Setup mode (OEPL2_Protocol spec/14, draft). The tag measures and acts, the coordinator decides.
// Milestone 1: known tag types with an erased infopage. The coordinator stages an infopage (from the type's template
// and the MAC on the label), the tag draws a test card with it, the user confirms, the tag writes it (only erased
// words, or words that already hold the value), reboots on it for a self-test and, on ABORT, leaves setup mode: it
// then starts with its real MAC, unpaired, and pairs with the code on its screen.
#include <Arduino.h>
#include <string.h>

#include "../../common/uzlib/src/uzlib.h"
#include "../hal/Newton_M3_nRF52811/HAL_Newton_M3.h"
#include "../hal/Newton_M3_nRF52811/epd_spi.h"
#include "../include/wdt.h"
#include "../hal/Newton_M3_nRF52811/tagtype_db.h"
#include "../src/epd_driver/epd_interface.h"
#include "app.h"
#include "board.h"
#include "net.h"
#include "setup.h"
#include "spiflash.h"
#include "store.h"

#define KV_SETUP 7
enum { PHASE_RUN, PHASE_SELFTEST, PHASE_LEFT };  // LEFT: SETUP_TEST builds only
struct SetupRec {
    uint8_t mac[8];  // the setup MAC: 0000 5354 + 4 random bytes (shown order), kept until setup ends
    uint8_t phase;
};

static bool sActive;
static struct SetupRec sRec;
static uint8_t sStaged[128];  // the infopage being built (UICR CUSTOMER[0..31])
static bool sStagedAny, sStagedInit;
static uint8_t sCard;         // TEST_CARD pattern: 0 the card, 1 rulers

static void stagedInit(void) {
    if (sStagedInit) return;
    memset(sStaged, 0xFF, sizeof(sStaged));
    sStagedInit = true;
}
static uint8_t sOp, sStep, sState = SETUP_DONE, sProgress, sErr;
static bool sNews;
static uint8_t sPending;  // an op whose work runs after the check-in (drawing, writing, reboot)
static bool sAckFirst;    // a reboot op: wait for the check-in that acknowledges the command first
static uint32_t sBlinkAt;
static uint8_t sBusy[5];   // PROBE: pull-up level | pull-down level << 1, level after reset, settled level, ms(2)
static bool sProbed;
static uint32_t sPinsSeen;  // WATCH_PINS: the pins that changed (bit n = P0.n)
static bool sWatched;
static uint8_t sArgs[4];    // a measuring op's arguments, kept for setupRun

bool setupActive(void) { return sActive; }

static void report(uint8_t op, uint8_t step, uint8_t state, uint8_t err) {
    sOp = op, sStep = step, sState = state, sErr = err;
    sProgress = state == SETUP_BUSY ? 0 : 100;
    sNews = true;
    printf("setup: op %02x step %d %s err %d\n", op, step, state == SETUP_DONE ? "done" : state == SETUP_FAILED ? "failed" : "busy", err);
}

bool setupEnter(void) {
    bool have = kvGet(KV_SETUP, &sRec, sizeof(sRec)) == sizeof(sRec);
#ifdef SETUP_TEST  // a test build enters setup mode on any infopage, once, when it starts unpaired
    if (have && sRec.phase == PHASE_LEFT) {
        kvPut(KV_SETUP, 0, 0);
        return false;
    }
    if (!have && kvGet(KV_KEY, &sRec, 1)) return false;
#else
    // setup mode: an empty or unknown infopage, or a valid one of a type this firmware does not know
    // (no OEPL type) without the wizard's display block
    if (!have && tag.uicrValid && (tag.OEPLtype || tag.custom)) return false;
#endif
    if (!have) {  // a new session: a key or code from before belongs to another MAC
        kvPut(KV_KEY, 0, 0);
        kvPut(KV_CODE, 0, 0);
        sRec.mac[7] = 0x00, sRec.mac[6] = 0x00, sRec.mac[5] = 0x53, sRec.mac[4] = 0x54;
        boardRandom(sRec.mac, 4);
        sRec.phase = PHASE_RUN;
        if (!kvPut(KV_SETUP, &sRec, sizeof(sRec))) return false;  // without a stored MAC a reboot would start over
    }
    sActive = true;
    memcpy(mSelfMac, sRec.mac, 8);
    stagedInit();
    if (sRec.phase == PHASE_SELFTEST) sPending = SETUP_OP_INFO_SELFTEST;  // drawn after the first answered check-in
    printf("setup mode, MAC %02X%02X%02X%02X%02X%02X%02X%02X%s\n", mSelfMac[7], mSelfMac[6], mSelfMac[5], mSelfMac[4],
           mSelfMac[3], mSelfMac[2], mSelfMac[1], mSelfMac[0], sRec.phase == PHASE_SELFTEST ? ", self-test" : "");
    return true;
}

// Debug access (APPROTECT). nRF52811 revisions from build code 1 on (Nordic's "configuration 249": FICR words at
// 0x10000130/134 read 0x0E and >= 1) protect the debug port when UICR.APPROTECT is erased, and keep it open only with
// UICR.APPROTECT = HwDisabled (0x5A) plus APPROTECT.DISABLE = SwDisable written at every start (nrfx
// system_nrf52_approtect.h). On older revisions any value but 0xFF in UICR.APPROTECT ENABLES protection: leave it.
#define APPROTECT_DISABLE (*(volatile uint32_t *)0x40000558UL)
#define PSELRESET_STOCK 0x00000015UL  // P0.21, CONNECT = 0 (connected): what every M3 dump has
#define APPROTECT_HW_DISABLED 0x5AUL
static bool approtectNew(void) {
    return *(volatile uint32_t *)0x10000130UL == 0x0E && *(volatile uint32_t *)0x10000134UL >= 1;
}

void approtectBoot(void) {
    printf("chip %02lx rev %lu, UICR.APPROTECT %08lx%s\n", *(volatile uint32_t *)0x10000130UL, *(volatile uint32_t *)0x10000134UL,
           NRF_UICR->APPROTECT, approtectNew() ? " (new revision: also APPROTECT.DISABLE)" : "");
    if (approtectNew()) APPROTECT_DISABLE = NRF_UICR->APPROTECT;  // the same as Nordic's SystemInit()
}

// the display as an infopage describes it (a staged one, or the real UICR with NULL)
static void useInfo(const uint8_t *b) {
    if (epd) {
        delete epd;
        epd = nullptr;
    }
    tag = tagSpecs();
    uicrOverride(b);
    identifyTagInfo();
    uicrOverride(nullptr);
    S.epdOff = !tag.uicrValid;  // start() gave the display up on the empty infopage: a new one is a new chance
    S.epdFails = 0;
}

// A word staged as erased (FFFFFFFF) is one the template doesn't know: it stays as it is. The others are written
// where the UICR is erased, or must already hold the value.
static uint8_t commit(int from = 0, int to = 32) {  // words [from, to) of CUSTOMER
    for (int i = from; i < to; i++) {
        uint32_t want, cur = NRF_UICR->CUSTOMER[i];
        memcpy(&want, sStaged + i * 4, 4);
        if (want != 0xFFFFFFFF && cur != want && cur != 0xFFFFFFFF) return SETUP_E_NOT_BLANK;  // erase it with a programmer
    }
    NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Wen << NVMC_CONFIG_WEN_Pos;
    while (!NRF_NVMC->READY);
    for (int i = from; i < to; i++) {
        uint32_t want;
        memcpy(&want, sStaged + i * 4, 4);
        if (want == 0xFFFFFFFF || NRF_UICR->CUSTOMER[i] == want) continue;  // not ours, or already right
        NRF_UICR->CUSTOMER[i] = want;
        while (!NRF_NVMC->READY);
    }
    for (int i = 0; i < 2 && from == 0; i++) {  // the reset pin as Solum sets it: P0.21, connected (both registers the same)
        if (NRF_UICR->PSELRESET[i] != 0xFFFFFFFF) continue;
        NRF_UICR->PSELRESET[i] = PSELRESET_STOCK;
        while (!NRF_NVMC->READY);
    }
    if (from == 0 && approtectNew() && NRF_UICR->APPROTECT == 0xFFFFFFFF) {  // leave debug access open (user decision)
        NRF_UICR->APPROTECT = APPROTECT_HW_DISABLED;
        while (!NRF_NVMC->READY);
    }
    NRF_NVMC->CONFIG = NVMC_CONFIG_WEN_Ren << NVMC_CONFIG_WEN_Pos;
    while (!NRF_NVMC->READY);
    for (int i = from; i < to; i++) {
        uint32_t want;
        memcpy(&want, sStaged + i * 4, 4);
        if (want != 0xFFFFFFFF && NRF_UICR->CUSTOMER[i] != want) return SETUP_E_WRITE;
    }
    return SETUP_E_NONE;
}

void setupCommand(const uint8_t *a, uint8_t n) {
    if (!sActive || n < 2) return;
    uint8_t op = a[0], step = a[1];
    a += 2, n -= 2;
    switch (op) {
        case SETUP_OP_INFO_STAGE:  // offset data
            if (n < 2 || a[0] + n - 1 > (int)sizeof(sStaged)) {
                report(op, step, SETUP_FAILED, SETUP_E_ARGS);
                return;
            }
            memcpy(sStaged + a[0], a + 1, n - 1);
            sStagedAny = true;
            report(op, step, SETUP_DONE, SETUP_E_NONE);
            return;
        case SETUP_OP_INFO_COMMIT:  // crc32 of the 128 staged bytes
            if (n < 4 || !sStagedAny) {
                report(op, step, SETUP_FAILED, n < 4 ? SETUP_E_ARGS : SETUP_E_NOT_STAGED);
                return;
            }
            {
                uint32_t want, crc = ~uzlib_crc32(sStaged, sizeof(sStaged), 0xFFFFFFFF);
                memcpy(&want, a, 4);
                if (crc != want) {
                    report(op, step, SETUP_FAILED, SETUP_E_CRC);
                    return;
                }
            }
            break;
        case SETUP_OP_TEST_CARD:
            sCard = n >= 1 ? a[0] : 0;
            if (!sStagedAny && !tag.uicrValid) {
                report(op, step, SETUP_FAILED, SETUP_E_NOT_STAGED);
                return;
            }
            break;
        case SETUP_OP_BLINK:       // colours ms(x4) count
        case SETUP_OP_WATCH_PINS:  // seconds
            memset(sArgs, 0, sizeof(sArgs));
            memcpy(sArgs, a, n < (int)sizeof(sArgs) ? n : sizeof(sArgs));
            break;
        case SETUP_OP_PROBE:
        case SETUP_OP_INFO_SELFTEST:
        case SETUP_OP_ABORT:
            break;
        default:
            report(op, step, SETUP_FAILED, SETUP_E_UNKNOWN_OP);
            return;
    }
    sPending = op;
    sAckFirst = (op == SETUP_OP_INFO_SELFTEST && sRec.phase == PHASE_RUN) || op == SETUP_OP_ABORT;
    report(op, step, SETUP_BUSY, SETUP_E_NONE);  // the work runs after this check-in (setupRun)
}

// PROBE (spec/14): the display's BUSY line. Read with the pull-up and with the pull-down: a line that follows both
// floats (no panel, or none answering). Then a reset pulse, and for a second the level BUSY starts at, the level it
// settles at and when it last changed. SSD16xx controllers idle low (busy high), UC ones idle high (busy low).
static void probe(void) {
    epdConfigGPIO(true);
    delay(30);
    pinMode(EPD_BUSY, INPUT_PULLUP);
    delay(2);
    uint8_t pu = digitalRead(EPD_BUSY);
    pinMode(EPD_BUSY, INPUT_PULLDOWN);
    delay(2);
    uint8_t pd = digitalRead(EPD_BUSY);
    pinMode(EPD_BUSY, INPUT);
    digitalWrite(EPD_RST, LOW);
    delay(10);
    digitalWrite(EPD_RST, HIGH);
    uint32_t t0 = millis(), changed = 0;
    delayMicroseconds(100);
    uint8_t first = digitalRead(EPD_BUSY), last = first;
    while (millis() - t0 < 1000) {
        uint8_t b = digitalRead(EPD_BUSY);
        if (b != last) last = b, changed = millis() - t0;
    }
    epdConfigGPIO(false);
    sBusy[0] = pu | pd << 1, sBusy[1] = first, sBusy[2] = last, sBusy[3] = changed & 0xFF, sBusy[4] = changed >> 8;
    sProbed = true;
    printf("probe: BUSY pull-up %d pull-down %d, after reset %d, settled %d after %lu ms\n", pu, pd, first, last, changed);
}

// WATCH_PINS (spec/14): the M3's button pins, with pull-ups (buttons pull to ground), for `seconds`: which changed
#define WATCH_PINS_MASK ((1UL << 23) | (1UL << 28) | (1UL << 29) | (1UL << 31))
static void watchPins(uint8_t seconds) {
    uint32_t start = 0, seen = 0;
    for (int p = 0; p < 32; p++)
        if (WATCH_PINS_MASK & 1UL << p) pinMode(p, INPUT_PULLUP);
    delay(5);
    for (int p = 0; p < 32; p++)
        if (WATCH_PINS_MASK & 1UL << p && digitalRead(p)) start |= 1UL << p;
    for (uint32_t t0 = millis(); millis() - t0 < seconds * 1000UL;) {
        wdt30s();
        for (int p = 0; p < 32; p++)
            if (WATCH_PINS_MASK & 1UL << p && ((digitalRead(p) ? 1UL : 0UL) << p) != (start & 1UL << p)) seen |= 1UL << p;
        delay(5);
    }
    sPinsSeen = seen, sWatched = true;
    printf("watch: pins changed %08lx\n", seen);
}

// BLINK (spec/14): the RGB LED's pins (P0.16 red, .17 green, .18 blue, low = on as on every M3 seen) in the
// colours asked, `count` times for `ms`, so the user can say what was seen
static void blink(uint8_t colours, uint8_t ms, uint8_t count) {
    for (uint8_t pin = 16; pin <= 18; pin++) pinMode(pin, OUTPUT), digitalWrite(pin, HIGH);
    for (uint8_t i = 0; i < count; i++) {
        wdt30s();
        for (uint8_t c = 0; c < 3; c++)
            if (colours & 1 << c) digitalWrite(16 + c, LOW);
        delay(ms * 4);
        for (uint8_t pin = 16; pin <= 18; pin++) digitalWrite(pin, HIGH);
        delay(400);
    }
}

uint8_t setupReport(uint8_t *p) {  // 03 BUSY (after PROBE), 04 HW: flash id(3) flash KB(2) nfc, 05 PINS (WATCH_PINS)
    uint8_t *s = p;
    if (sProbed) {
        *p++ = 0x03, *p++ = 5;
        memcpy(p, sBusy, 5);
        p += 5;
    }
    uint32_t id = sfId(), kb = sfSize() / 1024;
    *p++ = 0x04, *p++ = 6;
    *p++ = id >> 16, *p++ = id >> 8, *p++ = id, *p++ = kb, *p++ = kb >> 8, *p++ = S.nfcAddr;
    if (sWatched) {
        *p++ = 0x05, *p++ = 4;
        memcpy(p, &sPinsSeen, 4);  // little endian, as everything here
        p += 4;
    }
    return p - s;
}

static void card(uint8_t op) {
    bool ok = uiShowTestCard(sCard);
    report(op, sStep, ok ? SETUP_DONE : SETUP_FAILED, ok ? SETUP_E_NONE : SETUP_E_DISPLAY);
}

void setupRun(void) {
    uint8_t op = sPending;
    if (!op) return;
    if (sAckFirst) {  // the next check-in (S.soon: 1 s) tells the coordinator it arrived; then the reboot
        sAckFirst = false;
        return;
    }
    sPending = 0;
    switch (op) {
        case SETUP_OP_WATCH_PINS:
            netRadioOff();
            watchPins(sArgs[0] ? (sArgs[0] > 30 ? 30 : sArgs[0]) : 10);
            S.identPending = true;
            report(op, sStep, SETUP_DONE, SETUP_E_NONE);
            return;
        case SETUP_OP_BLINK:
            netRadioOff();
            blink(sArgs[0] ? sArgs[0] : 7, sArgs[1] ? sArgs[1] : 100, sArgs[2] ? (sArgs[2] > 10 ? 10 : sArgs[2]) : 3);
            report(op, sStep, SETUP_DONE, SETUP_E_NONE);
            return;
        case SETUP_OP_PROBE:
            netRadioOff();
            probe();
            S.identPending = true;  // the results go in identify TLV 14
            report(op, sStep, SETUP_DONE, SETUP_E_NONE);
            return;
        case SETUP_OP_TEST_CARD:
            if (sStagedAny) useInfo(sStaged);
            if (!tag.uicrValid) {
                report(op, sStep, SETUP_FAILED, SETUP_E_INVALID);
                return;
            }
            netRadioOff();
            card(op);
            return;
        case SETUP_OP_INFO_COMMIT:
            netRadioOff();
            {
                uint8_t e = commit();
                report(op, sStep, e ? SETUP_FAILED : SETUP_DONE, e);
            }
            return;
        case SETUP_OP_INFO_SELFTEST:
            if (sRec.phase == PHASE_RUN) {  // reboot onto the real infopage; the card comes after it
                sRec.phase = PHASE_SELFTEST;
                kvPut(KV_SETUP, &sRec, sizeof(sRec));
                reboot();
            }
            if (!tag.uicrValid) {  // after the reboot: identifyTagInfo() read the real UICR at start
                report(op, sStep, SETUP_FAILED, SETUP_E_INVALID);
                return;
            }
            netRadioOff();
            card(op);
            return;
        case SETUP_OP_ABORT:  // leave setup mode: the session goes, a normal start follows
            kvPut(KV_KEY, 0, 0);
            kvPut(KV_CODE, 0, 0);
#ifdef SETUP_TEST
            sRec.phase = PHASE_LEFT;  // the next start is a normal one
            kvPut(KV_SETUP, &sRec, sizeof(sRec));
#else
            kvPut(KV_SETUP, 0, 0);
#endif
            reboot();
    }
}

uint8_t *setupTlv(uint8_t *p) {
    if (!sNews) return p;
    *p++ = 0x0B;
    *p++ = 5;
    *p++ = sOp;
    *p++ = sStep;
    *p++ = sState;
    *p++ = sProgress;
    *p++ = sErr;
    return p;
}

void setupSent(void) { sNews = false; }

void setupBlink(void) {
    if (!sActive || !tag.hasLED || up() - sBlinkAt < 5) return;
    sBlinkAt = up();
    for (int i = 0; i < 2; i++) {  // two short white flashes
        if (i) delay(150);
        for (uint8_t pin = 16; pin <= 18; pin++) digitalWrite(pin, tag.ledInverted ? HIGH : LOW);
        delay(3);
        for (uint8_t pin = 16; pin <= 18; pin++) digitalWrite(pin, tag.ledInverted ? LOW : HIGH);
    }
}

// Command 17 LABEL (op step args), in normal operation: the label block only (UICR 0x60-0x7F, write-once). INFO_STAGE
// with an offset in it, then INFO_COMMIT with the CRC-32 of the whole staged copy; a new identify reports the model.
void labelCommand(const uint8_t *a, uint8_t n) {
    if (n < 2) return;
    stagedInit();
    uint8_t op = a[0], step = a[1];
    a += 2, n -= 2;
    if (op == SETUP_OP_INFO_STAGE) {
        if (n < 2 || a[0] < INFO_LABEL_ADDR || a[0] + n - 1 > (int)sizeof(sStaged)) {
            report(op, step, SETUP_FAILED, SETUP_E_ARGS);
            return;
        }
        memcpy(sStaged + a[0], a + 1, n - 1);
        report(op, step, SETUP_DONE, SETUP_E_NONE);
        return;
    }
    if (op != SETUP_OP_INFO_COMMIT || n < 4) {
        report(op, step, SETUP_FAILED, op == SETUP_OP_INFO_COMMIT ? SETUP_E_ARGS : SETUP_E_UNKNOWN_OP);
        return;
    }
    uint32_t want, crc = ~uzlib_crc32(sStaged, sizeof(sStaged), 0xFFFFFFFF);
    memcpy(&want, a, 4);
    if (crc != want) {
        report(op, step, SETUP_FAILED, SETUP_E_CRC);
        return;
    }
    if (S.supply != SUPPLY_OK) {  // the same limit as a firmware update
        report(op, step, SETUP_FAILED, SETUP_E_BATTERY);
        return;
    }
    netRadioOff();
    uint8_t e = commit(INFO_LABEL_ADDR / 4, 32);
    if (!e) {
        readLabelBlock();  // the display stays as it is
        S.identPending = true;
    }
    report(op, step, e ? SETUP_FAILED : SETUP_DONE, e);
}
