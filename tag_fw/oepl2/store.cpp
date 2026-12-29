#include "store.h"

#include <Arduino.h>

#include "flashmap.h"
#include "spiflash.h"

#define SEC 0x1000
#define MAGIC 0x5632504F  // "OP2V"
#define FIRST 16          // sector header: magic, sequence, ~sequence

struct Rec {
    uint8_t type, len;
    uint16_t crc;
};

static uint32_t mBase, mSeq, mEnd;  // active sector, its sequence number, first free offset
static bool mDirty;                 // a record was cut off by a power loss: move to the other sector before appending
static uint16_t mSkip, mOther;      // epochs that may be missing: behind a bad record, in the other sector when that has no valid header
static uint16_t mAt[KV_TYPES];      // offset of the latest record of each type

static uint16_t crc16(uint16_t c, const uint8_t *p, uint32_t n) {
    while (n--) {
        c ^= (uint16_t)*p++ << 8;
        for (int i = 0; i < 8; i++) c = (c & 0x8000) ? (c << 1) ^ 0x1021 : c << 1;
    }
    return c;
}

static uint16_t recCrc(const struct Rec *r, const uint8_t *data) {
    uint8_t h[2] = {r->type, r->len};
    return crc16(crc16(0xFFFF, h, 2), data, r->len);
}

static uint32_t recSize(uint32_t len) { return sizeof(struct Rec) + ((len + 3) & ~3u); }

static bool sectorSeq(uint32_t base, uint32_t *seq) {
    uint32_t h[3];
    sfRead(base, h, sizeof(h));
    *seq = h[1];
    return h[0] == MAGIC && h[1] == ~h[2];
}

static void scan(void) {
    struct Rec r;
    uint8_t d[KV_MAX];
    memset(mAt, 0, sizeof(mAt));
    mDirty = false;
    mSkip = 0;
    for (mEnd = FIRST; mEnd + sizeof(r) <= SEC; mEnd += recSize(r.len)) {
        sfRead(mBase + mEnd, &r, sizeof(r));
        if (r.type == 0xFF && r.len == 0xFF && r.crc == 0xFFFF) return;
        if (r.len <= KV_MAX && mEnd + recSize(r.len) <= SEC) {
            sfRead(mBase + mEnd, d, sizeof(r));  // (keeps the reads short and aligned)
            if (r.len) sfRead(mBase + mEnd + sizeof(r), d, r.len);
            if (r.type && r.type < KV_TYPES && recCrc(&r, d) == r.crc) {
                mAt[r.type] = r.len ? mEnd : 0;
                continue;
            }
        }
        mDirty = true;  // cut off by a power loss: then nothing is behind it. Or gone bad later
        uint32_t behind = mEnd + recSize(KV_MAX);
        mSkip = behind >= SEC || sfClean(mBase + behind, SEC - behind) ? 16 : 512;  // of 8 bytes each
        return;
    }
}

static bool format(uint32_t base, uint32_t seq) {
    uint32_t h[3] = {MAGIC, seq, ~seq};
    return sfWrite(base, h, sizeof(h));
}

void kvInit(void) {
    uint32_t a, b;
    bool okA = sectorSeq(SF_KV_A, &a), okB = sectorSeq(SF_KV_B, &b);
    if (!okA && !okB) {
        sfErase(SF_KV_A, SEC);
        format(SF_KV_A, 1);
        a = 1;
        okA = true;
    }
    mBase = okA && (!okB || (int32_t)(a - b) > 0) ? SF_KV_A : SF_KV_B;
    mSeq = mBase == SF_KV_A ? a : b;
    mOther = okA != okB && !sfClean(mBase == SF_KV_A ? SF_KV_B : SF_KV_A, SEC) ? 512 : 0;
    scan();
}

int kvGet(uint8_t type, void *buf, uint32_t len) {
    struct Rec r;
    if (!mAt[type]) return 0;
    sfRead(mBase + mAt[type], &r, sizeof(r));
    memset(buf, 0, len);
    sfRead(mBase + mAt[type] + sizeof(r), buf, r.len < len ? r.len : len);
    return r.len;
}

static bool append(uint32_t base, uint32_t off, uint8_t type, const void *buf, uint32_t len) {
    uint8_t b[sizeof(struct Rec) + KV_MAX];
    struct Rec r = {type, (uint8_t)len, 0};
    memset(b, 0, sizeof(b));
    if (len) memcpy(b + sizeof(r), buf, len);
    r.crc = recCrc(&r, b + sizeof(r));
    memcpy(b, &r, sizeof(r));
    return sfWrite(base + off, b, recSize(len));
}

// everything but `skip` to the other sector; its header comes last, so until then the old sector stays the valid one
static bool compact(uint8_t skip, const void *buf, uint32_t len) {
    uint32_t to = mBase == SF_KV_A ? SF_KV_B : SF_KV_A, off = FIRST;
    uint8_t d[KV_MAX];
    sfErase(to, SEC);
    for (uint8_t t = 1; t < KV_TYPES; t++) {
        uint32_t n = t == skip ? len : (uint32_t)kvGet(t, d, sizeof(d));
        if (!n) continue;
        if (!append(to, off, t, t == skip ? buf : d, n)) return false;
        off += recSize(n);
    }
    if (!format(to, mSeq + 1)) return false;
    mBase = to;
    mSeq++;
    scan();
    return true;
}

bool kvPut(uint8_t type, const void *buf, uint32_t len) {
    uint8_t d[KV_MAX];
    if (len > KV_MAX || !type || type >= KV_TYPES) return false;
    if ((uint32_t)kvGet(type, d, sizeof(d)) == len && (!len || !memcmp(d, buf, len))) return true;
    if (!mDirty && mEnd + recSize(len) <= SEC && append(mBase, mEnd, type, buf, len)) {
        mAt[type] = len ? mEnd : 0;
        mEnd += recSize(len);
        return true;
    }
    for (int i = 0; i < 3; i++)
        if (compact(type, buf, len)) return true;
    printf("store: writing record %d failed\n", type);
    return false;
}

// A counter must never be used twice with the same key. When records may be missing it skips more than there can have been.
// When there is no number that is surely new, the key goes: the tag has to be paired again, and with the new key it can
// start from 1
uint16_t storeNextEpoch(void) {
    uint16_t old = 0;
    bool known = kvGet(KV_EPOCH, &old, 2) == 2;
    uint32_t e = old + mSkip + mOther;
    if (mSkip | mOther) printf("store: damaged, skipping %d epochs\n", mSkip + mOther);
    if (!known || e >= EPOCH_MAX) {
        if (mAt[KV_KEY]) {
            printf("store: message counter %s, the key has to go\n", known ? "used up" : "lost");
            if (!kvPut(KV_KEY, 0, 0)) return 0;
        }
        e = 0;
    }
    e++;
#ifdef STORE_FAIL
    return 0;
#endif
    old = e;
    if (!kvPut(KV_EPOCH, &old, 2)) return 0;
    if (mOther) sfErase(mBase == SF_KV_A ? SF_KV_B : SF_KV_A, SEC);  // skip only once
    mOther = 0;
    return old;
}
