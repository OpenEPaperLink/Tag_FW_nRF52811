# OEPL2 firmware for the nRF52811 tags. make -j8 [V=0228] [LOG=1] [D="-DFAST_TIMERS"] [B=build-dir]
CROSS ?= arm-none-eabi-
V ?= 0228
B ?= build
D ?=
FW := ..
CORE := $(FW)/core/packages/framework-arduinonordicnrf5
NRF := $(CORE)/cores/nRF5
SDK := $(NRF)/SDK/components
VAR := $(CORE)/variants/nRF52811
HAL := $(FW)/hal/Newton_M3_nRF52811
COMMON := $(FW)/../common

SRC := $(wildcard *.cpp) $(wildcard *.c) \
 $(addprefix $(HAL)/,HAL_Newton_M3.cpp epd_spi.cpp pinwake.cpp tagtype_db.cpp) \
 $(wildcard $(FW)/src/epd_driver/*.cpp) $(FW)/src/drawing.cpp $(FW)/src/compression.cpp \
 $(COMMON)/QRCode/src/qrcode.c $(COMMON)/uzlib/src/tinflate.c $(COMMON)/uzlib/src/tinfzlib.c $(COMMON)/uzlib/src/adler32.c $(COMMON)/uzlib/src/crc32.c \
 $(filter-out $(NRF)/WInterrupts.c,$(wildcard $(NRF)/*.c)) $(filter-out $(NRF)/WMath.cpp,$(wildcard $(NRF)/*.cpp)) $(VAR)/variant.cpp \
 $(SDK)/toolchain/system_nrf52.c $(SDK)/toolchain/gcc/gcc_startup_nrf52811.S
OBJ := $(addprefix $(B)/,$(notdir $(addsuffix .o,$(basename $(SRC)))))
VPATH := $(sort $(dir $(SRC)))

INC := -I. -I$(FW)/include -I$(FW)/src -I$(HAL) -I$(FW) -I$(COMMON)/QRCode/src -I$(NRF) -I$(VAR) \
 $(addprefix -isystem $(SDK)/,device drivers_nrf/delay toolchain toolchain/CMSIS/Include toolchain/gcc)
# (epd_spi.cpp has the handler under the name of the nRF52832)
DEF := -DSPIM1_SPIS1_TWIM1_TWIS1_SPI1_TWI1_IRQHandler=SPIM0_SPIS0_SPI0_IRQHandler -DARDUINO=10805 -DF_CPU=64000000L -DARDUINO_ARCH_NRF5 -DARDUINO_NRF52_DK -DNRF5 -DNRF52811 -DNRF52811_XXAA -DUSE_LFRC -DFW_VER=$(V) $(D)
# Release builds have no UART log (quiet.h); LOG=1 keeps it, for debugging and the test options that print
LOG ?=
ifeq ($(LOG),)
DEF += -DQUIET
QF := -include quiet.h -Wno-unused-variable -Wno-unused-but-set-variable
endif
# the bootloader the firmware carries, for BOOT_UPDATE (bootupd.cpp)
BOOT ?= $(FW)/../tag_bootloader/build/boot.bin
DEF += -DBOOT_BIN=\"$(abspath $(BOOT))\"

CPU := -mthumb -mcpu=cortex-m4 -mfloat-abi=soft
CF := $(CPU) -Os -g -ffunction-sections -fdata-sections -Wall -Wno-format -MMD $(INC) $(DEF) $(QF)

all: $(B)/fw.bin
$(B)/bootupd.o: $(BOOT)
$(BOOT):
	$(MAKE) -C $(FW)/../tag_bootloader
$(B)/fw.elf: $(OBJ) app.ld
	$(CROSS)g++ $(CPU) -Os -Wl,--gc-sections --specs=nano.specs --specs=nosys.specs -L$(SDK)/toolchain/gcc -Tapp.ld -Wl,-Map=$(B)/fw.map -Wl,--no-warn-rwx-segments $(OBJ) -lm -o $@
	$(CROSS)size $@
$(B)/fw.bin: $(B)/fw.elf
	$(CROSS)objcopy -O binary $< $@
$(B)/%.o: %.cpp | $(B)
	$(CROSS)g++ $(CF) -std=gnu++11 -fno-rtti -fno-exceptions -fno-threadsafe-statics -c $< -o $@
$(B)/%.o: %.c | $(B)
	$(CROSS)gcc $(CF) -c $< -o $@
$(B)/%.o: %.S | $(B)
	$(CROSS)gcc $(CPU) $(INC) $(DEF) -c $< -o $@
$(B):
	mkdir -p $@
clean:
	rm -rf $(B)
.PHONY: all clean
-include $(OBJ:.o=.d)
