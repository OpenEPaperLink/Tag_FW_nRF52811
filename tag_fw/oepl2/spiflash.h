#pragma once
// The external SPI flash, with DMA. Erasing and programming can be started and left running, so that a transfer goes on meanwhile.
#include <stdbool.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define SF_SECTOR 4096u
#define SF_PAGE 256u
bool sfOn(void);           // wakes it up; false: no usable chip
void sfOff(void);          // deep power-down
uint32_t sfSize(void);
uint32_t sfId(void);
void sfRead(uint32_t addr, void *buf, uint32_t len);
bool sfBusy(void);
bool sfWait(void);         // until done; false: it takes far too long
void sfEraseStart(uint32_t addr);                               // one sector
void sfProgramStart(uint32_t addr, const void *buf, uint32_t len);  // within one page; buf in RAM
bool sfClean(uint32_t addr, uint32_t len);                      // all FF?
bool sfErase(uint32_t addr, uint32_t len);                      // whole sectors; clean ones are skipped
bool sfWrite(uint32_t addr, const void *buf, uint32_t len);     // any source, any length, read back and compared
bool sfCompare(uint32_t addr, const void *buf, uint32_t len);
extern uint32_t sfErases;  // since boot
#ifdef __cplusplus
}
#endif
