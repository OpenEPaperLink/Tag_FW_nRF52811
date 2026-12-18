#include <Arduino.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hal.h"
#include "lut.h"
#include "settings.h"
#include "wdt.h"
#include "drawing.h"

#include "epd_interface.h"
#include "dualucbwry.h"

#define CMD_PANEL_SETTING 0x00
#define CMD_POWER_OFF 0x02
#define CMD_POWER_ON 0x04
#define CMD_BOOSTER_SOFT_START 0x06
#define CMD_DEEP_SLEEP 0x07
#define CMD_DATA_START 0x10
#define CMD_DISPLAY_REFRESH 0x12
#define CMD_VCOM_INTERVAL 0x50
#define CMD_RESOLUTION 0x61
#define CMD_CHIP_SELECT 0xA2
#define CMD_LOAD_SETTINGS 0xA5
#define CMD_CASCADE 0xE0      // bit 0: link the two controllers, bit 1: use the temperature from CMD_TEMPERATURE
#define CMD_TEMPERATURE 0xE6  // degrees C

#define CHIP_BOTH 0x00
#define CHIP_RIGHT 0x01
#define CHIP_LEFT 0x02

#define HALF_WIDTH 396  // columns handled by one controller

// There is no temperature sensor on the panel, so the waveform is chosen for a fixed temperature.
#ifndef EPD_DUALUC_TEMP_C
#define EPD_DUALUC_TEMP_C 25
#endif

// colour codes of the 2 bit pixels
#define PIX_BLACK 0x00
#define PIX_WHITE 0x01
#define PIX_YELLOW 0x02
#define PIX_RED 0x03

static void selectChip(uint8_t chip) {
    epdWrite(CMD_CHIP_SELECT, 1, chip);
}

// Short wait for BUSY to go high (ready). The HAL wait isn't used here: it would sit out 180 s if the panel never answers.
static void waitReady(const char* what, uint32_t ms) {
    delay(5);
    for (uint32_t t0 = millis(); digitalRead(EPD_BUSY) == LOW && millis() - t0 < ms;) {
        wdt30s();
        delay(1);
    }
    if (digitalRead(EPD_BUSY) == LOW) printf("EPD not ready after %s\n", what);
}

void dualucbwry::selectLUT(uint8_t lut) {
    // there is no LUT to choose, the waveform lives in the panel's OTP. Just give the watchdog room for the long refresh.
    lut += 1;
    wdt120s();
}

void dualucbwry::epdEnterSleep() {
    epdWrite(CMD_POWER_OFF, 1, 0x00);
    waitReady("power-off", 3000);
    epdWrite(CMD_DEEP_SLEEP, 1, 0xA5);
    delay(100);
}

void dualucbwry::epdSetup() {
    digitalWrite(EPD_BS, LOW);  // 4-wire SPI

    digitalWrite(EPD_RST, HIGH);
    delay(20);
    digitalWrite(EPD_RST, LOW);
    delay(2);
    digitalWrite(EPD_RST, HIGH);
    delay(200);

    // The temperature goes first and needs CMD_LOAD_SETTINGS after it. Without that command BUSY stays low from here on,
    // the power-on never completes and the controllers don't listen to CMD_CHIP_SELECT.
    epdWrite(CMD_TEMPERATURE, 1, EPD_DUALUC_TEMP_C);
    epdWrite(CMD_CASCADE, 1, 0x03);
    delay(20);
    epdWrite(CMD_LOAD_SETTINGS, 0);
    waitReady("loading the settings", 3000);

    selectChip(CHIP_RIGHT);
    epdWrite(CMD_PANEL_SETTING, 2, 0x03, 0x29);
    selectChip(CHIP_LEFT);
    epdWrite(CMD_PANEL_SETTING, 2, 0x07, 0x29);
    selectChip(CHIP_BOTH);

    epdWrite(CMD_VCOM_INTERVAL, 1, 0x97);
    epdWrite(CMD_RESOLUTION, 4, HALF_WIDTH >> 8, HALF_WIDTH & 0xFF, this->effectiveYRes >> 8, this->effectiveYRes & 0xFF);
    epdWrite(CMD_BOOSTER_SOFT_START, 4, 0x38, 0x38, 0x38, 0x00);
    epdWrite(0xE9, 1, 0x01);
    epdWrite(CMD_POWER_ON, 0);
    waitReady("power-on", 5000);
    printf("EPD INIT COMPLETE\n");
}

// Send one half of the image to its controller. The rows are interleaved: row 0, the last row, row 1, the last but one...
void dualucbwry::writeHalf(uint8_t controller, uint16_t xStart) {
    const uint16_t xres = this->effectiveXRes;
    const uint16_t yres = this->effectiveYRes;
    const uint16_t lineBytes = xres / 8;
    const uint16_t outBytes = HALF_WIDTH / 4;  // 2 bits per pixel

    uint8_t* lb = (uint8_t*)calloc(lineBytes, 1);
    uint8_t* lr = (uint8_t*)calloc(lineBytes, 1);
    uint8_t* ly = (uint8_t*)calloc(lineBytes, 1);
    uint8_t* out = (uint8_t*)calloc(outBytes, 1);
    if (!lb || !lr || !ly || !out) {
        printf("dualucbwry: out of memory\n");
        free(lb);
        free(lr);
        free(ly);
        free(out);
        return;
    }

    selectChip(controller);
    epd_cmd(CMD_DATA_START);
    markData();
    epdSelect();

    for (uint16_t line = 0; line < yres; line++) {
        wdt60s();
        const uint16_t row = (line & 1) ? (yres - 1 - line / 2) : line / 2;
        const uint16_t src = this->epdMirrorV ? (yres - 1 - row) : row;

        memset(lb, 0, lineBytes);
        memset(lr, 0, lineBytes);
        memset(ly, 0, lineBytes);
        drawItem::renderDrawLine(lb, src, 0);
        drawItem::renderDrawLine(lr, src, 1);
        drawItem::renderDrawLine(ly, src, 2);

        for (uint16_t i = 0; i < outBytes; i++) {
            uint8_t v = 0;
            for (uint8_t k = 0; k < 4; k++) {
                uint16_t x = xStart + i * 4 + k;
                if (this->epdMirrorH) x = xres - 1 - x;
                const uint8_t mask = 0x80 >> (x & 7);
                const uint16_t idx = x >> 3;
                uint8_t c = PIX_WHITE;
                if (lr[idx] & mask) {
                    c = PIX_RED;
                } else if (ly[idx] & mask) {
                    c = PIX_YELLOW;
                } else if (lb[idx] & mask) {
                    c = PIX_BLACK;
                }
                v = (v << 2) | c;
            }
            out[i] = v;
        }
        epdSPIAsyncWrite(out, outBytes);
        epdSPIWait();
    }

    epdDeselect();
    free(lb);
    free(lr);
    free(ly);
    free(out);
}

void dualucbwry::epdWriteDisplayData() {
    writeHalf(CHIP_LEFT, 0);
    writeHalf(CHIP_RIGHT, HALF_WIDTH);
    selectChip(CHIP_BOTH);

    // flush the draw list, make sure items don't appear on subsequent screens
    drawItem::flushDrawItems();
}

void dualucbwry::drawNoWait() {
    this->epdWriteDisplayData();
    // both controllers have to refresh together: refreshing one alone spoils the other half
    epdWrite(CMD_DISPLAY_REFRESH, 1, 0x00);
    delay(200);  // give the busy line time to drop before anybody waits on it
}

void dualucbwry::epdWaitRdy() {
    epdBusyWaitRising(60000);  // a refresh takes about 19 s
    delay(200);
}

void dualucbwry::draw() {
    this->drawNoWait();
    this->epdWaitRdy();
}
