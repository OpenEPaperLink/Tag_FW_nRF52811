#include <Arduino.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>

#include "eeprom.h"
#include "hal.h"
#include "wdt.h"

#define UICR_BASE 0x10001000
#define UICR_VTOR_OFFSET 0x14

#define FW_LOC 0
#define FW_METADATA_LOC 196608

#define MAGIC1 0xABBAABBA
#define MAGIC2 0xDEADBEEF

#define BOOTLOADER_SIZE 16384
#define FLASH_SIZE 196608
#define FLASH_PAGE_SIZE 4096

#define APP_ENTRY BOOTLOADER_SIZE

struct fwmetadata {
    uint32_t fwsize;
    uint32_t magic1;
    uint32_t magic2;
    // from OEPL2 firmware only: without the magic number there is no checksum
    uint32_t crc;
    uint32_t crcMagic;
};
#define CRC_MAGIC 0x32435243

extern "C" int _write(int file, char *ptr, int len) {
    (void)file; /* Not used, avoid warning */
    Serial.write(ptr, len);
    return len;
}

bool fwFlashPending() {
    struct fwmetadata metadata;
    eepromRead(FW_METADATA_LOC, &metadata, sizeof(struct fwmetadata));
    if (metadata.magic1 == MAGIC1 && metadata.magic2 == MAGIC2) {
        return true;
    } else {
        return false;
    }
}

static void nvmcMode(uint32_t mode) {
    NRF_NVMC->CONFIG = mode;
    while (NRF_NVMC->READY == NVMC_READY_READY_Busy);
}

// Pages that hold the right content already are left alone. False if the flash does not take it
bool writeFlashPage(uint32_t address, const uint8_t *source) {
    for (uint8_t attempt = 0; attempt < 4; attempt++) {
        if (!memcmp((const void *)address, source, FLASH_PAGE_SIZE)) return true;
        nvmcMode(NVMC_CONFIG_WEN_Een);
        NRF_NVMC->ERASEPAGE = address;
        while (NRF_NVMC->READY == NVMC_READY_READY_Busy);
        nvmcMode(NVMC_CONFIG_WEN_Wen);
        for (uint16_t i = 0; i < FLASH_PAGE_SIZE; i += 4) {
            uint32_t word = *(const uint32_t *)(source + i);
            if (word == 0xFFFFFFFF) continue;
            *(volatile uint32_t *)(address + i) = word;
            while (NRF_NVMC->READY == NVMC_READY_READY_Busy);
        }
        nvmcMode(NVMC_CONFIG_WEN_Ren);
    }
    return !memcmp((const void *)address, source, FLASH_PAGE_SIZE);
}

static uint32_t crc32(uint32_t c, const uint8_t *p, uint32_t n) {
    while (n--) {
        c ^= *p++;
        for (uint8_t i = 0; i < 8; i++) c = c >> 1 ^ (c & 1 ? 0xEDB88320 : 0);
    }
    return c;
}

// one page of the new firmware, with FF behind its end
static void readFwPage(uint32_t offset, uint32_t filesize, uint8_t *page) {
    if (NRF_WDT->RUNSTATUS) NRF_WDT->RR[0] = WDT_RR_RR_Reload;  // the firmware's watchdog may still run
    uint32_t n = filesize - offset < FLASH_PAGE_SIZE ? filesize - offset : FLASH_PAGE_SIZE;
    memset(page, 0xFF, FLASH_PAGE_SIZE);
    eepromRead(FW_LOC + offset, page, n);
}

void removeFwFlashPending() {
    struct fwmetadata metadata;
    metadata.magic1 = 0;
    metadata.magic2 = 0;
    metadata.fwsize = 0;
    metadata.crc = 0;
    metadata.crcMagic = 0;
    eepromWrite(FW_METADATA_LOC, &metadata, sizeof(struct fwmetadata));
}

void setupPortsInitial() {
    digitalWrite(LED_RED, HIGH);
    digitalWrite(LED_GREEN, HIGH);
    digitalWrite(LED_BLUE, HIGH);
    pinMode(LED_RED, OUTPUT);
    pinMode(LED_GREEN, OUTPUT);
    pinMode(LED_BLUE, OUTPUT);
    pinMode(BUTTON1, INPUT_PULLUP);
    pinMode(BUTTON2, INPUT_PULLUP);
    pinMode(NFC_POWER, INPUT_PULLDOWN);
    pinMode(NFC_IRQ, INPUT_PULLDOWN);

    pinMode(FLASH_MISO, INPUT);
    pinMode(FLASH_CLK, OUTPUT);
    pinMode(FLASH_MOSI, OUTPUT);
    digitalWrite(FLASH_CS, HIGH);
    pinMode(FLASH_CS, OUTPUT);
}

typedef void (*app_reset_handler_t)(void);
void jumpToApp(void) {
    // Disable interrupts while we configure the vector table
    __disable_irq();
    SCB->VTOR = APP_ENTRY;
    __set_MSP(*(uint32_t *)APP_ENTRY);
    app_reset_handler_t app_reset_handler = (app_reset_handler_t) * (uint32_t *)(APP_ENTRY + 4);
    __enable_irq();
    app_reset_handler();
}

void ledBlink(uint8_t led) {
    digitalWrite(led, LOW);
    delay(3);
    digitalWrite(led, HIGH);
}

static void failed(const char *why) {
    printf("%s\n", why);
    for (uint8_t c = 0; c < 20; c++) {
        ledBlink(LED_RED);
        delay(100);
    }
}

// False when it has to be done again: a power loss or an error halfway leaves the request in the EEPROM
bool performFWFlash() {
    struct fwmetadata metadata;
    static uint8_t page[FLASH_PAGE_SIZE] __attribute__((aligned(4)));
    uint32_t written = 0;
    eepromRead(FW_METADATA_LOC, &metadata, sizeof(metadata));
    uint32_t filesize = metadata.fwsize;
    if ((filesize < 8192) || (filesize > (FLASH_SIZE - BOOTLOADER_SIZE))) {
        failed("Bad firmware size");
        return true;
    }
    if (metadata.crcMagic == CRC_MAGIC) {
        uint32_t crc = 0xFFFFFFFF;
        for (uint32_t offset = 0; offset < filesize; offset += FLASH_PAGE_SIZE) {
            uint32_t n = filesize - offset < FLASH_PAGE_SIZE ? filesize - offset : FLASH_PAGE_SIZE;
            readFwPage(offset, filesize, page);
            crc = crc32(crc, page, n);
        }
        if (~crc != metadata.crc) {
            failed("Damaged firmware in the EEPROM");  // the one we have stays
            return true;
        }
    }
    printf("Flashing %lu bytes from SPI EEPROM\n", filesize);
    for (uint32_t offset = 0; offset < filesize; offset += FLASH_PAGE_SIZE) {
        readFwPage(offset, filesize, page);
        if (!memcmp((const void *)(APP_ENTRY + offset), page, FLASH_PAGE_SIZE)) continue;
        if (!writeFlashPage(APP_ENTRY + offset, page)) {
            failed("The flash does not take it");
            return false;
        }
        written++;
        ledBlink(LED_BLUE);
    }
    printf("%lu pages written, booting OEPL!\n", written);
    ledBlink(LED_GREEN);
    return true;
}

void setup() {
    Serial.begin(115200);
    delay(10);  // the EEPROM's supply
    printf("OEPL-BOOT 2\n");
    setupPortsInitial();
    eepromInit();
    if (fwFlashPending()) {
        if (performFWFlash()) {
            removeFwFlashPending();
        } else {
            delay(60000);
            NVIC_SystemReset();
        }
    } else {
        ledBlink(LED_GREEN);
    }
    jumpToApp();
}

void loop() {
}