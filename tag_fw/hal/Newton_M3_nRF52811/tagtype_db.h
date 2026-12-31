#pragma once
#include <Arduino.h>


bool isValidNRF52811Pin(uint8_t pin);
uint8_t getUICRByte(uint8_t offset);
void uicrOverride(const uint8_t *b);  // read this 128-byte copy instead of the UICR (setup mode); NULL: the UICR again
void identifyTagInfo();