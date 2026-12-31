// Reading the current image for the drawing library, which asks for lines of an uncompressed image at some flash address.
// Above IMG_VIRTUAL that address is a position in the unpacked image: there is one unpacker per colour plane, because a
// line needs a piece of both at the same time, and unpacking only goes forward.
#include <Arduino.h>

#include "../../common/uzlib/src/uzlib.h"
#include "../include/eeprom.h"
#include "../include/wdt.h"
#include "app.h"
#include "flashmap.h"
#include "net.h"
#include "spiflash.h"

struct Unpack {
    struct uzlib_uncomp ctx;  // first: the callback gets a pointer to it
    uint32_t inPos, outPos;   // compressed bytes read, unpacked bytes delivered
    uint8_t in[128], dict[1 << ZLIB_WBITS];
    uint32_t lastAt;  // the last line delivered: a driver that renders a line once per colour (BWRY: three times)
    uint16_t lastLen; // asks for the same line again, which otherwise unpacked the image again from its start
    uint8_t last[128];
};
static struct Unpack *mS[2];
static bool mError;

static uint32_t base(void) { return SF_IMAGES + imageRec.sector * SF_SECTOR; }

static int refill(struct uzlib_uncomp *d) {
    struct Unpack *s = (struct Unpack *)d;
    uint32_t n = imageRec.size - s->inPos;
    if (s->inPos >= imageRec.size) return -1;
    if (n > sizeof(s->in)) n = sizeof(s->in);
    sfRead(base() + s->inPos, s->in, n);
    s->inPos += n;
    d->source = s->in + 1;
    d->source_limit = s->in + n;
    return s->in[0];
}

static bool restart(struct Unpack *s) {
    memset(&s->ctx, 0, sizeof(s->ctx));
    s->inPos = 4;  // behind the unpacked length
    s->outPos = 0;
    s->lastLen = 0;
    s->ctx.source_read_cb = refill;
    int bits = uzlib_zlib_parse_header(&s->ctx);  // log2 of the window - 8
    if (bits < 0 || bits > ZLIB_WBITS - 8) return false;
    uzlib_uncompress_init(&s->ctx, s->dict, sizeof(s->dict));
    return true;
}

static bool unpack(struct Unpack *s, uint8_t *out, uint32_t n) {
    s->ctx.dest_start = s->ctx.dest = out;
    s->ctx.dest_limit = out + n;
    int r = uzlib_uncompress(&s->ctx);
    s->outPos += n;
    return r >= 0 && s->ctx.dest == out + n;
}

bool imageOpen(void) {
    uint32_t want = imagePlaneSize() * imagePlanes(), len = imageRec.size;
    mError = false;
    if (!imageRec.id) return false;
    if (imageRec.type == DT_ZLIB) sfRead(base(), &len, 4);
    if (len != want) {
        printf("img: %lu bytes, this screen takes %lu\n", len, want);
        return false;
    }
    if (imageRec.type != DT_ZLIB) return true;
    uzlib_init();
    for (int i = 0; i < imagePlanes(); i++) {
        mS[i] = (struct Unpack *)malloc(sizeof(struct Unpack));
        if (!mS[i] || !restart(mS[i])) {
            printf("img: %s\n", mS[i] ? "bad zlib header" : "no memory");
            imageClose();
            return false;
        }
    }
    return true;
}

void imageClose(void) {
    for (int i = 0; i < 2; i++) {
        free(mS[i]);
        mS[i] = 0;
    }
}

bool imageReadError(void) { return mError; }

static void readPixels(uint32_t at, uint8_t *dst, uint32_t len) {
    if (imageRec.type != DT_ZLIB) {
        sfRead(base() + at, dst, len);
        return;
    }
    uint8_t skip[64];
    struct Unpack *s = mS[at >= imagePlaneSize() && mS[1] ? 1 : 0];
    if (mError || !s) {
        memset(dst, 0, len);
        return;
    }
    if (at == s->lastAt && len <= s->lastLen) {
        memcpy(dst, s->last, len);
        return;
    }
    if (at < s->outPos) mError = !restart(s);  // the image is drawn once more
    while (!mError && s->outPos < at) {
        uint32_t n = at - s->outPos < sizeof(skip) ? at - s->outPos : sizeof(skip);
        mError = !unpack(s, skip, n);
        wdt30s();
    }
    if (!mError) mError = !unpack(s, dst, len);
    if (!mError && len <= sizeof(s->last)) {
        memcpy(s->last, dst, len);
        s->lastAt = at, s->lastLen = len;
    }
    if (mError) {
        printf("img: does not unpack at %lu\n", at);
        memset(dst, 0, len);
    }
}

// what the drawing library calls (instead of eeprom.cpp)
void eepromRead(uint32_t addr, void *dst, uint16_t len) {
    if (addr < IMG_VIRTUAL) {
        sfRead(addr, dst, len);
        return;
    }
    addr -= IMG_VIRTUAL;
    if (addr >= sizeof(struct EepromImageHeader)) {
        readPixels(addr - sizeof(struct EepromImageHeader), (uint8_t *)dst, len);
        return;
    }
    struct EepromImageHeader h;
    memset(&h, 0, sizeof(h));
    h.validMarker = EEPROM_IMG_VALID;
    h.id = imageRec.id;
    h.size = imageRec.size;
    h.dataType = imagePlanes() == 2 ? DT_RAW2 : DT_RAW1;
    memcpy(dst, (uint8_t *)&h + addr, len < sizeof(h) - addr ? len : sizeof(h) - addr);
}
