#pragma once
#include <stdbool.h>
#include <stdint.h>
enum { WAKE_TIMER = 0, WAKE_RF = 1, WAKE_GPIO = 2, WAKE_NFC = 3, WAKE_BOOT = 0xFF };
uint16_t boardButtons(void);  // the buttons this tag has: bit 0 is button 1
uint8_t boardButton(void);    // the last button that made boardWoken() return WAKE_GPIO
void boardPorts(void);         // LEDs, buttons, NFC: pins and wake sources
#define NFC_QUIET_MS 5000      // a phone counts again after it was away for this long
uint8_t boardWoken(void);      // debounced. WAKE_GPIO or WAKE_NFC when a button or a phone asked for attention, else WAKE_TIMER; clears it
bool boardStirred(void);       // boardWoken() has something to tell
void ledTrace(uint32_t ms);    // LED_TRACE: what the LED did in this sleep
bool boardSleep(uint32_t ms);  // false: woken early
void boardOff(void);           // System OFF without wake sources: only a reset or a new battery starts the tag again
void boardRandom(uint8_t *out, uint32_t n);
void boardBlink(uint8_t pin);
uint8_t boardResetReason(void);  // 0 power-on, 1 watchdog or software; call once
extern uint32_t boardResetRaw;   // RESETREAS as it was then
