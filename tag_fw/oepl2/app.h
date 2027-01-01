#pragma once
// Shared state of the OEPL2 firmware
#include <stdbool.h>
#include <stdint.h>

#include "store.h"

#ifndef FW_VER
#define FW_VER 0200          // OEPL2 firmware version, 4 hex digits
#endif
#define HEX2(x) 0x##x
#define HEX(x) HEX2(x)
#define FW_VERSION2 HEX(FW_VER)
#define BUILD_NAME "M3_UNIVERSAL"  // the tag type comes from the UICR, so there is one build for all

// Battery (main2.cpp; identify TLV 19). Under load (radio on): the chip itself works down to 1.7 V, the display and
// some flash chips do not
#define BATT_TYPES 2               // 0 primary cells, 1 NiMH (BATTERY, spec/06)
extern const uint16_t kBattLowMv[BATT_TYPES];  // at rest: the low-battery icon, per type
#define LOAD_UPDATE_MV 2200        // no firmware updates
#define LOAD_EMPTY_MV 2000         // switch off

struct State {
    bool paired, haveAp, identPending, powerSave;
    uint8_t channel;
    uint8_t ap[8], ka[16];     // the AP we talk to, our key with it
    int8_t apScore, rssi, apRssi;
    uint8_t lqi;
    uint8_t misses, noAp, lockedCh, joinRejects;
    uint16_t cycles, lockedCycles;
    char code[CODE_LEN];
    uint8_t kp[16];
    uint16_t interval, soon;
    uint32_t lastContact, unpairedSince, scanAt, battAt;  // uptime, seconds
    uint16_t ackSeq;           // last command carried out
    uint8_t flags;             // CI_* for the next check-in
    uint8_t pend;              // P_* still to report
    bool sentValid;            // what the AP was told last:
    uint16_t intervalSent, ackSent;
    uint32_t imageSent;
    int8_t rssiSent;
    uint32_t renderDone;       // image just drawn, 0xFFFFFFFF: nothing to report
    uint8_t wake, resetReason, button;
    uint8_t otaPending;
    uint32_t otaSize;
    uint16_t battery, loaded;  // mV: at rest, with the radio on
    uint8_t supply;            // SUPPLY_*
    int8_t temp;
    bool lowBatt, noSignal;    // icons on the screen
    bool showPaired;           // due after the next answered check-in: the screen may still have the pairing code, "sleeping", ...
    bool checkIcons;           // after a restart: the image may have icons on it that no longer apply
    uint8_t epdFault, epdFails;
    bool epdOff;
    uint8_t week;              // power-save refresh count: moves the text
    uint8_t nfcAddr;
    uint8_t nfcStatus;         // of the last write, 0xFF: nothing to report
    uint16_t nfcLen;
    uint8_t led;               // LED_*, as last changed
    bool storage;              // STORAGE received: confirm it, then go off
    bool bootCmd;              // BOOT_UPDATE received: confirm it, then update the bootloader
    bool diagPending;          // DIAG, or three phone taps: show the diagnostics screen
    uint16_t diagSecs;         // for this long, 0: DIAG_DEFAULT_S
    uint32_t diagUntil;        // uptime when the picture comes back, 0: not on the screen
    char name[21];             // the tag's own name (NAME, spec/06): printable ASCII, "" none; kept in KV_NAME
    bool nameRedraw;           // a new name: draw the status screen again (when it is on)
};
extern struct State S;
enum { P_CAPS = 1, P_WAKE = 2, P_BATT = 4, P_FW = 8, P_ALL = 15, P_LED = 16 };  // P_ALL: after boot; the LED is off then
extern struct KeyRec keyRec;
extern struct SetRec setRec;

struct ImageRec {              // an image in flash (KV_SLOT0..)
    uint32_t id, size;
    uint32_t owner;            // which key it came under: ids are only unique per network
    uint16_t sector, count;    // place in the ring
    uint16_t seq;
    uint8_t type, rsv;
};
extern struct ImageRec imageRec;  // the one on the screen; id 0: none

struct ImageReq {
    uint32_t id, size;
    uint8_t type, flags;
};
enum { DT_RAW1 = 0x20, DT_RAW2 = 0x21, DT_ZLIB = 0x30, DT_G5 = 0x31, DT_FW = 0xF1, DT_NFC = 0xE1 };
#define IMG_AUTH_ONLY 0x01
#define IMG_NO_DRAW 0x02
#define IMG_FORCE 0x04
#define ZLIB_WBITS 12  // window we have the memory for, twice

struct XferStats {
    uint32_t ms, bytes, requests, waits, badBlocks, parts, dups, rewrites, silent, slowest;
};
extern struct XferStats xfer;

void imageInit(void);
void imageForget(void);                     // none on the screen any more
void imageForgetAll(void);                  // and none in the ring
bool imageFetch(const struct ImageReq *r);  // radio on; into the ring (images), the staging area (firmware) or SF_AUX (NFC)
uint8_t imagePlanes(void);
uint32_t imagePlaneSize(void);
uint32_t imageRingSectors(void);

#define IMG_VIRTUAL 0x40000000u             // eepromRead() from here on: header and pixels of the current image, unpacked
bool imageOpen(void);
void imageClose(void);
bool imageReadError(void);

bool identSend(void);

enum { OTA_OK, OTA_SAME, OTA_OTHER_BUILD, OTA_BAD, OTA_NO_BOOTLOADER };
uint8_t otaCheck(uint32_t size, bool force);
void otaApply(uint32_t size);

// Bootloader update (bootupd.cpp): only on command 14. Identify TLV 13 state, and lastResult
enum { BOOT_CURRENT, BOOT_POSSIBLE, BOOT_UNKNOWN, BOOT_UNFINISHED };  // UNFINISHED: page 0 is the stub
enum { BOOT_R_DONE, BOOT_R_NOT_NEEDED, BOOT_R_LOW_BATT, BOOT_R_PROTECTED, BOOT_R_VERIFY, BOOT_R_UNKNOWN };
#define BOOT_VERSION 2  // of the bootloader carried ("OEPL-BOOT 2")
bool bootCarried(void);
uint8_t bootState(void);
uint8_t bootUpdate(void);
extern uint8_t bootLast, bootHalt;

uint8_t uiColors(void);  // how many the display has, with white
bool uiShowPairing(void);
bool uiShowPaired(void);
bool uiShowNoAp(void);
bool uiShowSleeping(void);
bool uiShowNoFlash(void);
bool uiShowBlank(void);  // white, also the other planes
bool uiShowDiag(void);   // MAC, firmware, battery, signal, AP, reset reason
bool uiShowTestCard(uint8_t pattern);  // setup mode: 0 border, numbered corners, UP, resolution, a bar per ink; 1 rulers
bool uiDrawImage(void);
uint8_t uiIcons(void);   // the icons that apply now: 1 no signal, 2 low battery

void macText(char *out, const uint8_t *mac, bool colons);
uint32_t up(void);  // seconds since boot
void reboot(void);
uint64_t upMs(void);
enum { SUPPLY_OK, SUPPLY_NO_UPDATES, SUPPLY_EMPTY };
enum { NFC_OK, NFC_NO_CHIP, NFC_IO, NFC_VERIFY, NFC_TOO_BIG, NFC_XFER };
enum { LED_OFF, LED_ON, LED_USER, LED_SAVING };  // time is up or told so, running, ended by a button or phone, no power for it
#define LED_FLASHES 7
#define LED_MAX_ON 15  // ms
void ledCommand(const uint8_t *args, uint32_t n);
void ledStop(uint8_t state);
void ledUser(void);
void nfcDetect(void);
uint8_t nfcReadId(uint8_t *block0);  // NTAG only: serial number, lock bytes, capability container. Returns the length
uint8_t nfcWrite(const uint8_t *buf, uint32_t flash, uint32_t len);
uint8_t nfcWriteText(const char *s);
