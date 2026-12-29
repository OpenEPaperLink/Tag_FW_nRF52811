# The bootloader without PlatformIO: make -j8
CROSS ?= arm-none-eabi-
B ?= build
CORE := ../tag_fw/core/packages/framework-arduinonordicnrf5
NRF := $(CORE)/cores/nRF5
SDK := $(NRF)/SDK/components
VAR := $(CORE)/variants/nRF52811
SRC := $(wildcard src/*.cpp) $(wildcard $(NRF)/*.c) $(filter-out $(NRF)/WMath.cpp,$(wildcard $(NRF)/*.cpp)) \
 $(VAR)/variant.cpp $(SDK)/toolchain/system_nrf52.c $(SDK)/toolchain/gcc/gcc_startup_nrf52811.S
# (the core has a main.cpp too, so the object names keep the path)
objname = $(patsubst %,$(B)/%.o,$(subst /,_,$(subst ../,,$(basename $(1)))))
OBJ := $(foreach s,$(SRC),$(call objname,$(s)))
INC := -Iinclude -Ihal/Newton_M3_nRF52811 -I$(NRF) -I$(VAR) $(addprefix -isystem $(SDK)/,device drivers_nrf/delay toolchain toolchain/CMSIS/Include toolchain/gcc)
CPU := -mthumb -mcpu=cortex-m4 -mfloat-abi=soft
CF := $(CPU) -Os -g -ffunction-sections -fdata-sections -Wall -Wno-format -MMD $(INC) -DARDUINO=10805 -DF_CPU=64000000L -DARDUINO_ARCH_NRF5 \
 -DARDUINO_NRF52_DK -DNRF5 -DNRF52811 -DNRF52811_XXAA -DUSE_LFRC
CXXF := $(CF) -std=gnu++11 -fno-rtti -fno-exceptions -fno-threadsafe-statics
LINK := $(CROSS)g++ $(CPU) -Os -Wl,--gc-sections --specs=nano.specs --specs=nosys.specs -L$(SDK)/toolchain/gcc -Tboot.ld -Wl,-Map=$(B)/boot.map

$(B)/boot.bin: $(B)/boot.elf
	$(CROSS)objcopy -O binary $< $@
$(B)/boot.elf: $(OBJ) boot.ld
	$(LINK) $(OBJ) -lm -o $@
	$(CROSS)size $@
define rule
$(call objname,$(1)): $(1) | $(B)
	$(if $(filter %.cpp,$(1)),$(CROSS)g++ $$(CXXF),$(CROSS)gcc $$(CF)) -c $$< -o $$@
endef
$(foreach s,$(SRC),$(eval $(call rule,$(s))))
$(B):
	mkdir -p $@
-include $(OBJ:.o=.d)
