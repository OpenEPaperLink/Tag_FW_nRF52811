// LED patterns (command 12): up to 7 flashes, each with a colour, a length of 1 to 15 ms and a pause after it, repeated for
// some time. They play while the tag sleeps between check-ins, not during a transfer or a display refresh. The CPU sleeps
// all along: the RTC times the pauses, and during a flash the PWM makes the colour by itself.
#include <Arduino.h>

#include "../hal/Newton_M3_nRF52811/HAL_Newton_M3.h"
#include "../include/wdt.h"
#include "app.h"
#include "board.h"

#define PWM_TOP 1000  // 16 kHz

struct Flash {
    uint16_t duty[3];  // red, green, blue
    uint8_t on;        // ms
    uint16_t pause;    // ms, after it
};
static struct Flash mFlash[LED_FLASHES];
static uint8_t mCount, mNext;  // no pattern: mCount 0
static bool mUserEnds;
static uint64_t mAt, mEnd;     // upMs() of the next flash, of the end of the pattern (0: none)

#ifdef LED_TRACE  // says after each sleep when the first flashes were
static uint32_t tFlashes, tWakes, tAt[16];
#endif

static void sleepTicks(uint32_t ticks) {  // of 32768 Hz
    uint32_t start = NRF_RTC0->COUNTER;
    initRTC0Ticks(ticks);
    while (((NRF_RTC0->COUNTER - start) & RTC_COUNTER_COUNTER_Msk) < ticks) {
        __WFE();
        __SEV();
        __WFE();
    }
}

static void flash(const struct Flash *f) {
    static uint16_t seq[4];  // read by the PWM itself: not on the stack
    static const uint8_t pins[3] = {LED_RED, LED_GREEN, LED_BLUE};
    uint16_t polarity = tag.ledInverted ? 0x8000 : 0;
    for (int i = 0; i < 3; i++) {
        seq[i] = f->duty[i] | polarity;
        NRF_PWM0->PSEL.OUT[i] = digitalPinToPin(pins[i]);
    }
    seq[3] = polarity;
    NRF_PWM0->PSEL.OUT[3] = 0xFFFFFFFF;  // not connected
    NRF_PWM0->MODE = PWM_MODE_UPDOWN_Up;
    NRF_PWM0->PRESCALER = PWM_PRESCALER_PRESCALER_DIV_1;
    NRF_PWM0->COUNTERTOP = PWM_TOP;
    NRF_PWM0->LOOP = 0;
    NRF_PWM0->DECODER = PWM_DECODER_LOAD_Individual << PWM_DECODER_LOAD_Pos | PWM_DECODER_MODE_RefreshCount << PWM_DECODER_MODE_Pos;
    NRF_PWM0->SEQ[0].PTR = (uint32_t)seq;
    NRF_PWM0->SEQ[0].CNT = 4;
    NRF_PWM0->SEQ[0].REFRESH = 0;
    NRF_PWM0->SEQ[0].ENDDELAY = 0;
    NRF_PWM0->ENABLE = PWM_ENABLE_ENABLE_Enabled;
    NRF_PWM0->TASKS_SEQSTART[0] = 1;  // the values stay until the stop
    sleepTicks(f->on * 32768UL / 1000);
    NRF_PWM0->EVENTS_STOPPED = 0;
    NRF_PWM0->TASKS_STOP = 1;
    while (!NRF_PWM0->EVENTS_STOPPED);         // at most one period, 62 us
    NRF_PWM0->ENABLE = PWM_ENABLE_ENABLE_Disabled;  // back to the pins' own level: off
}

void ledStop(uint8_t state) {
    if (!mCount) return;
    mCount = 0;
    S.led = state;
    S.pend |= P_LED;
}

void ledUser(void) {  // a button, or a phone
    if (mUserEnds) ledStop(LED_USER);
}

// time(2), then per flash: red << 4 | green, blue << 4 | length, pause
void ledCommand(const uint8_t *a, uint32_t n) {
    uint32_t time = n < 2 ? 0 : a[0] | a[1] << 8, count = n < 2 ? 0 : (n - 2) / 3, cycle = 0;
    if (count > LED_FLASHES) count = LED_FLASHES;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *b = a + 2 + 3 * i;
        uint8_t level[3] = {(uint8_t)(b[0] >> 4), (uint8_t)(b[0] & 15), (uint8_t)(b[1] >> 4)};
        for (int c = 0; c < 3; c++) mFlash[i].duty[c] = level[c] * level[c] * PWM_TOP / 225;  // as the eye sees it: gamma 2
        mFlash[i].on = b[1] & 15;
        mFlash[i].pause = b[2] & 0x80 ? (b[2] & 0x7F) * 250 : b[2] * 10;
        cycle += mFlash[i].on + mFlash[i].pause;
    }
    mUserEnds = time & 0x8000;
    time &= 0x7FFF;
    mCount = !time || !cycle || S.lowBatt || !tag.hasLED ? 0 : count;
    mNext = 0;
    mAt = upMs();
    mEnd = time == 0x7FFF ? 0 : mAt + time * 10000ULL;
    S.led = mCount ? LED_ON : S.lowBatt && count && time ? LED_SAVING : LED_OFF;
    S.pend |= P_LED;
    printf("led: %d flashes in %lu ms, for %lu s%s\n", mCount, cycle, time * 10, mUserEnds ? ", or until a press" : "");
}

// Called by the HAL's sleepForMs() with everything else switched off. Returns early after a press
void ledSleep(uint32_t ms) {
    uint64_t now = upMs(), end = now + ms;
#ifdef LED_TRACE
    uint64_t began = now;
    tFlashes = tWakes = 0;
#endif
    while (now < end && !boardStirred()) {
        uint64_t next = end;
        wdt30s();
        if (mCount && mEnd && now >= mEnd) ledStop(LED_OFF);
        if (mCount && now >= mAt) {
            const struct Flash *f = &mFlash[mNext];
#ifdef LED_TRACE
            if (tFlashes < 16) tAt[tFlashes] = now - began;
            tFlashes++;
#endif
            if (f->on && (f->duty[0] | f->duty[1] | f->duty[2])) flash(f);
            else if (f->on) sleepTicks(f->on * 32768UL / 1000);
            if (++mNext >= mCount) mNext = 0;
            now = upMs();
            mAt += f->on + f->pause;
            if (mAt < now) mAt = now + f->pause;  // late, after a check-in or a refresh
            continue;
        }
        if (mCount && mAt < next) next = mAt;
        if (mCount && mEnd && mEnd < next) next = mEnd;
        sleepwithinterrupts(next - now);
        now = upMs();
#ifdef LED_TRACE
        tWakes++;
#endif
    }
}

#ifdef LED_TRACE
void ledTrace(uint32_t ms) {
    printf("led: sleep of %lu ms: %lu flashes, %lu sleeps; at", ms, tFlashes, tWakes);
    for (uint32_t i = 0; i < tFlashes && i < 16; i++) printf(" %lu", tAt[i]);
    printf("\n");
}
#endif
