#pragma once
#include <stdint.h>

// Driver for the 3ALogics TNB132M, the NFC chip on the Solum tags: an NFC Forum Type 3 tag with an I2C side.
// There is no public register description. The sequence was reverse engineered by Jonas Niesner (OpenDisplay) and is
// also used in OpenEPaperLink/Tag_FW_EFR32xG22 (pull request 38). See CLAUDE.md for the memory layout.

// Takes the I2C pins and the NFC power pin into use, or releases them again (from powerUp/powerDown(INIT_I2C))
void nfcBusEnable(bool enable);

// Writes data from the AP into the NFC chip. Only call it once the communication with the AP is done and the radio is
// off (see common/oepl-protocol.cpp). Nothing is written unless the chip was recognized first.
// Returns false on failure, which only shows in the debug output. If the chip doesn't answer at all, the tag stops
// reporting CAPABILITY_HAS_NFC until the next boot, and NFC data from the AP is disregarded.
bool nfcStoreData(uint8_t dataType, const uint8_t *data, uint16_t len);
