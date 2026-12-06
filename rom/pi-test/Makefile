# Run from this directory with N64_INST pointing to the libdragon toolchain.
SOURCE_DIR := $(abspath $(dir $(firstword $(MAKEFILE_LIST))))
OUT := $(abspath $(SOURCE_DIR)/../../build-pi-rom)

.PHONY: all
ifeq ($(CURDIR),$(OUT))
all: n64cart-pi-test.z64

BUILD_DIR := .
include $(N64_INST)/include/n64.mk

DATA_OFFSET := 2097152
CFLAGS += -DPI_DATA_OFFSET=$(DATA_OFFSET)
N64_ROM_TITLE := "N64cart PI Test"
N64_ROM_REGION := E
# n64tool interprets --offset relative to the end of the 4096-byte header.
N64_TOOLFILES += --offset $(shell expr $(DATA_OFFSET) - 4096) pattern.bin

n64cart-pi-test.z64: pattern.bin $(SOURCE_DIR)/Makefile
n64cart-pi-test.elf: main.o
main.o: $(SOURCE_DIR)/Makefile

HOST_CC ?= cc
make-pattern: $(SOURCE_DIR)/make-pattern.c $(SOURCE_DIR)/pattern.h
	$(HOST_CC) -std=c99 -O2 -Wall -Wextra -o $@ $<

pattern.bin: make-pattern
	./make-pattern > $@.tmp && mv $@.tmp $@

-include main.d
else
all:
	@mkdir -p "$(OUT)"
	$(MAKE) -C "$(OUT)" -f "$(SOURCE_DIR)/Makefile" all
endif
