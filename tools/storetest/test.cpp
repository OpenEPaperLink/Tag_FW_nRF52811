// store.cpp on a simulated flash chip: an epoch must never be handed out twice under one key
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#include <setjmp.h>
#include "store.h"
#include "spiflash.h"
static uint8_t F[0x40000]; static long budget = -1; static bool failEpoch; static jmp_buf cut; static long erases;
static void tick() { if (budget >= 0 && budget-- == 0) longjmp(cut, 1); }

void sfRead(uint32_t a, void *d, uint32_t n) { memcpy(d, F + a, n); }
bool sfClean(uint32_t a, uint32_t n) { while (n--) if (F[a++] != 0xFF) return false; return true; }
bool sfErase(uint32_t a, uint32_t n) { erases++; for (uint32_t i = 0; i < n; i++) { if (!(i & 63)) tick(); F[a + i] = 0xFF; } return true; }
bool sfWrite(uint32_t a, const void *b, uint32_t n) { for (uint32_t i = 0; i < n; i++) { tick(); if (!failEpoch) F[a + i] &= ((const uint8_t *)b)[i]; } return !memcmp(F + a, b, n); }
static int bad; static std::map<uint64_t, uint32_t> last;  // key -> highest epoch used
static uint64_t key() { struct KeyRec k; uint64_t v = 0; if (kvGet(KV_KEY, &k, sizeof(k))) memcpy(&v, k.key, 8); return v; }
static uint64_t nKey = 1;
static void pair() { struct KeyRec k; memset(&k, 0, sizeof(k)); nKey++; memcpy(k.key, &nKey, 8); kvPut(KV_KEY, &k, sizeof(k)); }
static int boot() { kvInit(); uint16_t e = storeNextEpoch(); uint64_t k = key();
    if (e && k) { if (e <= last[k]) { bad++; printf("REUSED epoch %d, key %lu\n", e, (unsigned long)k); } last[k] = e; } return e; }
static void image(int i) { uint8_t r[24]; memset(r, i, 24); kvPut(KV_SLOT0 + i % 8, r, 24); kvPut(KV_IMAGE, &i, 4); }
#define CHECK(c) do { if (!(c)) { bad++; printf("FAILED line %d: %s\n", __LINE__, #c); } } while (0)
int main() {
    memset(F, 0xFF, sizeof(F)); boot(); pair(); uint64_t k1 = key();
    for (int i = 0; i < 3000; i++) { boot(); if (i % 3 == 0) image(i); }
    CHECK(key() == k1); printf("3000 starts and 1000 images: %ld erases\n", erases); long e0 = erases;
    for (int i = 0; i < 9500; i++) boot(); printf("9500 starts: %ld erases\n", erases - e0);
    // power cuts at every byte of the next 700 starts (one move to the other sector at least)
    long cuts = 0, lostKeys = 0;
    for (int i = 0; i < 560; i++) for (long c = 0;; c++) { static uint8_t save[sizeof(F)]; memcpy(save, F, sizeof(F)); auto l = last; uint64_t k = key(); budget = c;
        if (!setjmp(cut)) { boot(); budget = -1; if (i % 7) { memcpy(F, save, sizeof(F)); last = l; boot(); } break; }
        budget = -1; cuts++; boot(); if (key() != k) lostKeys++; if (c % 5) { memcpy(F, save, sizeof(F)); last = l; kvInit(); } }
    printf("%ld power cuts, key lost %ld times\n", cuts, lostKeys); CHECK(!lostKeys);
    // counter used up
    uint16_t full = 0xFFFE; kvPut(KV_EPOCH, &full, 2); uint64_t k2 = key(); last[k2] = full; CHECK(boot() == 0xFFFF && key() == k2); CHECK(boot() == 1 && key() == 0);
    CHECK(boot() == 2); pair(); CHECK(boot() == 3 && key());
    // the same with a power cut anywhere
    for (long c = 0; c < 400; c++) { full = 0xFFFF; kvPut(KV_EPOCH, &full, 2); pair(); last[key()] = full; budget = c; if (!setjmp(cut)) boot(); budget = -1; boot(); CHECK(!key()); }
    // the counter record is missing, the key is there
    pair(); kvPut(KV_EPOCH, 0, 0); CHECK(boot() == 1 && !key());
    // one bad byte anywhere in the active sector, its header too. (With 600 starts the other sector has old records)
    long keep = 0, gone = 0;
    for (int starts : {5, 300, 480, 700}) { static uint8_t base[sizeof(F)]; memset(F, 0xFF, sizeof(F)); last.clear(); boot(); pair(); for (int i = 0; i < starts; i++) boot();
        uint32_t act = ((uint32_t *)(F + 0x31000))[0] != 0xFFFFFFFF && ((int32_t)(((uint32_t *)(F + 0x31000))[1] - ((uint32_t *)(F + 0x32000))[1]) > 0 || ((uint32_t *)(F + 0x32000))[0] == 0xFFFFFFFF) ? 0x31000 : 0x32000;
        uint32_t end = 4096; while (end && F[act + end - 1] == 0xFF) end--;
        memcpy(base, F, sizeof(F)); auto l = last; uint64_t k = key(); printf("%d starts, sector %x, %d bytes used\n", starts, act, end);
        for (uint32_t at = 0; at < end; at++) for (int m : {0x10, 0x01, 0xFF}) { memcpy(F, base, sizeof(F)); last = l; F[act + at] ^= m; boot(); if (key() == k) keep++; else gone++; boot(); boot(); } }
    printf("one bad byte: key kept %ld times, given up %ld times\n", keep, gone);
    // junk in both sectors from other firmware: no endless skipping
    for (uint32_t i = 0x31000; i < 0x33000; i++) F[i] = i * 7; last.clear(); boot(); pair(); int e1 = boot(); for (int i = 0; i < 9; i++) boot(); CHECK(boot() == e1 + 10);
    // the chip no longer takes writes
    memset(F, 0xFF, sizeof(F)); last.clear(); boot(); pair(); boot(); failEpoch = true; CHECK(boot() == 0); CHECK(key()); CHECK(boot() == 0); failEpoch = false; CHECK(boot() == 0 || key());
    printf(bad ? "%d FAILED\n" : "all passed\n", bad); return bad != 0;
}
