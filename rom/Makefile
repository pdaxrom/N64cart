all: n64cart-manager.z64
.PHONY: all

BUILD_DIR = build
include $(N64_INST)/include/n64.mk

ifeq (Darwin,$(shell uname -s))
SED = gsed
else
SED = sed
endif

ASFLAGS += -x assembler-with-cpp
CFLAGS += -Wno-error=unused-but-set-variable -Wno-error=unused-function -Isrc -Iusb -DROMFS_NO_INTERNAL_BUFFERS -DN64
CFLAGS += -DWITH_FONT_FILE=\"$(CURDIR)/$(BUILD_DIR)/wy700font-regular.h\"

CFLAGS += -DFIRMWARE_VERSION=$(shell sed -n 's/.*FIRMWARE_VERSION.*\(0x[0-9a-fA-F]*\).*/\1/p' ../fw/CMakeLists.txt) -DGIT_HASH=\"$(shell git log -1 --format=%h)\"

ifeq (v2,$(BOARD))
CFLAGS += -DDISABLE_RGB_LED
endif

ifeq (pico,$(BOARD))
CFLAGS += -DDISABLE_FLASH_ADDR_32=1 -DDISABLE_RGB_LED
endif

ifeq (pico-lite,$(BOARD))
CFLAGS += -DDISABLE_FLASH_ADDR_32=1 -DDISABLE_UART -DDISABLE_RGB_LED
endif

RSVG_CONVERT ?= $(shell command -v rsvg-convert 2>/dev/null)
MAGICK ?= $(shell command -v magick 2>/dev/null)

GENERATED_HDRS = $(BUILD_DIR)/wy700font-regular.h

ifneq (,$(and $(RSVG_CONVERT),$(MAGICK)))
CFLAGS += -DWITH_USB_ICON_FILE=\"$(CURDIR)/$(BUILD_DIR)/n64cart-icon.h\" -DUSB_ICON_WIDTH=96 -DUSB_ICON_HEIGHT=96
GENERATED_HDRS += $(BUILD_DIR)/n64cart-icon.h
endif

SRC = $(sort $(wildcard src/*.c src/core/*.c src/ui/*.c src/screens/*.c src/ext/*.c src/usb/*.c)) \
      ../fw/romfs/romfs.c ../fw/romfs/newlib-romfs.c
ASMSRC = $(sort $(wildcard src/ext/*.S))

OBJS = $(SRC:%.c=$(BUILD_DIR)/%.o)
ASMOBJS = $(ASMSRC:%.S=$(BUILD_DIR)/%.o)

DEPS = $(SRC:%.c=$(BUILD_DIR)/%.d)
ASMDEPS = $(ASMSRC:%.S=$(BUILD_DIR)/%.d)

#$(BUILD_DIR)/wy700font-regular.sprite: assets/wy700font-regular.png
$(BUILD_DIR)/wy700font-regular.sprite: assets/wy700font-bold.png
	@mkdir -p $(dir $@)
	@echo "    [SPRITE] $@"
	$(N64_MKSPRITE) 32 32 8 "$<" "$@"

$(BUILD_DIR)/wy700font-regular.h: $(BUILD_DIR)/wy700font-regular.sprite
	cd $(BUILD_DIR) && xxd -i wy700font-regular.sprite wy700font-regular.h
	$(SED) -i 's/unsigned char /static const unsigned char /g' $@
	$(SED) -i 's/unsigned int /\/\/static const unsigned int /g' $@

$(BUILD_DIR)/n64cart-icon.png: ../utils/romfs-gui/icons/icon.svg
	@mkdir -p $(dir $@)
	$(RSVG_CONVERT) -w 96 -h 96 -o "$@" "$<"

$(BUILD_DIR)/n64cart-icon.rgba: $(BUILD_DIR)/n64cart-icon.png
	$(MAGICK) "$<" -depth 8 rgba:"$@"

$(BUILD_DIR)/n64cart-icon.h: $(BUILD_DIR)/n64cart-icon.rgba
	cd $(BUILD_DIR) && xxd -i n64cart-icon.rgba n64cart-icon.h
	$(SED) -i 's/unsigned char /static const unsigned char /g' $@
	$(SED) -i 's/unsigned int /\/\/static const unsigned int /g' $@

$(BUILD_DIR)/src/ui/ui_core.o: $(BUILD_DIR)/wy700font-regular.h
ifneq (,$(and $(RSVG_CONVERT),$(MAGICK)))
$(BUILD_DIR)/src/core/usb_mgr.o: $(BUILD_DIR)/n64cart-icon.h
endif

n64cart-manager.z64: N64_ROM_TITLE = "n64cart-manager"

$(BUILD_DIR)/n64cart-manager.elf: $(GENERATED_HDRS) $(OBJS) $(ASMOBJS)

clean:
	rm -rf $(BUILD_DIR) fw *.z64

.PHONY: clean upload

-include $(DEPS)
-include $(ASMDEPS)
