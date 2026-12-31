// What the tag's board has besides display, flash and radio: buttons, NFC field detect, LEDs, sleep
#include "board.h"

#include <Arduino.h>

#include "../hal/Newton_M3_nRF52811/HAL_Newton_M3.h"
#include "../include/wdt.h"
#include "spiflash.h"

static volatile uint8_t mWoken, mButton;
static volatile uint32_t mWokenAt;  // ms

// Buttons are numbered as in OEPL1: 1 and 2 are the tag's own, 3 to 10 the ones described in the UICR
template <int N>
static void buttonWake(void) {
    if (!mWoken) {
        mWoken = WAKE_GPIO;
        mButton = N;
        mWokenAt = millis();
    }
    resettimer();
}

static void (*const kAdded[8])(void) = {buttonWake<3>, buttonWake<4>, buttonWake<5>, buttonWake<6>,
                                        buttonWake<7>, buttonWake<8>, buttonWake<9>, buttonWake<10>};

static bool added(int i) { return (tag.customSetup.buttons & 1 << i) && (tag.customSetup.buttonMode[i] & 3); }

uint16_t boardButtons(void) {
    uint16_t m = tag.buttonCount > 1 ? 3 : tag.buttonCount || tag.boardType == NRF_BOARDTYPE_PEGHOOK ? 1 : 0;
    for (int i = 0; i < 8; i++)
        if (added(i)) m |= 4 << i;
    return m;
}

static void nfcWake(void) {
    if (!mWoken) {
        mWoken = WAKE_NFC;
        mWokenAt = millis();
    }
    resettimer();
}

#ifdef WAKE_TEST
void boardFakePhone(void) { nfcWake(); }
#endif

void boardPorts(void) {
    static const uint8_t leds[3] = {LED_RED, LED_GREEN, LED_BLUE};
    for (int i = 0; i < 3; i++) {
        digitalWrite(leds[i], tag.ledInverted ? LOW : HIGH);
        pinMode(leds[i], OUTPUT);
    }
    if (tag.boardType == NRF_BOARDTYPE_PEGHOOK) {
        pinMode(PEGHOOK_BUTTON, INPUT_PULLUP);
        pinWakeAttach(PEGHOOK_BUTTON, buttonWake<1>, false);
    } else {
        pinMode(BUTTON1, INPUT_PULLUP);
        pinMode(BUTTON2, INPUT_PULLUP);
        pinWakeAttach(BUTTON1, buttonWake<1>, false);
        pinWakeAttach(BUTTON2, buttonWake<2>, false);
    }
    for (int i = 0; i < 8; i++) {  // buttons added by the user, described in the UICR
        if (!added(i)) continue;
        bool low = tag.customSetup.buttonMode[i] & 1;
        pinMode(tag.customSetup.buttonPin[i], low ? INPUT_PULLUP : INPUT_PULLDOWN);
        pinWakeAttach(tag.customSetup.buttonPin[i], kAdded[i], !low);
    }
    pinMode(NFC_POWER, INPUT_PULLDOWN);
    pinMode(NFC_IRQ, INPUT_PULLDOWN);
    pinMode(EPD_POWER, OUTPUT);
    digitalWrite(EPD_POWER, LOW);
    pinWakeAttach(NFC_IRQ, nfcWake, true);
}

uint8_t boardButton(void) { return mButton; }

static bool pressed(uint8_t button) {
    if (button > 2) return digitalRead(tag.customSetup.buttonPin[button - 3]) == (tag.customSetup.buttonMode[button - 3] & 1 ? LOW : HIGH);
    return digitalRead(button == 2 ? BUTTON2 : tag.boardType == NRF_BOARDTYPE_PEGHOOK ? PEGHOOK_BUTTON : BUTTON1) == LOW;
}

// A contact that bounces, also when it is let go, is not a press: it has to be steady for 20 ms
static bool steady(uint8_t button) {
    uint32_t t = millis();
    if (t - mWokenAt > 50) return true;  // pressed while the tag was busy: too late to tell
    for (int n = 0; millis() - t < 80;) {
        n = pressed(button) ? n + 1 : 0;
        if (n >= 20) return true;
        delay(1);
    }
    return false;
}

uint8_t boardWoken(void) {
    static uint32_t field;  // when a phone was last noticed: it switches its field off and on all the time
    static bool phone;
    uint8_t w = mWoken;
    if (w == WAKE_GPIO && !steady(mButton)) w = WAKE_TIMER;
    if (w == WAKE_NFC) {
        if (phone && mWokenAt - field < NFC_QUIET_MS) w = WAKE_TIMER;
        phone = true;
        field = mWokenAt;
    }
    mWoken = 0;
    return w;
}

bool boardStirred(void) { return mWoken; }

bool boardSleep(uint32_t ms) {
    sfOff();
#ifndef QUIET
    delay(2);  // the last character
#endif
    if (!mWoken) sleepForMs(ms);
    wdt30s();
    sfOn();
#ifdef LED_TRACE
    ledTrace(ms);
#endif
    return !mWoken;
}

void boardOff(void) {
    sfOff();
#ifndef QUIET
    delay(2);
#endif
    __disable_irq();
    for (int i = 0; i < 32; i++) NRF_GPIO->PIN_CNF[i] &= ~GPIO_PIN_CNF_SENSE_Msk;  // a DETECT would wake it: buttons, NFC field
    NRF_GPIO->LATCH = 0xFFFFFFFF;
    while (1) {  // (with a debugger attached System OFF is only emulated)
        NRF_POWER->SYSTEMOFF = 1;
        __DSB();
        __WFE();
    }
}

void boardRandom(uint8_t *out, uint32_t n) {
    NRF_RNG->CONFIG = RNG_CONFIG_DERCEN_Msk;  // with bias correction
    NRF_RNG->TASKS_START = 1;
    while (n--) {
        NRF_RNG->EVENTS_VALRDY = 0;
        while (!NRF_RNG->EVENTS_VALRDY);
        *out++ = NRF_RNG->VALUE;
    }
    NRF_RNG->TASKS_STOP = 1;
}

void boardBlink(uint8_t pin) {
    if (!tag.hasLED) return;
    digitalWrite(pin, tag.ledInverted ? HIGH : LOW);
    delay(3);
    digitalWrite(pin, tag.ledInverted ? LOW : HIGH);
}

uint32_t boardResetRaw;

uint8_t boardResetReason(void) {
    uint32_t r = boardResetRaw = NRF_POWER->RESETREAS;
    NRF_POWER->RESETREAS = r;  // stays set until cleared
    printf("reset reason %lx\n", r);
    return r & (POWER_RESETREAS_DOG_Msk | POWER_RESETREAS_SREQ_Msk | POWER_RESETREAS_LOCKUP_Msk) ? 1 : 0;
}

extern "C" int _write(int file, char *ptr, int len) {
    (void)file;
#ifndef QUIET
    Serial.write((const uint8_t *)ptr, len);
#endif
    return len;
}

// The C library's own version never says no: the heap would run into the stack
extern "C" char __HeapBase[], __StackTop[];
extern "C" void *_sbrk(int n) {
    static char *end = __HeapBase;
    char *was = end;
    if (end + n > __StackTop - 3072) return (void *)-1;
    end += n;
    return was;
}
