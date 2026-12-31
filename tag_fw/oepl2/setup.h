// Setup mode (OEPL2_Protocol spec/14, draft): a tag whose infopage (UICR CUSTOMER) is empty or unknown pairs with the
// fixed setup code, and the coordinator walks the user through writing a working infopage.
#pragma once
#include <stdint.h>

#define SETUP_CODE "setupsetupsetup"  // public, on purpose: what protects the network is the user-armed window
#define KEYID_SETUP 3
#define JOIN_FLAG_SETUP 0x02
#define SETUP_INTERVAL_MIN 3  // s, while in setup mode

enum { SETUP_OP_PROBE = 0x01, SETUP_OP_TEST_CARD = 0x03, SETUP_OP_BLINK = 0x04, SETUP_OP_WATCH_PINS = 0x06, SETUP_OP_INFO_STAGE = 0x07, SETUP_OP_INFO_COMMIT = 0x08, SETUP_OP_INFO_SELFTEST = 0x09,
       SETUP_OP_ABORT = 0x0A };
enum { SETUP_BUSY, SETUP_DONE, SETUP_FAILED };
enum { SETUP_E_NONE, SETUP_E_ARGS, SETUP_E_NOT_BLANK, SETUP_E_CRC, SETUP_E_WRITE, SETUP_E_DISPLAY, SETUP_E_NOT_STAGED,
       SETUP_E_UNKNOWN_OP, SETUP_E_INVALID, SETUP_E_BATTERY };

bool setupEnter(void);                       // at start, after kvInit(): true = setup mode (mSelfMac is the setup MAC)
bool setupActive(void);
void setupCommand(const uint8_t *a, uint8_t n);  // command 16: op step args
uint8_t *setupTlv(uint8_t *p);               // CHECKIN TLV 0B, while there is news
uint8_t setupReport(uint8_t *p);             // identify TLV 14's sub-TLVs after STOCK and USED (PROBE's results)
void setupSent(void);                        // a check-in with it was answered
void setupRun(void);                         // after an answered check-in: the step's work (drawing, writing, reboot)
void labelCommand(const uint8_t *a, uint8_t n);  // command 17 LABEL: the label block, in normal operation
void setupBlink(void);                       // the setup cadence on tags with an LED
void approtectBoot(void);                    // at every start: debug access as UICR.APPROTECT says (newer chip revisions)
