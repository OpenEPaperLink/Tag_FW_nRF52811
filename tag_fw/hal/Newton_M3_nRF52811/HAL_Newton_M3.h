#include "zigbee.h"
#include "epd_spi.h"
#include "eeprom_spi.h"
#include "pinwake.h"
#include "led.h"

#define RADIO_FIRST_CHANNEL (11)  // 2.4-GHz channels start at 11

// #define eepromByte spiByte ??
#define eepromPrvSelect()            \
    do {                             \
        digitalWrite(FLASH_CS, LOW); \
    } while (0)
#define eepromPrvDeselect()           \
    do {                              \
        digitalWrite(FLASH_CS, HIGH); \
    } while (0)

#define LED_RED 16
#define LED_GREEN 17
#define LED_BLUE 18

#define BUTTON1 28
#define BUTTON2 29
#define BUTTON3 31
#define PEGHOOK_BUTTON 23

//Custom config magic number and start address
#define MAGIC_NUMBER 0xBAADBEEF
#define CUSTOM_SETUP_ADDR 0x30

#define EPD_RST 4
#define EPD_BS 2
#define EPD_CS 6
#define EPD_DC 5
#define EPD_BUSY 3
#define EPD_CLK 19
#define EPD_MOSI 20

// these are used by the UC8159 controller.
// EPD_HLT is External (EPD)EEPROM _CS
#define EPD_HLT 23
// This is the EEPROM MISO pin (from SPI EEPROM to nRF)
#define EPD_VPP 24

#define NFC_I2C_SDA 8
#define NFC_I2C_SCL 9
#define NFC_POWER 10
#define NFC_IRQ 11

#define FLASH_CS 12
#define FLASH_MISO 13
#define FLASH_CLK 14
#define FLASH_MOSI 15

#define EPD_POWER 7

// Can be used as wanted UART RXD and TXD are used for Debug output
#define DBG_RST 21
#define DBG_DL 22
#define DBG_TXD 25
#define DBG_RXD 26
#define DBG_TEST 27

void initRTC0(uint32_t ms);
void initRTC0Ticks(uint32_t ticks);
int8_t startHFCLK(void);
uint8_t isHFCLKstable(void);
void boardGetOwnMac(uint8_t *mac);
void sleepForMs(uint32_t ms);
void sleepwithinterrupts(uint32_t sleepinterval);
void resettimer();

extern uint16_t batteryVoltage;
extern bool lowBattery;
extern int8_t temperature;
//extern bool disablePinInterruptSleep;

void setupBatteryVoltage();
void getVoltage();
void setupTemperature();
void getTemperature();


class epdInterface {
   public:
    virtual ~epdInterface() {}  // the setup wizard and identifyTagInfo() delete a driver through this pointer
    virtual void epdSetup() = 0;
    virtual void epdEnterSleep() = 0;
    virtual void draw() = 0;
    virtual void drawNoWait() = 0;
    virtual void epdWaitRdy() = 0;
    virtual void selectLUT(uint8_t lut) = 0;
    uint8_t controllerType = 0;
    uint16_t Xres;
    uint16_t Yres;
    uint16_t effectiveXRes;
    uint16_t effectiveYRes;
    uint16_t XOffset = 0;
    uint16_t YOffset = 0;
    bool drawDirectionRight = false;
    bool epdMirrorV = false;
    bool epdMirrorH = false;
//    bool mirrorV = false;
//    bool mirrorH = false;
   protected:
    virtual void epdWriteDisplayData() = 0;
};

extern epdInterface* epd;

#define NRF_BOARDTYPE_REGULAR 0
#define NRF_BOARDTYPE_PEGHOOK 1
struct extraButtons{
    uint8_t buttons = 0;
    uint8_t buttonMode[8] = {0};
    uint8_t buttonPin[8] = {0};
};
struct tagSpecs {
    uint8_t buttonCount = 0;
    bool hasNFC = false;
    bool hasLED = false;
    bool ledInverted = false;
    uint8_t thirdColor = false;
    uint8_t boardType = NRF_BOARDTYPE_REGULAR;
    uint16_t macSuffix = 0x0000;
    uint8_t OEPLtype = 0;
    uint8_t solumType = 0;
    uint32_t imageSize = 0;
    bool uicrValid = true;  // false: empty or unknown UICR, the tag runs without a display
    extraButtons customSetup;
    bool custom = false;     // the display block (setup wizard, UICR 0x50) describes the display
    uint8_t customTurns = 0; // its quarter turns from picture to display memory
    char model[11] = "";     // the label block (UICR 0x60): model code on the label, e.g. EL075H3BRA
    char typeName[17] = "";  //   and a short type name, e.g. M3 Lite 6.8
};
// OEPL2 additions to the infopage, written by the setup wizard (OEPL2_Protocol spec/14):
//   0x50 display block (16): 'O' 'D' version crc8(4..15) | controller, driver(low 4: 1 unissd, 2 dualssd, 3 uc8151,
//        4 uc var43, 5 uc8159, 6 uc8179, 7 uc8159 var, 8 bwry, 9 dual uc bwry) colours(high 4), xres(2),
//        yres(2), hwType, geometry (b0 draw direction right, b1 mirror V, b2 mirror H, b4-5 quarter turns),
//        x offset, y offset, MAC suffix(2)
//   0x60 label block (32): 'O' 'L' version crc8(4..31) | model(10) typeName(16) FF FF
#define INFO_DISPLAY_ADDR 0x50
#define INFO_LABEL_ADDR 0x60
#define HW_M3_CUSTOM 0xEF  // hwType reported by a display the wizard set up (no OEPL type of its own)

extern tagSpecs tag;