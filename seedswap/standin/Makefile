# SPDX-License-Identifier: GPL-2.0-only
ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment")
endif

BUILD := build
PYTHON ?= python3
PREFIX := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
include $(DEVKITPRO)/libounce/switch2_cpu.mk
ARCH := $(SWITCH2_CPU) -mtp=soft -fPIC
CFLAGS := $(ARCH) -std=gnu11 -O2 -Wall -Wextra -Werror -fvisibility=hidden \
    -ffunction-sections -fno-stack-protector -ffreestanding \
    -D__SWITCH__ -D__SWITCH2__ -I$(DEVKITPRO)/portlibs/switch2/include -I$(DEVKITPRO)/libounce/include

all: standin.nso

$(BUILD):
	mkdir -p $@

$(BUILD)/%.o: source/%.c | $(BUILD)
	$(PREFIX)gcc $(CFLAGS) -c $< -o $@

$(BUILD)/%.o: source/%.s | $(BUILD)
	$(PREFIX)gcc $(ARCH) -c $< -o $@

$(BUILD)/standin.elf: $(BUILD)/crt0.o $(BUILD)/hooks.o $(BUILD)/standin.o standin.ld
	$(PREFIX)gcc $(ARCH) -nostartfiles -shared -Wl,-T,standin.ld -Wl,--gc-sections \
	    -Wl,-z,text -Wl,--build-id=sha1 -Wl,--hash-style=sysv -Wl,-init=standinInit \
	    -Wl,-Bsymbolic -Wl,--exclude-libs=ALL \
	    $(BUILD)/crt0.o $(BUILD)/hooks.o $(BUILD)/standin.o -L$(DEVKITPRO)/libounce/lib -lounce_core -lc -lgcc -o $@

standin.nso: $(BUILD)/standin.elf
	$(DEVKITPRO)/tools/bin/elf2nso $< $(BUILD)/standin.lz4.nso
	$(PYTHON) nso_plain.py $(BUILD)/standin.lz4.nso $@

clean:
	rm -rf $(BUILD) standin.nso

.PHONY: all clean
