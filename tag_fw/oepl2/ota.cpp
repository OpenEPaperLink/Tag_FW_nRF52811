// Firmware updates: check what was received, then leave it to the bootloader, which copies it over this firmware
#include <Arduino.h>

#include "app.h"
#include "flashmap.h"
#include "net.h"
#include "spiflash.h"

#define STR2(x) #x
#define STR(x) STR2(x)
#define MARK "OEPL2-FW/"
#define MARK_LEN (sizeof(MARK) - 1)
extern const char fwMarker[];
const char fwMarker[] __attribute__((used)) = MARK BUILD_NAME "/" STR(FW_VER);

struct FwMeta {  // what the bootloader looks for
    uint32_t size, magic1, magic2;
    uint32_t crc, crcMagic;  // from here on only the newer one
};
#define MAGIC1 0xABBAABBA
#define MAGIC2 0xDEADBEEF
#define CRC_MAGIC 0x32435243  // "CRC2"

static uint32_t crc32(uint32_t c, const uint8_t *p, uint32_t n) {
    static const uint32_t t[16] = {0x00000000, 0x1DB71064, 0x3B6E20C8, 0x26D930AC, 0x76DC4190, 0x6B6B51F4, 0x4DB26158, 0x5005713C,
                                   0xEDB88320, 0xF00F9344, 0xD6D6A3E8, 0xCB61B38C, 0x9B64C2B0, 0x86D3D2D4, 0xA00AE278, 0xBDBDF21C};
    while (n--) {
        c ^= *p++;
        c = c >> 4 ^ t[c & 15];
        c = c >> 4 ^ t[c & 15];
    }
    return c;
}

static uint32_t mCrc;

uint8_t otaCheck(uint32_t size, bool force) {
    uint32_t v[2];
    uint8_t *b, result = OTA_BAD;
    size_t build = strrchr(fwMarker, '/') - fwMarker;  // length up to the version
    if (bootState() == BOOT_UNFINISHED) return OTA_NO_BOOTLOADER;  // nothing would apply it, and it would stay staged
    sfRead(SF_STAGE, v, 8);
    if (size < 8192 || size > APP_MAX || (v[0] & 3) || v[0] <= 0x20000000 || v[0] > 0x20006000 || !(v[1] & 1) || v[1] < APP_BASE || v[1] >= APP_BASE + size) return OTA_BAD;
    b = (uint8_t *)malloc(1024 + 64);
    if (!b) return OTA_BAD;
    mCrc = 0xFFFFFFFF;
    for (uint32_t o = 0; o < size; o += 1024) {
        memset(b, 0, 1024 + 64);
        sfRead(SF_STAGE + o, b, size - o < 1024 + 64 ? size - o : 1024 + 64);  // overlap: a marker is never cut in two
        mCrc = crc32(mCrc, b, size - o < 1024 ? size - o : 1024);
        for (int i = 0; i < 1024; i++) {
            if (result != OTA_BAD || b[i] != 'O' || memcmp(b + i, fwMarker, MARK_LEN)) continue;
            if (!memcmp(b + i, fwMarker, strlen(fwMarker) + 1)) result = force ? OTA_OK : OTA_SAME;
            else if (!memcmp(b + i, fwMarker, build + 1)) result = OTA_OK;
            else result = force ? OTA_OK : OTA_OTHER_BUILD;
        }
    }
    mCrc = ~mCrc;
    free(b);
    return result;
}

void otaApply(uint32_t size) {
    if (otaCheck(size, true) != OTA_OK) {
        printf("ota: the received firmware is damaged\n");
        S.otaPending = 0;
        S.flags |= 0x20;
        return;
    }
    struct FwMeta m = {size, MAGIC1, MAGIC2, mCrc, CRC_MAGIC};
    if (!sfErase(SF_META, SF_SECTOR) || !sfWrite(SF_META, &m, sizeof(m))) {
        printf("ota: flash error\n");
        S.otaPending = 0;
        return;
    }
    printf("ota: %lu bytes, crc %08lx: over to the bootloader\n", size, mCrc);
    delay(50);
    NVIC_SystemReset();
}
