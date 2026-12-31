#pragma once
#include <Arduino.h>


bool isValidNRF52811Pin(uint8_t pin);
uint8_t getUICRByte(uint8_t offset);
void uicrOverride(const uint8_t *b);  // read this 128-byte copy instead of the UICR (setup mode); NULL: the UICR again
void identifyTagInfo();
void readLabelBlock(void);  // the label block only (after LABEL wrote it)
uint8_t infoCrc8(uint8_t addr, uint8_t len);  // of infopage bytes (the display and label blocks)