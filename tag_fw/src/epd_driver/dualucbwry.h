#ifndef _EPD_DUALUCBWRY_H_
#define _EPD_DUALUCBWRY_H_

// 5.79" / 5.85" BWRY strip (792x272, 2 bits per pixel) with two controllers on one SPI bus, each driving one half
// of the width (396 columns). The controller is picked with command 0xA2 (0x01 = right half, 0x02 = left half,
// 0x00 = both).
class dualucbwry : public epdInterface {
   public:
    void epdSetup();
    void epdEnterSleep();
    void draw();
    void drawNoWait();
    void epdWaitRdy();
    void epdWriteDisplayData();
    void selectLUT(uint8_t lut);

   protected:
    void writeHalf(uint8_t controller, uint16_t xStart);
};

#endif
