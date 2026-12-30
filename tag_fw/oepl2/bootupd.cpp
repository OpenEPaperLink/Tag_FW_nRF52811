// BOOT_UPDATE (test option): puts the bootloader of tag_bootloader/ in place of an older one, such as the OEPL1 bootloader
// that tags moved from OEPL1 by radio still have. The new one is built into this firmware.
//
// Page 0 holds the vector table the chip starts from, so a power loss while it is erased leaves a tag that only SWD brings
// back. The other pages must never be half old and half new while page 0 can jump into them. So, when more than page 0
// differs:
//   1. page 0 becomes a stub: a copy of this firmware's vector table, so a reset starts the firmware directly (no update
//      of the firmware is possible in that state, and the next start tries again from step 2);
//   2. pages 1-3 are written and verified, those that differ;
//   3. page 0 gets the new bootloader's first page, and is verified.
// When only page 0 differs, only step 3. BOOT_DRY_RUN as well: only compares and reports. Every page is erased and written with interrupts off and the radio off.
// The window in which a power loss is fatal: the erase and write of page 0, once or twice (datasheet: at most 85 ms per
// erase, 41 us per word).
#include <Arduino.h>

#include "../include/wdt.h"
#include "app.h"
#include "flashmap.h"
#include "net.h"

#ifdef BOOT_UPDATE
#define PAGE 4096
#define BOOT_PAGES (APP_BASE / PAGE)
#define VECTORS 0x200  // __isr_vector of gcc_startup_nrf52811.S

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

uint8_t bootStatus = 0xFF, bootPages;
uint32_t bootCrcBefore, bootCrcAfter;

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

static void nvmc(uint32_t mode) {
    NRF_NVMC->CONFIG = mode;
    while (NRF_NVMC->READY == NVMC_READY_READY_Busy);
}

static bool writePage(uint32_t page, bool stub) {
    uint32_t base = page * PAGE;
    for (int attempt = 0; attempt < 3; attempt++) {
        if (pageIs(page, stub)) return true;
        __disable_irq();
        nvmc(NVMC_CONFIG_WEN_Een);
        NRF_NVMC->ERASEPAGE = base;
        while (NRF_NVMC->READY == NVMC_READY_READY_Busy);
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
        bootPages++;
    }
    return pageIs(page, stub);
}

static uint8_t update(void) {
    uint32_t n = imgLen(), sp = rd32(bootImg), reset = rd32(bootImg + 4);
    if (n < 1024 || n > APP_BASE || sp < 0x20000000 || sp > 0x20006000 || !(reset & 1) || reset >= n) return BOOT_BAD_IMAGE;
    bool rest = true;  // pages 1.. right already
    for (uint32_t p = 1; p < BOOT_PAGES; p++) rest &= pageIs(p, false);
    if (rest && pageIs(0, false)) return BOOT_SAME;
    if (NRF_BPROT->CONFIG0 & ((1u << BOOT_PAGES) - 1)) return BOOT_PROTECTED;  // set until a reset: an erase would fault
#ifdef BOOT_DRY_RUN  // compares only: bootPages tells how many pages differ
    for (uint32_t p = 0; p < BOOT_PAGES; p++) bootPages += !pageIs(p, false);
    return BOOT_WOULD_UPDATE;
#endif
    if (!rest) {
        printf("boot: page 0 becomes a stub\n");
        if (!writePage(0, true)) return BOOT_FAILED_PAGE0;
        for (uint32_t p = 1; p < BOOT_PAGES; p++)
            if (!writePage(p, false)) return BOOT_FAILED_STUB;  // starts this firmware directly, tries again after a reset
    }
    printf("boot: page 0\n");
    return writePage(0, false) ? BOOT_UPDATED : BOOT_FAILED_PAGE0;
}

void bootUpdate(void) {
    wdt30s();
    bootPages = 0;
    bootCrcBefore = crcRegion();
    bootStatus = update();
    bootCrcAfter = crcRegion();
    printf("boot: status %d, %d pages written, crc %08lx -> %08lx (new %lu bytes)\n", bootStatus, bootPages, bootCrcBefore, bootCrcAfter, imgLen());
}
#endif
