// Image transfer into flash (PROTOCOL.md "Image transfer").
//
// Flash wear: images go into a ring that covers the whole rest of the flash chip, each right behind the previous one, so all
// sectors wear alike; an image takes only the sectors it needs (compressed: often one or two). Nothing is erased that is
// clean already, a transfer that was cut off goes on where it stopped, and an image still in the ring is not fetched again.
//
// Speed: full-size parts back to back, and the flash works on the previous block while the next one comes in.
#include <Arduino.h>

#include "../hal/Newton_M3_nRF52811/HAL_Newton_M3.h"
#include "../include/wdt.h"
#include "app.h"
#include "crypto.h"
#include "flashmap.h"
#include "kdf.h"
#include "net.h"
#include "radio.h"
#include "spiflash.h"

struct ImageRec imageRec;
struct XferStats xfer;

#define SLOTS 8  // KV_SLOT0 .. KV_SLOT0 + 7 (not up to KV_TYPES: the types after them are other records)
static struct ImageRec mSlot[SLOTS];
static uint32_t mRing;  // sectors

#ifndef XFER_SHIFT
#define XFER_SHIFT 12  // measured: 2 KB blocks are 15-20 % slower, because the AP fetches each block only when it is asked for
#endif
#define BLOCK (1u << XFER_SHIFT)
#define ACK_BELOW_DBM -80  // MAC acknowledgements cost 10 % time; without them a lost part costs a new request

uint8_t imagePlanes(void) { return tag.thirdColor ? 2 : 1; }
uint32_t imagePlaneSize(void) { return (uint32_t)(epd->effectiveXRes / 8) * epd->effectiveYRes; }
uint32_t imageRingSectors(void) { return mRing; }

static uint32_t owner(void) {
    uint8_t b[16];
    memcpy(b, "OEPL2 image ring", 16);
    aesBlock(keyRec.key, b);
    return rd32(b);
}

void imageInit(void) {
    uint32_t id = 0;
    mRing = sfSize() > SF_IMAGES ? (sfSize() - SF_IMAGES) / SF_SECTOR : 0;
    memset(&imageRec, 0, sizeof(imageRec));
    kvGet(KV_IMAGE, &id, 4);
    for (int i = 0; i < SLOTS; i++) {
        int n = kvGet(KV_SLOT0 + i, &mSlot[i], sizeof(mSlot[i]));
        if (n != sizeof(mSlot[i])) {
            memset(&mSlot[i], 0, sizeof(mSlot[i]));
            if (n) kvPut(KV_SLOT0 + i, 0, 0);  // not a slot record: 0241-0244 kept the tag's name in slot 1's key
        }
        if (id && mSlot[i].id == id) imageRec = mSlot[i];
    }
}

void imageForget(void) {
    memset(&imageRec, 0, sizeof(imageRec));
    kvPut(KV_IMAGE, 0, 0);
}

void imageForgetAll(void) {
    imageForget();
    for (int i = 0; i < SLOTS; i++) {
        if (mSlot[i].id) kvPut(KV_SLOT0 + i, 0, 0);
        memset(&mSlot[i], 0, sizeof(mSlot[i]));
    }
}

static bool show(const struct ImageRec *r) {
    imageRec = *r;
    return kvPut(KV_IMAGE, &imageRec.id, 4);
}

// ---- flash, in the background -----------------------------------------------------------------------------------
static struct {
    enum { IDLE, ERASING, PROGRAMMING } state;
    const uint8_t *buf;            // block to write, 0: none
    uint32_t at, len, pos;
    uint32_t eraseAt;              // sector to erase after that, ~0: none
    uint8_t tries;
    bool failed;
    uint32_t written;              // blocks written and compared
} mJob;

static void jobReset(void) {
    memset(&mJob, 0, sizeof(mJob));
    mJob.eraseAt = ~0u;
}

// One small step. True when there is nothing left to do
static bool jobPoll(void) {
    if (mJob.state == mJob.IDLE && !mJob.buf && mJob.eraseAt == ~0u) return true;
    if (sfBusy()) return false;
    if (mJob.buf) {
        if (mJob.pos < mJob.len) {
            uint32_t n = mJob.len - mJob.pos < SF_PAGE ? mJob.len - mJob.pos : SF_PAGE;
            sfProgramStart(mJob.at + mJob.pos, mJob.buf + mJob.pos, n);
            mJob.pos += n;
            mJob.state = mJob.PROGRAMMING;
            return false;
        }
        if (sfCompare(mJob.at, mJob.buf, mJob.len)) {
            mJob.buf = 0;
            mJob.tries = 0;
            mJob.written++;
        } else if (++mJob.tries < 4 && !(mJob.at & (SF_SECTOR - 1)) && BLOCK == SF_SECTOR) {
            xfer.rewrites++;
            mJob.pos = 0;
            sfEraseStart(mJob.at);
            return false;
        } else {
            mJob.failed = true;
            mJob.buf = 0;
        }
    }
    mJob.state = mJob.IDLE;
    if (mJob.eraseAt != ~0u) {
        uint32_t a = mJob.eraseAt;
        mJob.eraseAt = ~0u;
        if (!sfClean(a, SF_SECTOR)) {
            sfEraseStart(a);
            mJob.state = mJob.ERASING;
            return false;
        }
    }
    return true;
}

static bool jobFinish(void) {
    uint32_t t = millis();
    while (!jobPoll())
        if (millis() - t > 5000) return false;
    return !mJob.failed;
}

// ---- transfer ---------------------------------------------------------------------------------------------------
struct Xfer {
    const struct ImageReq *r;
    bool auth, haveMac, burstOver;
    uint8_t part, last;     // size of a part; the last one asked for
    uint16_t block, waitMs;
    uint32_t len, firstCtr;
    uint64_t want, all;
    uint8_t mac[8], kmac[16];
    uint8_t x[16];          // block MAC so far
    uint32_t macAt;
    uint8_t *buf;
};

static void request(struct Xfer *x) {
    uint8_t b[19];
    wr32(b, x->r->id);
    wr16(b + 4, x->block);
    b[6] = XFER_SHIFT;
    b[7] = x->part;
    b[8] = 64;
    b[9] = 0;  // no pauses
    b[10] = S.rssi < ACK_BELOW_DBM;
    wr32(b + 11, x->want);
    wr32(b + 15, x->want >> 32);
    x->waitMs = 0;
    x->burstOver = false;
    x->last = 63 - __builtin_clzll(x->want);
    xfer.requests++;
    wdt30s();
    netSeal(MSG_BLOCK_REQ, S.ap, S.ka, KEYID_TAG, b, sizeof(b), 0);
    netSendSealed();
}

// one received frame; true when it brought a part we wanted
static bool take(struct Xfer *x, struct Frame *f) {
    const uint8_t *data;
    uint32_t n, len, part;
    if (memcmp(f->src, S.ap, 8)) return false;
    if (f->type == MSG_BLOCK_WAIT && f->len >= 8 && rd32(f->body) == x->r->id && rd16(f->body + 4) == x->block) {
        x->waitMs = rd16(f->body + 6);  // plain: a forged one only makes us listen a little longer
        if (x->waitMs < 20) x->waitMs = 20;
        if (x->waitMs > 500) x->waitMs = 500;
        return false;
    }
    if (f->type == MSG_PART && !x->auth) {
        if (!netOpen(f, S.ka, KEYID_TAG) || f->len < 8 || (int32_t)(rd32(f->body) - x->firstCtr) < 0 || rd16(f->body + 4) != x->block) return false;
        part = f->body[6];
        data = f->body + 7;
        n = f->len - 7;
    } else if (f->type == MSG_PART_AUTH && x->auth) {
        if (f->len < 16 || rd32(f->body) != x->r->id || rd16(f->body + 4) != x->block) return false;
        if (!x->haveMac) memcpy(x->mac, f->body + 7, 8);  // trusted only once the whole block checks out
        x->haveMac = true;
        part = f->body[6];
        data = f->body + 15;
        n = f->len - 15;
    } else
        return false;
    xfer.parts++;
    if (part == x->last) x->burstOver = true;  // they are sent in order: no need to listen on
    if (part >= 64 || !(x->want >> part & 1)) {
        xfer.dups++;
        return false;
    }
    len = x->len - part * x->part;
    if (len > x->part) len = x->part;
    if (n != len) return false;
    memcpy(x->buf + part * x->part, data, len);
    x->want &= ~(1ull << part);
    return true;
}

// CBC-MAC over B0 | data, as far as the data is there without gaps: done by the time the last part is in
static bool macStep(struct Xfer *x) {
    uint32_t have = x->want ? (uint32_t)__builtin_ctzll(x->want) * x->part : x->len, n = 16;
    if (!x->auth || x->macAt >= x->len) return false;
    if (have < x->len && x->macAt + 16 > have) return false;
    if (n > x->len - x->macAt) n = x->len - x->macAt;
    aesKey(x->kmac);
    for (uint32_t i = 0; i < n; i++) x->x[i] ^= x->buf[x->macAt + i];
    aesRun(x->x);
    x->macAt += n;
    return true;
}

static void startMac(struct Xfer *x) {
    x->haveMac = false;
    x->macAt = 0;
    wr32(x->x, x->r->id);
    wr16(x->x + 4, x->block);
    wr16(x->x + 6, x->len);
    memcpy(x->x + 8, "OP2BLKMC", 8);
    if (x->auth) aesBlock(x->kmac, x->x);
}

#ifdef XFER_TRACE  // one line per request, printed after the transfer
static struct {
    uint32_t us, toFirst, toPart, gap;
    uint8_t block, got, left, waits, why;
    uint8_t bad;
} mTrace[48];
static uint8_t mTraces;
#define TRACE(x) x
#else
#define TRACE(x)
#endif

static void collect(struct Xfer *x, bool first) {
    struct Frame f;
    // The AP answers within 3 ms, unless it is busy with another tag: the first request is repeated soon, the next ones are not
    uint32_t last = millis(), start = last, win = first ? 12 : 40, waits = 0, asked = micros();
    bool heard = false;
    TRACE(uint32_t t0 = micros(); uint32_t lastPart = 0; auto &tr = mTrace[mTraces < 47 ? mTraces++ : 47]; memset(&tr, 0, sizeof(tr)); tr.block = x->block; tr.got = __builtin_popcountll(x->want); tr.bad = radioRxBad;)
    while (x->want && !x->burstOver && millis() - last < win && millis() - start < 4000) {
        if (netNext(&f)) {
            if (!heard) {
                heard = true;
                asked = micros() - asked;
                if (asked > xfer.slowest) xfer.slowest = asked;
            }
            if (take(x, &f)) {
                TRACE(uint32_t n = micros(); if (!lastPart) tr.toPart = n - t0; else if (n - lastPart > tr.gap) tr.gap = n - lastPart; lastPart = n;)
                last = millis();
                win = 25;  // parts are coming: this much silence means the burst is over
            } else if (x->waitMs && waits < 8) {
                last = millis();  // the AP is fetching the block
                win = x->waitMs;
                wdt30s();
                x->waitMs = 0;
                waits++;
                xfer.waits++;
            }
            continue;
        }
        if (macStep(x)) continue;
        bool idle = jobPoll();
        initRTC0Ticks(idle ? 66 : 10);  // asleep until the next frame, or a moment while the flash works
        __WFE();
    }
    if (!heard) xfer.silent++;
    TRACE(tr.us = micros() - t0; tr.toFirst = heard ? asked : 0; tr.left = __builtin_popcountll(x->want); tr.got -= tr.left; tr.waits = waits; tr.why = x->burstOver ? 'E' : x->want ? 'S' : 'D'; tr.bad = radioRxBad - tr.bad;)
}

static void startBlock(struct Xfer *x, uint32_t block) {
    uint32_t rest = x->r->size - (block << XFER_SHIFT), n;
    x->block = block;
    x->len = rest > BLOCK ? BLOCK : rest;
    n = (x->len + x->part - 1) / x->part;
    x->all = n >= 64 ? ~0ull : (1ull << n) - 1;
    x->want = x->all;
    startMac(x);
}

static struct {  // a transfer that was cut off
    uint32_t id, size, dest, blocks;
    uint8_t type;
} mPart;

static bool transfer(const struct ImageReq *r, uint32_t dest) {
    static struct Xfer x;
    uint32_t nblocks = (r->size + BLOCK - 1) >> XFER_SHIFT, first = 0, block, t0, erases = sfErases;
    uint32_t dropped = radioRxDropped, bad = radioRxBad;
    bool ok = true;
    memset(&xfer, 0, sizeof(xfer));
    memset(&x, 0, sizeof(x));
    x.r = r;
    x.auth = r->flags & IMG_AUTH_ONLY;
    x.part = x.auth ? 88 : 84;
    x.firstCtr = netCtr;
    if (x.auth) deriveKmac(S.ka, x.kmac);
    uint8_t *bufs = (uint8_t *)malloc(2 * BLOCK), *other = bufs + BLOCK;
    if (!bufs) {
        printf("img: no memory\n");
        return false;
    }
    x.buf = bufs;
    if (mPart.id == r->id && mPart.size == r->size && mPart.type == r->type && mPart.dest == dest) first = mPart.blocks & ~(SF_SECTOR / BLOCK - 1);  // whole sectors
    mPart.id = 0;
    jobReset();
    netFlush();
    t0 = millis();
    for (block = first; block < nblocks && ok; block++) {
        int attempt;
#ifdef DEAF_TEST  // lose the AP once, in the middle of a transfer
        static bool deaf;
        if (block == nblocks / 2 && !deaf) {
            deaf = true;
            radioOn(15);
        }
#endif
        startBlock(&x, block);
        request(&x);
        // the previous block goes to flash while this one is arriving; then this one's place is made ready
        if (block > first) {
            uint32_t at = (block - 1) << XFER_SHIFT;
            mJob.at = dest + at;
            mJob.len = BLOCK;
            mJob.pos = 0;
            mJob.buf = other;
        }
        if (!((block << XFER_SHIFT) & (SF_SECTOR - 1))) mJob.eraseAt = dest + (block << XFER_SHIFT);
        for (attempt = 0; attempt < 12; attempt++) {
            if (attempt) request(&x);
            collect(&x, !attempt);
            if (x.want) continue;
            while (macStep(&x));
            if (!x.auth || (x.haveMac && !memcmp(x.x, x.mac, 8))) break;
            xfer.badBlocks++;
            x.want = x.all;
            startMac(&x);
        }
        ok = jobFinish();
        if (attempt == 12) {
            printf("img: block %lu failed, missing %08lx%08lx\n", block, (uint32_t)(x.want >> 32), (uint32_t)x.want);
            ok = false;
            break;
        }
        uint8_t *full = x.buf;
        x.buf = other;
        other = full;
    }
    if (ok && nblocks > first) {
        mJob.at = dest + ((nblocks - 1) << XFER_SHIFT);
        mJob.len = r->size - ((nblocks - 1) << XFER_SHIFT);
        mJob.pos = 0;
        mJob.buf = other;
        ok = jobFinish();
    }
    free(bufs);
    if (!ok) {
        mPart.id = r->id;
        mPart.size = r->size;
        mPart.dest = dest;
        mPart.type = r->type;
        mPart.blocks = first + mJob.written;
    }
    xfer.ms = millis() - t0;
    xfer.bytes = r->size - (first << XFER_SHIFT);
    printf("img: %s, %lu bytes (%s, type %02x) in %lu ms = %lu B/s; %lu requests (%lu unanswered, slowest answer %lu us), %lu waits, %lu parts, %lu dups, %lu bad blocks, %lu erases, %lu rewrites, %lu dropped, %lu checksum errors\n",
           ok ? "ok" : "FAILED", xfer.bytes, x.auth ? "authenticated" : "encrypted", r->type, xfer.ms, xfer.bytes * 1000 / (xfer.ms ? xfer.ms : 1),
           xfer.requests, xfer.silent, xfer.slowest, xfer.waits, xfer.parts, xfer.dups, xfer.badBlocks, sfErases - erases, xfer.rewrites, radioRxDropped - dropped, radioRxBad - bad);
    TRACE(for (int i = 0; i < mTraces; i++) printf("tr: b%d %c got %d left %d waits %d bad %d, first %lu part %lu gap %lu all %lu us\n", mTrace[i].block, mTrace[i].why, mTrace[i].got, mTrace[i].left, mTrace[i].waits, mTrace[i].bad, mTrace[i].toFirst, mTrace[i].toPart, mTrace[i].gap, mTrace[i].us); mTraces = 0;)
    return ok;
}

static bool overlap(const struct ImageRec *r, uint32_t sector, uint32_t count) {
    return r->id && sector < (uint32_t)r->sector + r->count && r->sector < sector + count;
}

bool imageFetch(const struct ImageReq *r) {
    uint32_t need = (r->size + SF_SECTOR - 1) / SF_SECTOR, at = 0, own;
    int newest = -1, slot = 0;
    if (!r->size) return false;
    if (r->type == DT_FW) return r->size <= APP_MAX && transfer(r, SF_STAGE);
    if (r->type == DT_NFC) return r->size <= 2048 && transfer(r, SF_AUX);
    if (r->type != DT_RAW1 && r->type != DT_RAW2 && r->type != DT_ZLIB) return false;
    if (r->size > imagePlaneSize() * imagePlanes() || need > mRing || !r->id) return false;

    own = owner();
    for (int i = 0; i < SLOTS; i++) {
        struct ImageRec *s = &mSlot[i];
        if (s->id == r->id && s->size == r->size && s->type == r->type && s->owner == own) {
            printf("img: %lu is still in flash\n", r->id);
            return show(s);
        }
        if (s->id && (newest < 0 || (int16_t)(s->seq - mSlot[newest].seq) > 0)) newest = i;
    }
    // right behind the newest one, but the image on the screen stays intact as long as there is room elsewhere
    if (newest >= 0) at = mSlot[newest].sector + mSlot[newest].count;
    else if (mRing > need) at = micros() % (mRing - need);  // lost track (or new): not always at the start
    if (at + need > mRing) at = 0;
    if (overlap(&imageRec, at, need)) {
        at = imageRec.sector + imageRec.count;
        if (at + need > mRing) at = 0;
        if (overlap(&imageRec, at, need)) {
            at = 0;
            imageForget();
        }
    }
    uint16_t seq = newest >= 0 ? mSlot[newest].seq + 1 : 1;
    for (int i = 0; i < SLOTS; i++)
        if (overlap(&mSlot[i], at, need)) {
            memset(&mSlot[i], 0, sizeof(mSlot[i]));
            kvPut(KV_SLOT0 + i, 0, 0);
        }
    if (!transfer(r, SF_IMAGES + at * SF_SECTOR)) return false;
    for (int i = 0; i < SLOTS; i++) {  // a free record, or the oldest
        if (mSlot[slot].id && (!mSlot[i].id || (int16_t)(mSlot[i].seq - mSlot[slot].seq) < 0)) slot = i;
    }
    struct ImageRec n;
    memset(&n, 0, sizeof(n));
    n.id = r->id;
    n.size = r->size;
    n.type = r->type;
    n.owner = own;
    n.sector = at;
    n.count = need;
    n.seq = seq;
    mSlot[slot] = n;
    return kvPut(KV_SLOT0 + slot, &n, sizeof(n)) && show(&n);
}
