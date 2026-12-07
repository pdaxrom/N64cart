# Run from this directory with N64_INST pointing to the libdragon toolchain.
SOURCE_DIR := $(abspath $(dir $(firstword $(MAKEFILE_LIST))))
OUT := $(abspath $(SOURCE_DIR)/../../build-save-rom)

.PHONY: all clean
ifeq ($(CURDIR),$(OUT))
all: n64cart-save-test.z64

BUILD_DIR := .
include $(N64_INST)/include/n64.mk

N64_ROM_TITLE := "N64cart Save Test"
N64_ROM_REGION := E

n64cart-save-test.z64: $(SOURCE_DIR)/Makefile
n64cart-save-test.elf: main.o
main.o: $(SOURCE_DIR)/Makefile

-include main.d
else
all:
	@mkdir -p "$(OUT)"
	$(MAKE) -C "$(OUT)" -f "$(SOURCE_DIR)/Makefile" all

clean:
	rm -rf "$(OUT)"
endif
