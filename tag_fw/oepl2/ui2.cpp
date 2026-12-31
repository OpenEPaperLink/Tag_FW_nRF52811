// The tag's own screens, in the style of the OEPL1 firmware (same fonts, pictures and places), and drawing of received images
#include <Arduino.h>

#include "../../shared/oepl-definitions.h"
#include "../hal/Newton_M3_nRF52811/HAL_Newton_M3.h"
#include "../include/bitmaps.h"
#include "../include/drawing.h"
#include "../include/font.h"
#include "../include/wdt.h"
#include "../src/epd_driver/epd_interface.h"
#include "app.h"
#include "board.h"
#include "net.h"

#define F9 &FreeSans9pt7b
#define F18 &FreeSansBold18pt7b
#define F24 &FreeSansBold24pt7b

enum { SMALL, NORMAL, WIDE, BIG };  // 1.3-1.6" and 2.2" lite; 2.2-5.85"; 4.3"; from 6"
struct Look {
    uint8_t type, kind;
    const char *name;
    uint8_t fwRight;             // firmware version up along the right edge, this far down (/2); 0: above the MAC
    uint16_t qrX;                // pairing QR code: from the right edge, for BIG from the left
    uint8_t qrY, qrScale;
    uint16_t codeY, codeH;       // room for the pairing code
    uint16_t picX, picY;         // the Newton picture
};
static const struct Look kLook[] = {
    {STYPE_SIZE_016, SMALL, "1.6\"", 0, 129, 88, 2, 58, 24, 0, 0},
    {STYPE_SIZE_16_BWRY, SMALL, "1.6\"", 0, 105, 80, 1, 58, 20, 0, 0},
    {STYPE_SIZE_013, SMALL, "1.3 Peghook\"", 0, 0, 0, 0, 58, 40, 0, 0},
    {STYPE_SIZE_022_LITE, SMALL, "2.2\" Lite", 0, 70, 2, 2, 60, 22, 0, 0},
    {STYPE_SIZE_022, NORMAL, "2.2\"", 0, 120, 38, 3, 64, 50, 0, 0},
    {STYPE_SIZE_022_BW, NORMAL, "2.2\" BW", 0, 64, 32, 2, 58, 30, 0, 0},
    {STYPE_SIZE_026, NORMAL, "2.6\"", 0, 120, 42, 3, 66, 72, 0, 0},
    {STYPE_SIZE_029, NORMAL, "2.9\"", 1, 120, 42, 3, 66, 72, 0, 0},
    {STYPE_SIZE_029_FREEZER, NORMAL, "2.9\" Freezer", 1, 120, 42, 3, 66, 72, 0, 0},
    {STYPE_SIZE_029_BW, NORMAL, "2.9\" BW", 1, 120, 42, 3, 66, 72, 0, 0},
    {STYPE_SIZE_042, NORMAL, "4.2\"", 1, 120, 120, 3, 70, 48, 0, 0},
    {STYPE_SIZE_058, NORMAL, "5.85\"", 1, 120, 42, 3, 80, 80, 0, 0},
    {STYPE_SIZE_058_FREEZER, NORMAL, "5.85\" Freezer", 1, 120, 42, 3, 80, 80, 0, 0},
    {STYPE_SIZE_24_BWRY, NORMAL, "2.4\"", 0, 120, 42, 3, 64, 50, 0, 0},
    {STYPE_SIZE_30_BWRY, NORMAL, "3.0\"", 0, 120, 42, 3, 64, 50, 0, 0},
    {STYPE_SIZE_027, NORMAL, "2.7\"", 0, 70, 90, 2, 64, 24, 0, 0},
    {STYPE_SIZE_043, WIDE, "4.3\"", 1, 120, 32, 3, 94, 32, 0, 0},
    {STYPE_SIZE_060, BIG, "6.0\"", 155, 40, 120, 7, 350, 40, 293, 61},
    {STYPE_SIZE_60_BWRY, BIG, "6.0\" BWRY", 155, 40, 120, 7, 350, 40, 293, 61},
    {STYPE_SIZE_075, BIG, "7.5\"", 155, 100, 160, 7, 385, 40, 420, 81},
    {STYPE_SIZE_097, BIG, "9.7\"", 155, 260, 160, 7, 372, 40, 220, 420},
    {STYPE_SIZE_116, BIG, "11.6\"", 155, 260, 160, 7, 372, 40, 220, 420},
    {STYPE_SIZE_116B, BIG, "11.6\"", 155, 260, 160, 7, 372, 40, 220, 420},
};
static const struct Look kOther = {0, SMALL, "", 0, 0, 0, 0, 58, 40, 0, 0};

static const struct Look *lookOf(uint8_t type) {
    for (uint32_t i = 0; i < sizeof(kLook) / sizeof(kLook[0]); i++)
        if (kLook[i].type == type) return &kLook[i];
    return &kOther;
}

// A tag set up by hand (the display block) has no type of its own here: the layout of a stock type its picture is at
// least as big as, the biggest that fits
static const struct Look *look(void) {
    if (!tag.custom) return lookOf(tag.solumType);
    uint16_t w = tag.customTurns & 1 ? epd->effectiveYRes : epd->effectiveXRes;
    uint16_t h = tag.customTurns & 1 ? epd->effectiveXRes : epd->effectiveYRes;
    if (w < h) {  // the layouts are for landscape pictures
        uint16_t t = w;
        w = h, h = t;
    }
    if (w >= 800 && h >= 480) return lookOf(STYPE_SIZE_075);  // BIG, 800x480
    if (w >= 400 && h >= 300) return lookOf(STYPE_SIZE_042);  // 400x300
    if (w >= 792 && h >= 272) return lookOf(STYPE_SIZE_058);  // 792x272
    if (w >= 522 && h >= 152) return lookOf(STYPE_SIZE_043);  // WIDE, 522x152
    if (w >= 384 && h >= 168) return lookOf(STYPE_SIZE_029);  // 384x168
    if (w >= 296 && h >= 160) return lookOf(STYPE_SIZE_022);  // 296x160
    return &kOther;
}

uint8_t uiColors(void) {
    if (!tag.thirdColor) return 2;
    if (tag.custom) return tag.thirdColor == 3 ? 4 : 3;
    switch (tag.solumType) {
        case STYPE_SIZE_16_BWRY:
        case STYPE_SIZE_24_BWRY:
        case STYPE_SIZE_30_BWRY:
        case STYPE_SIZE_60_BWRY:
            return 4;
    }
    return 3;
}

static uint8_t red(void) { return tag.thirdColor ? COLOR_RED : COLOR_BLACK; }

class Text : public fontrender {
   public:
    Text(const GFXfont *font) : fontrender(font) {}
    int width(const char *s) {
        int w = 0;
        while (*s) w += getCharWidth(*s++);
        return w;
    }
};

static void put(int x, int y, uint8_t color, const GFXfont *font, const char *s) {
    Text t(font);
    t.epdPrintf(x, y, color, rotation::ROTATE_0, "%s", s);
}

void macText(char *out, const uint8_t *mac, bool colons) {
    static const char hex[] = "0123456789ABCDEF";
    for (int i = 7; i >= 0; i--) {
        *out++ = hex[mac[i] >> 4];
        *out++ = hex[mac[i] & 15];
        if (colons && i) *out++ = ':';
    }
    *out = 0;
}

static void macLine(void) {
    char t[32] = "MAC: ";
    int small = look()->kind == SMALL;
    macText(t + 5, mSelfMac, true);
    put(small ? 2 : 10, epd->Yres - (small ? 20 : 25), COLOR_BLACK, F9, small ? t + 5 : t);
}

static void link(int page) {  // where the project's site tells more
    char m[20];
    macText(m, mSelfMac, false);
    addQR(epd->Xres - 66, 47, 3, 2, "https://openepaperlink.eu/tag/%d/%02X/%s/", page, tag.OEPLtype, m);
}

// The largest letters that fit in the box, on one line or split in two
static void code(int x, int y, int w, int h, const char *c) {
    static const GFXfont *const fonts[3] = {F24, F18, F9};
    static const uint8_t high[3] = {40, 32, 19};
    char a[12];
    memcpy(a, c, 9);  // "abcd-efgh"
    a[9] = 0;
    for (int i = look()->kind == BIG ? 0 : 1; i < 3; i++) {
        Text t(fonts[i]);
        if (t.width(c) <= w) {
            put(x, y, red(), fonts[i], c);
            return;
        }
        if (i < 2 && (t.width(a) > w || 2 * high[i] > h)) continue;
        put(x, y, red(), fonts[i], a);
        put(x, y + high[i], red(), fonts[i], c + 10);
        return;
    }
}

void addOverlay() {
    int x = epd->Xres - 28, y = epd->Yres - 26;
    if (S.noSignal) {
        drawMask(x, 4, 24, 24, COLOR_BLACK);
        if (tag.thirdColor) drawMask(x, 4, 24, 24, COLOR_RED);
        drawRoundedRectangle(x, 4, 24, 24, red());
        addBufferedImage(x + 4, 8, COLOR_BLACK, rotation::ROTATE_0, ant, DRAW_NORMAL);
        addBufferedImage(x + 12, 15, red(), rotation::ROTATE_0, cross, DRAW_NORMAL);
    }
    if (S.lowBatt) {
        drawMask(x + 1, y, 22, 22, COLOR_BLACK);
        if (tag.thirdColor) drawMask(x + 1, y, 22, 22, COLOR_RED);
        drawRoundedRectangle(x, y, 24, 24, red());
        addBufferedImage(x + 4, y + 7, COLOR_BLACK, rotation::ROTATE_0, battery, DRAW_NORMAL);
    }
}

// ---- the display ------------------------------------------------------------------------------------------------
static bool begin(void) {
    if (S.epdOff) return false;
    wdt30s();
    startHFCLK();
    epdConfigGPIO(true);
    epdSetup();
    return true;
}

static void end(void) {
    epdEnterSleep();
    epdConfigGPIO(false);
}

// Refresh with everything on the draw list. A display that keeps failing is left alone until a new image arrives.
static bool show(void) {
    uint32_t t = millis(), data, busy;
    drawNoWait();
    data = millis() - t;
    t = millis();
    epdWaitRdy();
    busy = millis() - t;
    end();
    bool ok = busy > 300 && busy < 170000;  // the driver gives up after 180 s
    printf("ui: data %lu ms, refresh %lu ms%s\n", data, busy, ok ? "" : " FAILED");
    S.epdFault = ok ? 0 : busy <= 300 ? 0x01 : 0x02;
    S.epdFails = ok ? 0 : S.epdFails + 1;
    if (S.epdFails >= 3) S.epdOff = true;
    return ok;
}

// ---- screens ----------------------------------------------------------------------------------------------------
// The QR code holds MAC and pairing code: "OEPL2:0000021ECA8C743F:ABCD-EFGH-IJKM-NPQR" (upper case makes a smaller code)
bool uiShowPairing(void) {
    const struct Look *l = look();
    char c[20], big[20], m[20], t[40];
    int n = 0;
    if (!begin()) return false;
    for (int i = 0; i < CODE_LEN; i++) {
        if (i && !(i & 3)) c[n++] = '-';
        c[n++] = S.code[i];
    }
    c[n] = 0;
    for (int i = 0; i <= n; i++) big[i] = c[i] >= 'a' && c[i] <= 'z' ? c[i] - 32 : c[i];
    macText(m, mSelfMac, false);
    bool large = l->kind >= WIDE;
    int at = l->kind == BIG ? 10 : l->kind == WIDE ? 7 : 2;
    put(at, at, COLOR_BLACK, large ? F24 : l->kind == NORMAL ? F18 : F9, "OpenEPaperLink");
    snprintf(t, sizeof(t), "Newton M3 %s", l->name);
    put(large ? 15 : 10, large ? 60 : 38, red(), large ? F18 : F9, t);
    int qrX = l->kind == BIG ? l->qrX : epd->Xres - l->qrX, x = l->kind == BIG ? 20 : l->kind == WIDE ? 15 : l->kind == SMALL ? 2 : 10;
    bool beside = l->kind != BIG && l->qrScale && l->qrY < l->codeY + l->codeH && l->qrY + 29 * l->qrScale > l->codeY;
    code(x, l->codeY, (beside ? qrX - 6 : epd->Xres) - x, l->codeH, c);
    if (l->qrScale) addQR(qrX, l->qrY, 3, l->qrScale, "OEPL2:%s:%s", m, big);
    if (l->picX) addFlashImage(l->picX, l->picY, COLOR_BLACK, rotation::ROTATE_0, newton);
    Text fr(F9);
    if (l->fwRight) fr.epdPrintf(epd->Xres - (epd->Xres > 900 ? 37 : 17), l->fwRight > 1 ? l->fwRight * 2 : 0, COLOR_BLACK, rotation::ROTATE_270, "FW: %04X-OEPL2", FW_VERSION2);
    else fr.epdPrintf(5, epd->Yres - 42, COLOR_BLACK, rotation::ROTATE_0, "FW: %04X-OEPL2", FW_VERSION2);
    macLine();
    return show();
}

static void apLines(int x, int y, int step, bool prefix) {
    char t[40] = "AP: ";
    if (!S.haveAp) return;
    macText(t + 4, S.ap, true);
    put(x, y, red(), F9, prefix ? t : t + 4);
    snprintf(t, sizeof(t), "RSSI: %ddBm    LQI: %d", S.rssi ? S.rssi : S.apScore, S.lqi);
    put(x, y + step, red(), F9, t);
}

bool uiShowPaired(void) {
    const struct Look *l = look();
    char t[48];
    if (!begin()) return false;
    snprintf(t, sizeof(t), "Ch %d", S.channel);
    if (l->kind >= WIDE) {
        put(7, 7, COLOR_BLACK, F18, "AP Found - Waiting for data");
        if (S.name[0]) put(15, 34, red(), F9, S.name);  // the tag's own name (spec/06), under the title
        apLines(15, 55, 18, true);
        put(270, 55, red(), F18, t);
    } else if (l->kind == NORMAL) {
        put(7, 7, COLOR_BLACK, F18, "AP Found");
        if (S.name[0]) put(7 + Text(F18).width("AP Found") + 12, 16, red(), F9, S.name);  // beside the title
        apLines(10, 45, 18, false);
        put(10, 81, red(), F9, t);
    } else {
        put(7, 6, COLOR_BLACK, F9, "AP Found");
        if (S.name[0]) put(7 + Text(F9).width("AP Found") + 10, 6, red(), F9, S.name);
        apLines(2, 24, 18, false);
        put(5, 60, red(), F9, t);
    }
    snprintf(t, sizeof(t), "Battery: %d.%02dV Temp: %d'C", S.battery / 1000, S.battery % 1000 / 10, S.temp);
    put(l->kind == SMALL ? 2 : 10, epd->Yres - 43, COLOR_BLACK, F9, t);
    macLine();
    if (l->kind != SMALL) link(1);
    addOverlay();
    return show();
}

bool uiShowNoAp(void) {
    const struct Look *l = look();
    bool nfc = tag.hasNFC && !tag.buttonCount;
    const char *how = nfc ? "can force a retry now by scanning" : "can force a retry now by pressing a button";
    if (!begin()) return false;
    if (l->kind == SMALL) {
        put(7, 7, COLOR_BLACK, F9, "No AP Found");
        put(2, 25, COLOR_BLACK, F9, "Couldn't find an AP :(");
    } else {
        int x = l->kind == WIDE ? 152 : 10, y = l->kind == WIDE ? 49 : l->kind == BIG ? 39 : 59, d = l->kind == BIG ? 19 : 20;
        put(7, 7, COLOR_BLACK, F18, l->kind == WIDE ? "No AP Found          UwU" : l->kind == BIG ? "No AP Found          U_U" : "No AP Found");
        link(1);
        if (l->kind == WIDE) {
            drawRoundedRectangle(36, 55, 112, 42, red());
            put(44, 61, COLOR_BLACK, F9, "NFC WAKE");
            put(41, 77, COLOR_BLACK, F9, "SCAN HERE");
        }
        put(x, y, COLOR_BLACK, F9, "Couldn't find an AP :(");
        put(x, y + d, COLOR_BLACK, F9, "I'll try again in a little while, but you");
        put(x, y + 2 * d, COLOR_BLACK, F9, how);
        if (nfc) put(x, y + 3 * d, COLOR_BLACK, F9, "the NFC-wake area with your phone");
        if (l->kind == BIG) {
            int px = epd->Xres >= 800 ? 200 : 0, py = epd->Xres >= 800 ? 128 : 96;
            addFlashImage(px, py, COLOR_BLACK, rotation::ROTATE_0, pandablack);
            addFlashImage(px + 112, py + 146, red(), rotation::ROTATE_0, pandared);
        }
    }
    addOverlay();
    return show();
}

// Long-term sleep: nearly white, with the text at another place every day, so nothing burns in
bool uiShowSleeping(void) {
    static const uint8_t px[8] = {0, 70, 100, 30, 85, 15, 55, 45}, py[8] = {0, 60, 15, 100, 85, 45, 30, 75};
    int i = S.week & 7, w = epd->Xres - 230, h = epd->Yres - 110;
    if (!begin()) return false;
    int x = 7 + (w > 0 ? w * px[i] / 100 : 0), y = 7 + (h > 0 ? h * py[i] / 100 : 0);
    S.noSignal = true;
    put(x, y, COLOR_BLACK, F18, "Zz");
    put(x, y + 38, COLOR_BLACK, F9, "Sleeping. To continue:");
    put(x, y + 57, COLOR_BLACK, F9, tag.hasNFC ? "scan NFC, or reboot" : "press button or reboot");
    addOverlay();
    return show();
}

bool uiShowNoFlash(void) {
    if (!begin()) return false;
    put(2, 2, COLOR_BLACK, F9, "EEPROM FAILED!");
    return show();
}

bool uiShowBlank(void) {  // an empty draw list: paper colour everywhere, no icons
    if (!begin()) return false;
    return show();
}

// Diagnostics: short lines in columns, as many as the display has room for (on small ones the last lines are left out)
#define DIAG_LINES 12
bool uiShowDiag(void) {
    const struct Look *l = look();
    static const char *const kReset[] = {"pin", "watchdog", "software", "lockup"};
    char t[DIAG_LINES][28];
    int n = 0;
    if (!begin()) return false;
    snprintf(t[n++], 28, "FW %04X, M3 %s", FW_VERSION2, l->name);
    if (S.name[0]) snprintf(t[n++], 28, "Name: %s", S.name);
    macText(t[n++], mSelfMac, false);
    snprintf(t[n++], 28, "%d.%02d/%d.%02dV %dC", S.battery / 1000, S.battery % 1000 / 10, S.loaded / 1000, S.loaded % 1000 / 10, S.temp);
    if (!S.paired) snprintf(t[n++], 28, "Not paired");
    else if (!S.haveAp) snprintf(t[n++], 28, "No access point");
    else {
        snprintf(t[n++], 28, "Ch %d, every %d s", S.channel, S.interval);
        snprintf(t[n++], 28, "RSSI %d, AP %d dBm", S.rssi, S.apRssi);
        t[n][0] = 'A', t[n][1] = 'P', t[n][2] = ' ';
        macText(t[n++] + 3, S.ap, false);
    }
    const char *why = "power-on";
    for (int i = 0; i < 4; i++)
        if (boardResetRaw & 1u << i) why = kReset[i];
    if (boardResetRaw & 1u << 16) why = "wake from off";
    snprintf(t[n++], 28, "Reset: %s", why);
    uint32_t s = up();
    snprintf(t[n++], 28, "Up %lud %02lu:%02lu, img %lu", s / 86400, s / 3600 % 24, s / 60 % 60, imageRec.id);

    bool big = l->kind == BIG, low = epd->Yres < 200;  // low: the title in the small font
    const GFXfont *font = big ? F18 : F9;
    Text text(font);
    for (int i = 0; i < n; i++) {  // a line wider than the display goes on two
        int len = strlen(t[i]);
        if (text.width(t[i]) <= epd->Xres - 8 || n == DIAG_LINES || len < 2) continue;
        memmove(t[i + 2], t[i + 1], (n - i - 1) * sizeof(t[0]));
        strcpy(t[i + 1], t[i] + len / 2);
        t[i][len / 2] = 0;
        n++;
    }
    int lh = big ? 40 : 18, top = big ? 60 : low ? 22 : 36, x = 4;
    put(4, 2, red(), big ? F24 : low ? F9 : F18, "Diagnostics");
    int rows = (epd->Yres - top) / lh;
    if (rows < 1) rows = 1;
    for (int i = 0; i < n; i += rows) {  // a column, as wide as its widest line; one that does not fit is left out
        int w = 0, end = i + rows < n ? i + rows : n;
        for (int j = i; j < end; j++) {
            int tw = text.width(t[j]);
            if (tw > w) w = tw;
        }
        if (x > 4 && x + w > epd->Xres) break;
        for (int j = i; j < end; j++) put(x, top + (j - i) * lh, COLOR_BLACK, font, t[j]);
        x += w + (big ? 30 : 12);
    }
    return show();
}

// Setup mode's test card: a 1-pixel border, the corners numbered clockwise from the top left, "UP" at the top, the
// resolution in the middle and a bar per ink. The user compares it with the coordinator's picture of it.
static void bar(int x, int y, int w, int h, uint8_t color) {
    if (w < 1 || h < 1) return;
    int wb = (w + 7) / 8;
    uint8_t *b = (uint8_t *)malloc(4 + wb * h);
    if (!b) return;
    ((uint16_t *)b)[0] = w;
    ((uint16_t *)b)[1] = h;
    memset(b + 4, 0xFF, wb * h);
    if (w % 8)
        for (int r = 0; r < h; r++) b[4 + r * wb + wb - 1] = 0xFF << (8 - w % 8);
    addBufferedImage(x, y, color, rotation::ROTATE_0, b, false);
    free(b);
}

// Pattern 1, rulers: along the top and down the left a tick every 10 px, longer every 50, numbered every 100. Each
// ruler is one bitmap (the draw list has 24 items). The user reads the last number at the right and bottom and counts
// the short ticks after it (the size that shows), and the first number at the left and top (the offsets).
static void ruler(int len, bool across) {
    int w = across ? len : 14, h = across ? 14 : len, wb = (w + 7) / 8;
    uint8_t *b = (uint8_t *)calloc(4 + wb * h, 1);
    if (!b) return;
    ((uint16_t *)b)[0] = w;
    ((uint16_t *)b)[1] = h;
    for (int p = 0; p < len; p += 10)
        for (int d = 0; d < (p % 50 ? 6 : 14); d++) {
            int x = across ? p : d, y = across ? d : p;
            b[4 + y * wb + x / 8] |= 0x80 >> (x % 8);
        }
    addBufferedImage(0, 0, COLOR_BLACK, rotation::ROTATE_0, b, false);
    free(b);
}

static void rulers(int w, int h) {
    Text t9(F9);
    char n[8];
    ruler(w, true);
    ruler(h, false);
    for (int x = 100; x < w; x += 100) {
        snprintf(n, sizeof(n), "%d", x);
        put(x - t9.width(n) / 2, 16, COLOR_BLACK, F9, n);
    }
    for (int y = 100; y < h; y += 100) {
        snprintf(n, sizeof(n), "%d", y);
        put(17, y - 7, COLOR_BLACK, F9, n);
    }
}

bool uiShowTestCard(uint8_t pattern) {
    const struct Look *l = look();
    char t[24];
    if (!begin()) return false;
    int w = epd->Xres, h = epd->Yres;
    if (pattern == 1) {
        rulers(w, h);
        snprintf(t, sizeof(t), "%dx%d", w, h);
        Text t9(F9);
        put((w - t9.width(t)) / 2, h / 2, COLOR_BLACK, F9, t);
        if (tag.thirdColor) bar(w / 2 - 20, h / 2 + 20, 40, 10, COLOR_RED);
        return show();
    }
    bool big = l->kind == BIG, small = h < 160;
    const GFXfont *f = big ? F24 : small ? F9 : F18;
    Text text(f);
    bar(0, 0, w, 1, COLOR_BLACK);
    bar(0, h - 1, w, 1, COLOR_BLACK);
    bar(0, 0, 1, h, COLOR_BLACK);
    bar(w - 1, 0, 1, h, COLOR_BLACK);
    int fh = big ? 34 : small ? 13 : 25;  // about the height of a digit
    put(4, 3, COLOR_BLACK, f, "1");
    put(w - 4 - text.width("2"), 3, COLOR_BLACK, f, "2");
    put(w - 4 - text.width("3"), h - 4 - fh - 6, COLOR_BLACK, f, "3");
    put(4, h - 4 - fh - 6, COLOR_BLACK, f, "4");
    put((w - text.width("UP")) / 2, 3, COLOR_BLACK, f, "UP");
    snprintf(t, sizeof(t), "%dx%d", w, h);
    put((w - text.width(t)) / 2, h / 2 - fh, COLOR_BLACK, f, t);
    int bw = w / 6, bh = fh, by = h / 2 + fh / 2;
    bar(w / 2 - bw - 4, by, bw, bh, COLOR_BLACK);
    if (tag.thirdColor) bar(w / 2 + 4, by, bw, bh, COLOR_RED);
    return show();
}

uint8_t uiIcons(void) { return (S.noSignal ? 1 : 0) | (S.lowBatt ? 2 : 0); }

bool uiDrawImage(void) {
    uint8_t before = 0, icons = uiIcons();
    if (!imageRec.id || S.epdOff) return false;
    if (!imageOpen()) {
        S.epdFault = 0x80;
        return false;
    }
    if (!begin()) {
        imageClose();
        return false;
    }
    kvGet(KV_ICONS, &before, 1);
    before |= icons;  // a power cut during the refresh can leave the old ones or the new ones
    kvPut(KV_ICONS, &before, 1);
    drawAddImage(IMG_VIRTUAL);
    addOverlay();
    bool ok = show(), damaged = imageReadError();
    imageClose();
    if (damaged) S.epdFault |= 0x80;
    if (ok) kvPut(KV_ICONS, &icons, 1);
    return ok && !damaged;
}
