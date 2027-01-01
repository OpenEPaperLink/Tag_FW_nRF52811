// OEPL2 firmware for the Solum Newton M3 tags with an nRF52811: pairing, check-ins, scanning, long-term sleep.
// The RAM keeps its content in sleep, so one loop runs for as long as the battery lasts.
#include <Arduino.h>

#include "../hal/Newton_M3_nRF52811/HAL_Newton_M3.h"
#include "../hal/Newton_M3_nRF52811/tagtype_db.h"
#include "../include/wdt.h"
#include "app.h"
#include "setup.h"
#include "board.h"
#include "crypto.h"
#include "flashmap.h"
#include "kdf.h"
#include "net.h"
#include "radio.h"
#include "spiflash.h"

struct State S;
struct KeyRec keyRec;
struct SetRec setRec;
#ifndef CHANNELS  // (tests can keep the tag on one AP)
#define CHANNELS 15, 20, 25, 26
#endif
static const uint8_t kChannels[4] = {CHANNELS};

// The battery types (BATTERY, spec/06), in identify TLV 19. Only the icon's threshold differs: two NiMH cells give
// about 2.4 V for most of their charge, where two alkaline ones are nearly empty. Updates and switching off stay:
// those are about the display and flash chips, and 1.0 V a cell is where NiMH cells should stop anyway.
const uint16_t kBattLowMv[BATT_TYPES] = {2450, 2350};  // at rest: the icon (type 0 as the OEPL1 firmware)
#define BATT_LOW_MV kBattLowMv[setRec.batt < BATT_TYPES ? setRec.batt : 0]
#define BATT_LOW_HYST 100     // it goes away this much higher: every change is a full refresh
// Under load (radio on): LOAD_UPDATE_MV, LOAD_EMPTY_MV in app.h (identify TLV 19 reports them too)
#define LOAD_REVIVE_MV 2200   // and on again
#define EMPTY_SLEEP_MS 86400000UL
#define MAX_INTERVAL 1800
#define MISS_RETRY_S 30
#ifdef FAST_TIMERS  // test build: the long timers in minutes
#define SCAN_PERIOD 600UL
#define BATT_PERIOD 60UL
#define PS_UNPAIRED_S 120UL
#define PS_NOAP_S 300UL
#define PS_PERIOD_MS 180000UL
#define NOSIG_S 40UL
#else
#define SCAN_PERIOD (24UL * 3600)
#define BATT_PERIOD (4UL * 3600)
#define PS_UNPAIRED_S (24UL * 3600)            // not paired for a day
#define PS_NOAP_S (7UL * 24 * 3600)            // paired, but no access point for a week
#define PS_PERIOD_MS (24UL * 3600 * 1000)  // then a refresh every day
#define NOSIG_S 1800UL
#endif

enum { CI_BOOT = 1, CI_PAIRED = 2, CI_XFER_FAIL = 4, CI_LOW_BATT = 8, CI_OTA_APPLY = 16, CI_OTA_REJECT = 32, CI_EPD_FAULT = 64, CI_EPD_OFF = 128 };

void reboot(void) {
    printf("rebooting\n");
    sfOff();
#ifndef QUIET
    delay(20);  // the last characters
#endif
    NVIC_SystemReset();
}

// ---- time and sleep ---------------------------------------------------------------------------------------------
#define MILLIS_WRAP 131072000UL  // the core counts 32 bits of 32768 Hz: 36 hours
uint64_t upMs(void) {            // to be called at least once in that time: sleepFor() does
    static uint32_t last;
    static uint64_t total;
    uint32_t now = millis();
    total += now >= last ? now - last : now + MILLIS_WRAP - last;
    last = now;
    return total;
}

uint32_t up(void) { return upMs() / 1000; }

static bool due(uint32_t at) { return (int32_t)(up() - at) >= 0; }

#define FOLLOW_UP_S 5
#define DIAG_DEFAULT_S 60
#define DIAG_TAPS 3        // phone taps within DIAG_TAPS_S: the diagnostics screen
#define DIAG_TAPS_S 60

static void phoneTap(void) {
    static uint32_t at[DIAG_TAPS - 1];
    uint32_t now = up();
    bool three = true;
    for (int i = 0; i < DIAG_TAPS - 1; i++) three &= at[i] && now - at[i] <= DIAG_TAPS_S;
    if (three) {
        printf("diag: %d phone taps\n", DIAG_TAPS);
        memset(at, 0, sizeof(at));
        S.diagPending = true;
        S.diagSecs = 0;
        return;
    }
    memmove(at, at + 1, sizeof(at) - sizeof(at[0]));
    at[DIAG_TAPS - 2] = now ? now : 1;
}

static void woken(uint8_t by) {
    S.wake = by;
    S.button = by == WAKE_GPIO ? boardButton() : 0;
    if (by == WAKE_NFC) {
        printf("woken by a phone\n");
        phoneTap();
    } else
        printf("woken by button %d\n", S.button);
    S.pend |= P_WAKE;
    S.soon = FOLLOW_UP_S;  // after the check-in that tells of it, for the work that brings
    ledUser();
    S.noAp = S.cycles = 0;
    if (S.powerSave) {  // gets the tag out of the long-term sleep
        S.powerSave = false;
        S.lastContact = S.unpairedSince = up();
        if (!S.paired) {
            S.noSignal = false;
            uiShowPairing();
        }
    }
}

static void sleepFor(uint32_t ms) {
    const uint32_t part = 12UL * 3600 * 1000;
    printf("sleep %lu ms\n", ms);
    static uint64_t burst;  // until then further presses belong to the one that was reported
    uint64_t end = upMs() + ms, now;
    while ((now = upMs()) < end) {
        boardSleep(end - now < part ? end - now : part);
        uint8_t by = boardWoken();
        if (!by || upMs() < burst) continue;
        burst = upMs() + FOLLOW_UP_S * 1000;
        woken(by);
        return;
    }
    if (!(S.pend & P_WAKE)) S.wake = WAKE_TIMER;  // a press the AP has not heard of yet is kept
}

// ---- measurements -----------------------------------------------------------------------------------------------
static uint16_t readBattery(void) {
    getVoltage();
    return batteryVoltage;
}

// With the receiver on: about 10 mA
static uint16_t readLoaded(void) {
    netRadioOn(S.channel ? S.channel : kChannels[0]);
    delay(3);
    uint16_t mv = readBattery();
    netRadioOff();
    return mv;
}

static uint8_t readSupply(void) {
    S.battery = readBattery();
    S.loaded = readLoaded();
    if (S.loaded < LOAD_EMPTY_MV) {  // twice, or it was only a dip
        delay(500);
        S.loaded = readLoaded();
    }
    getTemperature();
    S.temp = temperature;
    S.battAt = up() + BATT_PERIOD;
    printf("supply: %d mV, %d mV with the radio on, %d C\n", S.battery, S.loaded, S.temp);
    return S.supply = S.loaded < LOAD_EMPTY_MV ? SUPPLY_EMPTY : S.loaded < LOAD_UPDATE_MV ? SUPPLY_NO_UPDATES : SUPPLY_OK;
}

static void waitForBattery(void) {
    do sleepFor(EMPTY_SLEEP_MS);
    while (readLoaded() < LOAD_REVIVE_MV);
    reboot();
}

// ---- pairing ----------------------------------------------------------------------------------------------------
static const char kAlpha[] = "abcdefghijkmnpqrstuvwxyz";  // 24 letters, no l or o

static int alphaIndex(char c) { return strchr(kAlpha, c) - kAlpha; }

static char luhnCheck(const char *s, int n) {  // check letter (Luhn mod 24): the web page catches typing errors with it
    int factor = 2, sum = 0;
    while (n--) {
        int add = factor * alphaIndex(s[n]);
        factor = 3 - factor;
        sum = (sum + add / 24 + add % 24) % 24;
    }
    return kAlpha[(24 - sum) % 24];
}

static void makeCode(char *code) {
    uint8_t r;
    for (int n = 0; n < CODE_DATA;) {
        boardRandom(&r, 1);
        if (r < 240) code[n++] = kAlpha[r % 24];
    }
    code[CODE_DATA] = luhnCheck(code, CODE_DATA);
}

static void nfcPairText(bool withCode) {  // hold a phone against the tag to get the code
    char t[48] = "OEPL2:";
    if (!S.nfcAddr) return;
    macText(t + 6, mSelfMac, false);
    if (withCode) sprintf(t + 22, ":%.4s-%.4s-%.4s-%.4s", S.code, S.code + 4, S.code + 8, S.code + 12);
    nfcWriteText(t);
}

static uint32_t powerSave(void) {
    printf("no network for too long: sleeping, refresh %d\n", S.week);
    ledStop(LED_SAVING);
    S.powerSave = true;
    S.epdOff = !tag.uicrValid;  // one try every day, even after earlier trouble
    imageForget();
    uiShowSleeping();
    S.week++;
    return PS_PERIOD_MS;
}

// one JOIN_REQ and a short listen. 1: a coordinator is waiting for the code, 2: paired
static int joinAttempt(uint8_t ch) {
    struct Frame f;
    netRadioOn(ch);
    netSendJoinReq(setupActive() ? 0 : tag.OEPLtype, FW_VERSION2, epd->Xres, epd->Yres, uiColors(), S.joinRejects,
                   setupActive() ? JOIN_FLAG_SETUP : 0, tag.model);
    uint32_t t = millis();
    while (netReceive(&f, t, 30)) {
        if (f.type == MSG_JOIN_WAIT) {
            printf("join: a coordinator on channel %d is waiting for the code\n", ch);
            return 1;
        }
        if (f.type != MSG_JOIN_ACCEPT) continue;
        if (!netOpen(&f, S.kp, setupActive() ? KEYID_SETUP : KEYID_PAIR) || f.len < 28) {
            S.joinRejects++;
            printf("join: accept does not verify (wrong code entered?)\n");
            return 1;
        }
        memcpy(keyRec.key, f.body, 16);
        memcpy(keyRec.coord, f.body + 16, 8);
        keyRec.channel = f.body[24];
        keyRec.interval = rd16(f.body + 25);
        if (!kvPut(KV_KEY, &keyRec, sizeof(keyRec))) {
            printf("join: storing the key failed\n");
            return 1;
        }
        kvPut(KV_CODE, 0, 0);  // the pairing code is used up
        return 2;
    }
    return 0;
}

static void startRun(void) {
    S.paired = true;
    S.channel = keyRec.channel;
    S.interval = keyRec.interval ? keyRec.interval : 30;
    S.renderDone = 0xFFFFFFFF;
    S.nfcStatus = 0xFF;
    S.lastContact = up();
}

static uint32_t pairStep(void) {
    int r = 0;
    if (S.lockedCh) {
        r = joinAttempt(S.lockedCh);
        if (r != 2 && ++S.lockedCycles > 200) S.lockedCh = 0;  // 10 minutes without the code
    } else {
        for (int i = 0; i < 4 && !r; i++) {
            r = joinAttempt(kChannels[i]);
            if (r == 1) {
                S.lockedCh = kChannels[i];
                S.lockedCycles = 0;
            }
        }
    }
    netRadioOff();
    if (r == 2) {
        printf("join: PAIRED, channel %d, interval %d s\n", keyRec.channel, keyRec.interval);
        startRun();
        S.flags |= CI_PAIRED;
        S.showPaired = !setupActive();  // after the first check-in: a refresh takes long, and the user is waiting at the coordinator
        S.pend = P_ALL;
        boardBlink(17);  // green
        nfcPairText(false);
        memset(S.code, 0, sizeof(S.code));
        memset(S.kp, 0, sizeof(S.kp));
        return 0;
    }
    S.cycles++;
    if (due(S.unpairedSince + PS_UNPAIRED_S)) return powerSave();
    return S.lockedCh ? 3000 : S.cycles < 60 ? 10000 : S.cycles < 120 ? 60000 : 600000;
}

// ---- access points ----------------------------------------------------------------------------------------------
// DISCOVER on every channel; the AP with the best round trip (the weaker of the two directions) wins
static bool scan(void) {
    struct Frame f;
    uint8_t ka[16], bestKa[16], bestAp[8], bestCh = 0;
    int8_t best = -128;
    for (int i = 0; i < 4; i++) {
        netRadioOn(kChannels[i]);
        uint32_t ctr = netSendDiscover(), t = millis();
        while (netReceive(&f, t, 60)) {
            if (f.type != MSG_AP_HERE) continue;
            deriveKa(keyRec.key, f.src, ka);
            if (!netOpen(&f, ka, KEYID_TAG) || f.len < 7 || rd32(f.body) != ctr) continue;
            int8_t there = f.body[5], score = there < f.rssi ? there : f.rssi;
            printf("scan: channel %d, we hear %d dBm, it hears %d dBm\n", f.body[4], f.rssi, there);
            if (score <= best) continue;
            best = score;
            bestCh = f.body[4];
            memcpy(bestAp, f.src, 8);
            memcpy(bestKa, ka, 16);
            S.lqi = f.lqi;
        }
    }
    netRadioOff();
    if (!bestCh) return false;
    if (S.haveAp && !memcmp(bestAp, S.ap, 8)) {
        S.apScore = best;
    } else if (!S.haveAp || best >= S.apScore + 3) {  // move only for a clearly better one
        memcpy(S.ap, bestAp, 8);
        memcpy(S.ka, bestKa, 16);
        S.apScore = best;
        S.channel = bestCh;
        S.identPending = true;
        if (keyRec.channel != bestCh) {
            keyRec.channel = bestCh;
            kvPut(KV_KEY, &keyRec, sizeof(keyRec));
        }
    }
    printf("ap: channel %d, round trip %d dBm\n", S.channel, S.apScore);
    return true;
}

// ---- check-in ---------------------------------------------------------------------------------------------------
static void redraw(void) {
    if (!imageRec.id) return;
    S.diagUntil = 0;  // (a new image ends the diagnostics screen)
    uiDrawImage();
    S.showPaired = S.checkIcons = false;
}

static void showPaired(void) {
    if (!S.showPaired) return;
    S.showPaired = false;
    uiShowPaired();
}

static void lostAp(void) {
    if (S.noSignal || !due(S.lastContact + NOSIG_S)) return;
    printf("no access point for %lu s\n", up() - S.lastContact);
    S.noSignal = true;
    if (imageRec.id) redraw();
    else uiShowNoAp();
}

static void doImage(const struct Frame *f) {
    struct ImageReq r;
    uint16_t seq = rd16(f->body + 6);
    r.id = rd32(f->body + 11);
    r.size = rd32(f->body + 15);
    r.type = f->body[19];
    r.flags = f->body[20];
    printf("cmd: image %lu, type %02x, %lu bytes, flags %02x\n", r.id, r.type, r.size, r.flags);
    if (r.type == DT_FW && (S.supply != SUPPLY_OK || readBattery() < LOAD_UPDATE_MV)) {  // (the radio is on)
        printf("ota: refused, the battery is too low\n");
        S.battAt = up();  // the next check-in tells why
        S.ackSeq = seq;
        S.flags |= CI_OTA_REJECT;
        S.soon = 1;
        return;
    }
    if (r.type != DT_FW && r.id == imageRec.id) {  // on the screen already (the confirming check-in was lost)
        S.ackSeq = seq;
        return;
    }
    bool ok = imageFetch(&r);
    netRadioOff();
    if (ok) S.interval = 0;  // report at once
    else S.soon = 10;        // a failed fetch (out of memory, AP gone) waits a little: at once, the same command
                             // came straight back and failed again, several times a second
    if (r.type == DT_NFC) {
        S.nfcLen = r.size;
        S.nfcStatus = ok ? nfcWrite(0, SF_AUX, r.size) : (uint8_t)NFC_XFER;
        if (ok) S.ackSeq = seq;  // done, however the writing went: the status tells
        return;
    }
    if (!ok) {
        S.flags |= CI_XFER_FAIL;
        return;
    }
    S.ackSeq = seq;
    if (r.type == DT_FW) {
        uint8_t c = otaCheck(r.size, r.flags & IMG_FORCE);
        printf("ota: check %d\n", c);
        if (c == OTA_OK) {
            S.flags |= CI_OTA_APPLY;
            S.otaPending = 1;
            S.otaSize = r.size;
        } else if (c != OTA_SAME)
            S.flags |= CI_OTA_REJECT;
        return;
    }
    S.epdOff = !tag.uicrValid;  // a new image is a new chance for a display that failed
    S.epdFails = 0;
    if (!(r.flags & IMG_NO_DRAW)) redraw();
    S.renderDone = r.id;
}

static uint8_t *tlv(uint8_t *p, uint8_t type, uint8_t len, const void *v) {
    *p++ = type;
    *p++ = len;
    memcpy(p, v, len);
    return p + len;
}

// flags, then only what the AP has not had yet
static uint8_t buildBody(uint8_t *b, bool *withRssi) {
    uint8_t *p = b, t[4];
    *p++ = S.flags | (S.epdFault ? CI_EPD_FAULT : 0) | (S.epdOff ? CI_EPD_OFF : 0) | (S.lowBatt ? CI_LOW_BATT : 0);
    if (S.epdFault) p = tlv(p, 0x01, 1, &S.epdFault);
    if (!S.sentValid || S.interval != S.intervalSent) p = tlv(p, 0x02, 2, &S.interval);
    if (S.pend & P_CAPS) {
        t[0] = 0x01 | 0x20 | (S.nfcAddr ? 0x10 : 0);
        p = tlv(p, 0x04, 1, t);
    }
    if (S.pend & P_WAKE) {
        t[0] = S.wake;
        t[1] = S.resetReason;
        t[2] = S.button;
        p = tlv(p, 0x05, S.wake == WAKE_GPIO ? 3 : 2, t);
    }
    if (S.pend & P_LED) p = tlv(p, 0x0A, 1, &S.led);
    if (S.renderDone != 0xFFFFFFFF) p = tlv(p, 0x06, 4, &S.renderDone);
    if (S.nfcStatus != 0xFF) {
        t[0] = S.nfcStatus;
        wr16(t + 1, S.nfcLen);
        p = tlv(p, 0x07, 3, t);
    }
    if (S.pend & P_BATT) {
        wr16(t, S.battery);
        t[2] = S.temp;
        p = tlv(p, 0x10, 3, t);
        wr16(t, S.loaded);
        t[2] = S.supply;
        p = tlv(p, 0x08, 3, t);
    }
    int d = S.rssi - S.rssiSent;
    *withRssi = !S.sentValid || d >= 3 || d <= -3;
    if (*withRssi) {
        t[0] = S.rssi;
        t[1] = S.lqi;
        p = tlv(p, 0x11, 2, t);
    }
    if (!S.sentValid || imageRec.id != S.imageSent) p = tlv(p, 0x12, 4, &imageRec.id);
    if (S.pend & P_FW) {
        wr16(t, FW_VERSION2);
        p = tlv(p, 0x13, 2, t);
    }
    if (!S.sentValid || S.ackSeq != S.ackSent) p = tlv(p, 0x14, 2, &S.ackSeq);
    p = setupTlv(p);
    return p - b;
}

static void command(const struct Frame *f) {
    uint16_t seq = rd16(f->body + 6);
    uint8_t cmd = f->body[10], n = f->len, all0 = 0, allF = 0xFF;
    const uint8_t *a = f->body + 11;
    if (S.supply == SUPPLY_EMPTY || S.storage || S.bootCmd) return;  // the last check-in: the command waits for a new battery; while confirming
    if (cmd != 1 && seq && seq == S.ackSeq) return;  // carried out already
    if (!cmd) return;
    if (cmd == 1) {
        if (n >= 21) doImage(f);
        return;
    }
    printf("cmd: %d\n", cmd);
    switch (cmd) {
        case 2:  // UNPAIR
            kvPut(KV_KEY, 0, 0);
            kvPut(KV_CODE, 0, 0);
            reboot();
            break;
        case 3:
            reboot();
            break;
        case 4:  // CHANNEL
            if (n >= 12 && a[0] >= 11 && a[0] <= 26) {
                keyRec.channel = S.channel = a[0];
                kvPut(KV_KEY, &keyRec, sizeof(keyRec));
                S.haveAp = false;
            }
            break;
        case 5:  // USE_AP(mac, channel)
            if (n >= 20 && a[8] >= 11 && a[8] <= 26) {
                memcpy(S.ap, a, 8);
                deriveKa(keyRec.key, S.ap, S.ka);
                S.channel = a[8];
                S.identPending = true;
            }
            break;
        case 6:  // IDENTIFY
            S.identPending = true;
            break;
        case 7:  // SCAN
            S.scanAt = up();
            break;
        case 8:  // SET_MAC: the key stays
            if (n < 19) break;
            for (int i = 0; i < 8; i++) all0 |= a[i], allF &= a[i];
            if (all0 && allF != 0xFF) {
                memcpy(setRec.mac, a, 8);
                if (kvPut(KV_SETTINGS, &setRec, sizeof(setRec))) reboot();
            }
            break;
        case 10:  // REDRAW(icons)
            if (n >= 12) {
                bool ns = S.noSignal, lb = S.lowBatt;
                S.noSignal |= a[0] & 1;
                S.lowBatt |= (a[0] & 2) != 0;
                netRadioOff();
                redraw();
                S.noSignal = ns;
                S.lowBatt = lb;
            }
            break;
        case 11:  // MEASURE: the check-in after this one has the values
            S.battAt = up();
            break;
        case 12:  // LED(time, flashes)
            ledCommand(a, n - 11);
            break;
        case 13:  // STORAGE: confirmed by the next check-in, then storageMode()
            S.storage = true;
            break;
        case 15:  // DIAG([seconds]): drawn after this check-in
            S.diagPending = true;
            S.diagSecs = n >= 13 ? rd16(a) : 0;
            break;
        case 14:  // BOOT_UPDATE: confirmed by the next check-in, then bootCommand()
            if (bootCarried()) S.bootCmd = true;
            bootHalt = n >= 12 ? a[0] : 0;  // BOOT_TEST builds only: where to stop
            break;
        case 16:  // SETUP(op step args): a tag in setup mode only; the work follows this check-in (setupRun)
            setupCommand(a, n - 11);
            break;
        case 17:  // LABEL(op step args): stage or write the label block (model code, type name), write-once
            labelCommand(a, n - 11);
            break;
        case 20:  // BATTERY(type): kept in the settings; the battery check right after this uses it (icon, report)
            if (n - 11 >= 1 && a[0] < BATT_TYPES) {
                setRec.batt = a[0];
                if (kvPut(KV_SETTINGS, &setRec, sizeof(setRec))) printf("battery: type %d\n", a[0]);
                S.battAt = up();
            }
            break;
        case 18:  // NAME(name): 0-20 printable ASCII, empty clears it; anything else is ignored
            if (n - 11 <= 20) {
                uint8_t len = n - 11, i = 0;
                while (i < len && a[i] >= 0x20 && a[i] < 0x7F) i++;
                if (i == len && (len ? kvPut(KV_NAME, a, len) : kvPut(KV_NAME, 0, 0))) {
                    memcpy(S.name, a, len);
                    S.name[len] = 0;
                    S.nameRedraw = true;
                    printf("name: '%s'\n", S.name);
                }
            }
            break;
    }
    S.ackSeq = seq;
    S.soon = cmd == 11 || cmd == 16 || cmd == 17 ? 1 : 5;
}

static bool checkin(void) {
    struct Frame f;
    uint8_t body[64], token[8];
    netRadioOn(S.channel);
    for (int attempt = 0; attempt < 3; attempt++) {
        bool withRssi;
        uint8_t n = buildBody(body, &withRssi), got = 0;
        uint32_t ctr = netSeal(MSG_CHECKIN, S.ap, S.ka, KEYID_TAG, body, n, token);
        bool sent = netSendSealed();
        uint32_t t = millis(), us = micros();
        while (!got && netReceive(&f, t, 40)) {
            if (memcmp(f.src, S.ap, 8)) continue;
            if (f.type == MSG_ACK && f.len >= 8 && !memcmp(f.body, token, 8)) got = 2;
            if (f.type == MSG_REPLY && netOpen(&f, S.ka, KEYID_TAG) && f.len >= 11 && rd32(f.body) == ctr) got = 1;
        }
        if (!got) {
            printf("ci: %s (counter %lx)\n", sent ? "no answer" : "channel busy", ctr);
            continue;
        }
        us = micros() - us;
        if (withRssi) S.rssiSent = S.rssi;  // the AP has everything this check-in carried
        S.rssi = f.rssi;
        S.lqi = f.lqi;
        S.lastContact = up();
        S.intervalSent = S.interval;
        S.ackSent = S.ackSeq;
        S.imageSent = imageRec.id;
        S.pend = 0;
        S.sentValid = true;
        S.renderDone = 0xFFFFFFFF;
        S.nfcStatus = 0xFF;
        S.flags = 0;
        setupSent();
        printf("ci: %s after %lu us, attempt %d, %d dBm, lqi %d\n", got == 2 ? "ack" : "reply", us, attempt + 1, f.rssi, f.lqi);
        if (got == 2) {
            if (f.len >= 9) S.apRssi = f.body[8];
        } else {
            S.interval = rd16(f.body + 4);
            uint16_t lo = setupActive() ? SETUP_INTERVAL_MIN : 5;
            if (S.interval < lo) S.interval = lo;
            if (S.interval > MAX_INTERVAL) S.interval = MAX_INTERVAL;
            S.apRssi = f.body[8];
            struct Frame c = f;  // the frame's buffer goes back to the radio with the first frame of a transfer
            uint8_t copy[64];
            c.len = f.len < sizeof(copy) ? f.len : sizeof(copy);
            memcpy(copy, f.body, c.len);
            c.body = copy;
            command(&c);
        }
        netRadioOff();
        return true;
    }
    netRadioOff();
    return false;
}

// STORAGE and BOOT_UPDATE: the check-in with the new ackSeq first, at most 3, 1 s apart. An ACK counts as well as a REPLY
static void confirm(void) {
    for (int i = 0; i < 3; i++) {
        if (checkin()) break;
        delay(1000);
    }
}

// BOOT_UPDATE: after the confirmation, and only with a supply good enough for a firmware update. A new identify tells how it went
static void bootCommand(void) {
    printf("boot: confirming\n");
    confirm();
    S.bootCmd = false;
    uint8_t state = bootState();
    if (state == BOOT_CURRENT) bootLast = BOOT_R_NOT_NEEDED;
    else if (state == BOOT_UNKNOWN) bootLast = BOOT_R_UNKNOWN;  // refused: what is there may not be a bootloader this firmware can replace
    else if (S.supply != SUPPLY_OK || readLoaded() < LOAD_UPDATE_MV) bootLast = BOOT_R_LOW_BATT;
    else bootUpdate();
    printf("boot: state %d, result %d\n", state, bootLast);
    S.identPending = true;
}

// STORAGE: tell the AP, forget the network, leave the screen white, and stay off until the battery comes out
static void storageMode(void) {
    printf("storage: confirming\n");
    ledStop(LED_OFF);
    confirm();  // the key is needed for it, so this comes first
    printf("storage: forgetting the pairing\n");
    kvPut(KV_KEY, 0, 0);
    kvPut(KV_CODE, 0, 0);  // a new code at the next start
    kvPut(KV_ICONS, 0, 0);
    kvPut(KV_NAME, 0, 0);  // storage mode clears the tag's name too (spec/06)
    S.name[0] = 0;
    if (setRec.batt) {     // and the battery type (spec/06)
        setRec.batt = 0;
        kvPut(KV_SETTINGS, &setRec, sizeof(setRec));
    }
    imageForgetAll();
    memset(&keyRec, 0, sizeof(keyRec));
    memset(S.ka, 0, sizeof(S.ka));
    S.paired = false;
    for (int i = 0; i < 2; i++) uiShowBlank();  // the only refresh there is is a full one
    printf("storage: off until the power is removed\n");
    boardOff();
}

static uint32_t runStep(void) {
    if (!S.haveAp || due(S.scanAt)) {
        S.haveAp = scan() || S.haveAp;
        S.scanAt = up() + SCAN_PERIOD;
        if (!S.haveAp) {
            if (S.noAp < 255) S.noAp++;
            uint32_t ms = S.noAp <= 5 ? 60000 : S.noAp <= 10 ? 300000 : 600000;
            printf("scan: no access point, next try in %lu s\n", ms / 1000);
            if (due(S.lastContact + PS_NOAP_S)) return powerSave();
            lostAp();
            return ms;
        }
        S.noAp = 0;
    }
    if (S.identPending && identSend()) S.identPending = false;
    if (checkin()) {
        if (S.storage) storageMode();  // does not return
        if (S.bootCmd) {
            bootCommand();
            return 1000;  // the identify with the result
        }
        S.misses = 0;
        if (S.noSignal) {
            S.noSignal = false;
            S.showPaired = !imageRec.id;
            redraw();
        }
        if (S.interval && S.checkIcons) {
            uint8_t icons = 0;
            S.checkIcons = false;
            kvGet(KV_ICONS, &icons, 1);
            if (imageRec.id && icons != uiIcons()) redraw();
        }
        if (S.interval) showPaired();  // 0: there is something to report first
        setupRun();                                  // setup mode: a step's drawing, writing or reboot
        if (S.otaPending == 2) otaApply(S.otaSize);  // returns only when it fails
        if (S.otaPending) S.otaPending = 2;          // the next check-in reports it first
        if (!S.interval) return 0;
    } else if (++S.misses >= 3) {
        S.haveAp = false;
        S.misses = 0;
        return 0;
    }
    uint32_t s = S.soon ? S.soon : S.interval;
    S.soon = 0;
    if (S.misses) {
        if (s > MISS_RETRY_S) s = MISS_RETRY_S;  // the interval itself stays
        lostAp();
    }
    return s * 1000;
}

// ---- diagnostics screen -----------------------------------------------------------------------------------------
// Shown on DIAG or three phone taps, between check-ins; then the picture comes back (or the screen the tag had without one)
static uint32_t diagStep(uint32_t ms) {
    if (S.nameRedraw && !S.powerSave) {  // a new name: on the status screen at once (a picture or diagnostics: later)
        S.nameRedraw = false;
        if (S.paired && !imageRec.id && !S.diagUntil && !S.diagPending) {
            netRadioOff();
            if (S.noSignal) uiShowNoAp();
            else uiShowPaired();
        }
    }
    if (S.diagPending && !S.powerSave) {
        S.diagPending = false;
        netRadioOff();
        uiShowDiag();
        S.diagUntil = up() + (S.diagSecs ? S.diagSecs : DIAG_DEFAULT_S);
        if (!S.diagUntil) S.diagUntil = 1;
    }
    if (!S.diagUntil) return ms;
    if (due(S.diagUntil)) {
        S.diagUntil = 0;
        if (imageRec.id) redraw();
        else if (!S.paired) uiShowPairing();
        else if (S.noSignal) uiShowNoAp();
        else uiShowPaired();
        return ms;
    }
    uint32_t left = (S.diagUntil - up()) * 1000;
    return ms && ms > left ? left : ms;
}

// ---- start ------------------------------------------------------------------------------------------------------
static bool blankMac(const uint8_t *m) {
    uint8_t all0 = 0, allF = 0xFF;
    for (int i = 0; i < 8; i++) all0 |= m[i], allF &= m[i];
    return !all0 || allF == 0xFF;
}

// Every 4 hours, paired or not
static void checkSupply(void) {
    readSupply();
    S.pend |= P_BATT;
    if (S.supply == SUPPLY_EMPTY) {
        printf("supply: empty, switching off\n");
        ledStop(LED_SAVING);
        if (S.paired && S.haveAp) checkin();  // the last one, tells why it goes quiet
        waitForBattery();
    }
    if (S.lowBatt ? S.battery >= BATT_LOW_MV + BATT_LOW_HYST : S.battery < BATT_LOW_MV) {
        S.lowBatt = !S.lowBatt;
        if (S.lowBatt) ledStop(LED_SAVING);
        if (S.paired && !S.powerSave) redraw();
    }
}

static void flashFailed(void) {  // without it no message counter, so nothing may be sent. A press tries again
    uiShowNoFlash();
    sleepFor(EMPTY_SLEEP_MS);
    reboot();
}

static void start(void) {
    uint32_t seed;
    memset(&S, 0, sizeof(S));
    approtectBoot();
    S.wake = WAKE_BOOT;
    S.flags = CI_BOOT;
    S.pend = P_ALL;
    identifyTagInfo();
    S.epdOff = !tag.uicrValid;
    boardPorts();
    S.resetReason = boardResetReason();
    if (readSupply() == SUPPLY_EMPTY) waitForBattery();  // before anything is written: an empty battery makes the tag start over and over
    if (!sfOn()) {
        printf("flash: no chip, id %06lx\n", sfId());
        flashFailed();
    }
    kvInit();
    boardGetOwnMac(mSelfMac);
    if (!kvGet(KV_SETTINGS, &setRec, sizeof(setRec))) memset(&setRec, 0, sizeof(setRec));
    if (setRec.batt >= BATT_TYPES) setRec.batt = 0;
    {
        int len = kvGet(KV_NAME, S.name, 20);  // the tag's own name (spec/06): printable ASCII, else none
        if (len < 0 || len > 20) len = 0;
        for (int i = 0; i < len; i++)
            if (S.name[i] < 0x20 || S.name[i] > 0x7E) len = 0;
        S.name[len] = 0;
    }
    if (!blankMac(setRec.mac)) memcpy(mSelfMac, setRec.mac, 8);
    bool setup = setupEnter();  // an empty or unknown infopage: setup mode, with its own MAC (spec/14)
    boardRandom((uint8_t *)&seed, 4);
    radioSeed(seed);
    uint16_t epoch = storeNextEpoch();
    if (!epoch) {
        printf("flash: the message counter cannot be stored\n");
        flashFailed();
    }
    netCtr = (uint32_t)epoch << 16;
    imageInit();
    nfcDetect();
    printf("type %02x, %dx%d, flash %06lx %lu KB, %lu sectors for images, nfc %02x, epoch %lu, MAC %02X%02X%02X%02X%02X%02X%02X%02X\n", tag.OEPLtype, epd->Xres,
           epd->Yres, sfId(), sfSize() / 1024, imageRingSectors(), S.nfcAddr, netCtr >> 16, mSelfMac[7], mSelfMac[6], mSelfMac[5], mSelfMac[4], mSelfMac[3],
           mSelfMac[2], mSelfMac[1], mSelfMac[0]);
    S.lowBatt = S.battery < BATT_LOW_MV;
    S.unpairedSince = up();
    if (kvGet(KV_KEY, &keyRec, sizeof(keyRec))) {
        startRun();
        S.showPaired = !imageRec.id && !setup;
        S.checkIcons = !setup;
        printf("paired, channel %d\n", S.channel);
        return;
    }
    if (setup) {  // the fixed setup code: the coordinator answers only when the user picked this tag
        memcpy(S.code, SETUP_CODE, CODE_LEN);
        deriveKp(S.code, mSelfMac, S.kp);
        return;
    }
    if (imageRec.id) imageForget();  // from before it was unpaired: the pairing code takes its place on the screen
    if (kvGet(KV_CODE, S.code, CODE_LEN) != CODE_LEN) {
        makeCode(S.code);
        kvPut(KV_CODE, S.code, CODE_LEN);
    }
    printf("pairing code: %.4s-%.4s-%.4s-%.4s\n", S.code, S.code + 4, S.code + 8, S.code + 12);
    deriveKp(S.code, mSelfMac, S.kp);
    nfcPairText(true);
    uiShowPairing();
}

#ifdef SELF_TEST
void selfTest(void);
#endif
#ifdef WAKE_TEST
void wakeTest(void);
#endif

void setup() {
    SCB->VTOR = APP_BASE;  // this firmware's interrupts, whatever page 0 holds (the stub, or a bootloader just written)
    wdt30s();
#ifndef QUIET
    Serial.begin(115200);
#endif
    printf("\nOEPL2 " BUILD_NAME " %04x\n", FW_VERSION2);
    setupBatteryVoltage();
    setupTemperature();
}

void loop() {
#ifdef SELF_TEST
    selfTest();
#endif
    start();
#ifdef WAKE_TEST
    wakeTest();
#endif
    while (1) {
        wdt30s();
        if (S.powerSave || due(S.battAt)) checkSupply();
        uint32_t ms = S.powerSave ? powerSave() : S.paired ? runStep() : pairStep();
        ms = diagStep(ms);
        setupBlink();
        if (ms) sleepFor(ms);
    }
}
