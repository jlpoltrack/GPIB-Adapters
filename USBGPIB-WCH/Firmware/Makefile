# USBGPIB-WCH firmware (CH32X035G8U6). Toolchain: xPack riscv-none-elf-gcc (newlib-nano), as LANGPIB-WCH.
# No bootloader of our own: the app takes the whole flash from 0x08000000; WCH's ROM ISP (wchisp) updates it.

PROJECT   := usbgpib-wch
BUILD     := build
# BENCH=1: USB comes up with no instrument (separate objects, never ships), as USBGPIB-STM32's
ifdef BENCH
BUILD     := build/bench
DEFS      := -DBENCH_NO_BUS
endif
CROSS     ?= $(firstword $(wildcard $(HOME)/opt/xpack-riscv-none-elf-gcc-*/bin/))riscv-none-elf-
CC        := $(CROSS)gcc
OBJCOPY   := $(CROSS)objcopy
OBJDUMP   := $(CROSS)objdump
SIZE      := $(CROSS)size
HOSTCC    ?= cc
WCHISP    ?= wchisp
APP_VID   := $(shell sed -n 's/.*APP_USB_VID *0x\([0-9A-Fa-f]*\).*/\1/p' src/app_config.h)
APP_PID   := $(shell sed -n 's/.*APP_USB_PID *0x\([0-9A-Fa-f]*\).*/\1/p' src/app_config.h)

TUSB      := lib/tinyusb
GPIB_CORE := ../../gpib-core
include $(GPIB_CORE)/gpib-core.mk

SRC_C := \
	src/main.c src/board.c src/trap.c src/dcd_ch32x035.c \
	$(GPIB_CORE_SRC) \
	$(TUSB)/src/tusb.c \
	$(TUSB)/src/common/tusb_fifo.c \
	$(TUSB)/src/device/usbd.c \
	$(TUSB)/src/class/cdc/cdc_device.c \
	$(TUSB)/src/class/dfu/dfu_rt_device.c

SRC_S := src/startup.S

# No SIM=1 build (as LANGPIB-WCH has): gpib-core's simulated instrument needs about 13 KB of the 20 KB RAM
INC := src lib/wch $(GPIB_CORE_INC) $(TUSB)/src

# QingKe V4C: rv32imac plus WCH extensions; newlib-nano's multilib is plain rv32imac
ARCH := -march=rv32imac_zicsr_zifencei -mabi=ilp32 -msmall-data-limit=8

CFLAGS := $(ARCH) $(addprefix -I,$(INC)) \
	-std=gnu11 -Os -g3 -ffunction-sections -fdata-sections \
	-Wall -Wextra -Werror -MMD -MP $(DEFS)

LDFLAGS := $(ARCH) -T ch32x035_app.ld -nostartfiles -Wl,--gc-sections \
	-Wl,-Map=$(BUILD)/$(PROJECT).map -Wl,--print-memory-usage --specs=nano.specs --specs=nosys.specs

# ../ becomes _/ so gpib-core's objects stay inside $(BUILD) (each build keeps its own)
OBJ := $(addprefix $(BUILD)/,$(subst ../,_/,$(SRC_C:.c=.o) $(SRC_S:.S=.o)))

all: $(BUILD)/$(PROJECT).bin $(BUILD)/$(PROJECT).hex $(BUILD)/$(PROJECT).lst
	@$(SIZE) $(BUILD)/$(PROJECT).elf

$(BUILD)/%.o: %.c
	@mkdir -p $(dir $@)
	@echo "CC  $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/_/_/%.o: ../../%.c
	@mkdir -p $(dir $@)
	@echo "CC  $<"
	@$(CC) $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: %.S
	@mkdir -p $(dir $@)
	@echo "AS  $<"
	@$(CC) $(ARCH) -c $< -o $@

$(BUILD)/$(PROJECT).elf: $(OBJ) ch32x035_app.ld
	@echo "LD  $@"
	@$(CC) $(LDFLAGS) $(OBJ) -o $@

$(BUILD)/%.bin: $(BUILD)/%.elf
	@$(OBJCOPY) -O binary $< $@

$(BUILD)/%.hex: $(BUILD)/%.elf
	@$(OBJCOPY) -O ihex $< $@

$(BUILD)/%.lst: $(BUILD)/%.elf
	@$(OBJDUMP) -d -S $< > $@

# ROM ISP over USB (a jumper on J2 while plugging in, or 'make isp' from a running adapter). A blank chip that arrives
# read-protected fails verify: run '$(WCHISP) config reset' once first (docs/firmware.md).
flash: all
	$(WCHISP) flash $(BUILD)/$(PROJECT).bin

# A running adapter: DFU_DETACH (dfu-util -e) drops it into the ROM ISP, then wchisp flashes it
isp: all
	-dfu-util -e -d $(APP_VID):$(APP_PID)
	sleep 2
	$(WCHISP) flash $(BUILD)/$(PROJECT).bin

# clangd: the same flags for editor diagnostics
compile_flags.txt: Makefile
	@printf '%s\n' --target=riscv32-unknown-elf $(addprefix -I,$(INC)) -std=gnu11 > $@

# --- Host tests: gpib-core's, then this board's pin layer on a mock GPIO --------------------------------------
TEST_FLAGS := -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined -Itest -Isrc

test:
	$(MAKE) -C $(GPIB_CORE) test
	@mkdir -p $(BUILD)/test
	@$(HOSTCC) $(TEST_FLAGS) test/test_pins.c -o $(BUILD)/test/test_pins
	@$(BUILD)/test/test_pins

clean:
	rm -rf build

.PHONY: all flash isp test clean

-include $(OBJ:.o=.d)
