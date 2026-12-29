#pragma once
// External SPI flash. The first two are where the bootloader (also the one from OEPL1) looks for an update.
#define SF_STAGE 0x00000      // received firmware
#define SF_META 0x30000       // "there is an update": size and magic numbers
#define SF_KV_A 0x31000       // settings, keys, counters (store.cpp)
#define SF_KV_B 0x32000
#define SF_AUX 0x33000        // received NFC content
#define SF_IMAGES 0x34000     // up to the end of the chip: a ring of images (image.cpp)

// Internal flash
#define APP_BASE 0x4000       // behind the bootloader
#define APP_MAX 0x2C000
