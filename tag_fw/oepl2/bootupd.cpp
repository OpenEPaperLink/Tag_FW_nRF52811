// Bootloader update (command 14 BOOT_UPDATE, identify TLV 13): puts the bootloader of tag_bootloader/, which this firmware
// carries, in place of an older one, such as the OEPL1 bootloader that tags moved from OEPL1 by radio still have. Only on
// the command: the tag never does it by itself.
//
// Page 0 holds the vector table the chip starts from, so a power loss while it is erased leaves a tag that only SWD brings
// back. The other pages must never be half old and half new while page 0 can jump into them. So, when more than page 0
// differs:
//   1. page 0 becomes a stub: a copy of this firmware's vector table, so a reset starts the firmware directly (firmware
//      updates can't be applied in that state, and are refused; TLV 13 says "unfinished" and another BOOT_UPDATE
//      finishes the job);
//   2. pages 1-3 are written and verified, those that differ;
//   3. page 0 gets the new bootloader's first page, last, and is verified.
// When only page 0 differs, only step 3. Every page is erased and written with interrupts off and the radio off.
// The window in which a power loss is fatal: the erase and write of page 0, once or twice (datasheet: at most 85 ms per
// erase, 41 us per word). BOOT_DRY_RUN (test option): compares only, writes nothing, and reports "verify failed".
#include <Arduino.h>

#include "../include/wdt.h"
#include "app.h"
#include "flashmap.h"
#include "net.h"

#ifndef BOOT_BIN
#error "BOOT_BIN: the bootloader to carry (the Makefile sets it)"
#endif
#define PAGE 4096
#define BOOT_PAGES (APP_BASE / PAGE)
#define VECTORS 0x200          // __isr_vector of gcc_startup_nrf52811.S
#define CRC_OEPL1 0x2F7A0DC4u  // 0x0000-0x3FFF of the OEPL1 Newton_M3_Universal-full-flash.bin

__asm__(
    ".section .rodata.bootImg,\"a\"\n"
    ".balign 4\n"
    ".global bootImg\n"
    "bootImg:\n"
    ".incbin \"" BOOT_BIN "\"\n"
    ".global bootImgEnd\n"
    "bootImgEnd:\n"
    ".balign 4\n"
    ".text\n");
extern "C" const uint8_t bootImg[], bootImgEnd[];

uint8_t bootLast = 0xFF;  // lastResult of the last BOOT_UPDATE since the start, FF: none
uint8_t bootHalt;         // BOOT_TEST builds: stop the update at 1 (stub written), 2 (page 1 written), 3 (page 0 erased)

// BOOT_TEST: wait there for the power to be cut (10 minutes at most, then a reset): the state a power loss leaves
static void halt(uint8_t at) {
#ifdef BOOT_TEST
    if (bootHalt != at) return;
    if (at != 3) printf("boot: HALT %d: cut the power now\n", at);  // 3: said before the erase, interrupts are off now
    for (uint32_t i = 0; i < 6000; i++) {  // 10 minutes
        wdt30s();
        for (volatile uint32_t d = 0; d < 640000; d++);  // ~100 ms, interrupts may be off
        if (at != 3 && i % 50 == 49) printf("boot: still halted (%lu)\n", i / 50 + 1);  // a cut that wasn't one
    }
    NVIC_SystemReset();
#else
    (void)at;
#endif
}

static uint32_t imgLen(void) { return bootImgEnd - bootImg; }

static uint8_t rd(uint32_t a) {  // (address 0 included: hidden from the compiler, which takes it for a null pointer)
    const volatile uint8_t *p;
    __asm__("" : "=r"(p) : "0"(a));
    return *p;
}

// what a byte of the region 0..APP_BASE should be: the new bootloader, FF behind it, or (stub) the vector table
static uint8_t want(uint32_t a, bool stub) {
    if (stub) return a < VECTORS ? rd(APP_BASE + a) : 0xFF;
    return a < imgLen() ? bootImg[a] : 0xFF;
}

static bool pageIs(uint32_t page, bool stub) {
    for (uint32_t a = page * PAGE; a < (page + 1) * PAGE; a++)
        if (rd(a) != want(a, stub)) return false;
    return true;
}

static uint32_t crcRegion(void) {
    uint32_t c = 0xFFFFFFFF;
    for (uint32_t a = 0; a < APP_BASE; a++) {
        c ^= rd(a);
        for (int i = 0; i < 8; i++) c = c >> 1 ^ (c & 1 ? 0xEDB88320 : 0);
    }
    return ~c;
}

bool bootCarried(void) {  // the image built in looks like a bootloader for this firmware
    uint32_t n = imgLen(), sp = rd32(bootImg), reset = rd32(bootImg + 4);
    return n >= 1024 && n <= APP_BASE && sp >= 0x20000000 && sp <= 0x20006000 && (reset & 1) && reset < n;
}

uint8_t bootState(void) {
    bool same = true;
    for (uint32_t p = 0; p < BOOT_PAGES; p++) same &= pageIs(p, false);
    if (same) return BOOT_CURRENT;
    if (pageIs(0, true)) return BOOT_UNFINISHED;  // the stub: an update that did not finish, no bootloader to apply firmware
    if (crcRegion() == CRC_OEPL1) return BOOT_POSSIBLE;
    return BOOT_UNKNOWN;
}

static void nvmc(uint32_t mode) {
    NRF_NVMC->CONFIG = mode;
    while (NRF_NVMC->READY == NVMC_READY_READY_Busy);
}

static bool writePage(uint32_t page, bool stub) {
    uint32_t base = page * PAGE;
    for (int attempt = 0; attempt < 3; attempt++) {
        if (pageIs(page, stub)) return true;
#ifdef BOOT_DRY_RUN
        printf("boot: page %lu would be written%s\n", page, stub ? " (stub)" : "");
        return false;
#endif
        wdt30s();
#ifdef BOOT_TEST
        if (page == 0 && !stub && bootHalt == 3) printf("boot: HALT 3 at the erase of page 0: cut the power now\n"), delay(100);
#endif
        __disable_irq();
        nvmc(NVMC_CONFIG_WEN_Een);
        NRF_NVMC->ERASEPAGE = base;
        while (NRF_NVMC->READY == NVMC_READY_READY_Busy);
        if (page == 0 && !stub) halt(3);
        nvmc(NVMC_CONFIG_WEN_Wen);
        for (uint32_t a = base; a < base + PAGE; a += 4) {
            uint32_t w = want(a, stub) | want(a + 1, stub) << 8 | want(a + 2, stub) << 16 | (uint32_t)want(a + 3, stub) << 24;
            if (w == 0xFFFFFFFF) continue;
            volatile uint32_t *q;
            __asm__("" : "=r"(q) : "0"(a));
            *q = w;
            while (NRF_NVMC->READY == NVMC_READY_READY_Busy);
        }
        nvmc(NVMC_CONFIG_WEN_Ren);
        __enable_irq();
        printf("boot: page %lu written%s\n", page, stub ? " (stub)" : "");
    }
    return pageIs(page, stub);
}

// The caller has checked the state (1) and the supply, and switched the radio off
uint8_t bootUpdate(void) {
    uint32_t before = crcRegion();
    uint8_t r;
    bool rest = true;  // pages 1.. right already
    for (uint32_t p = 1; p < BOOT_PAGES; p++) rest &= pageIs(p, false);
    if (!bootCarried()) r = BOOT_R_VERIFY;
    else if (rest && pageIs(0, false)) r = BOOT_R_NOT_NEEDED;
    else if (NRF_BPROT->CONFIG0 & ((1u << BOOT_PAGES) - 1)) r = BOOT_R_PROTECTED;  // set until a reset: an erase would fault
    else {
        r = BOOT_R_DONE;
        if (!rest) {
            if (!writePage(0, true)) r = BOOT_R_VERIFY;
            if (r == BOOT_R_DONE) halt(1);
            for (uint32_t p = 1; p < BOOT_PAGES && r == BOOT_R_DONE; p++) {
                if (!writePage(p, false)) r = BOOT_R_VERIFY;  // the stub stays: it starts this firmware
                if (p == 1 && r == BOOT_R_DONE) halt(2);
            }
        }
        if (r == BOOT_R_DONE && !writePage(0, false)) r = BOOT_R_VERIFY;
    }
    printf("boot: result %d, crc %08lx -> %08lx\n", r, before, crcRegion());
    return bootLast = r;
}
