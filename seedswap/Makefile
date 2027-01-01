ifeq ($(strip $(DEVKITPRO)),)
$(error "Please set DEVKITPRO in your environment")
endif

TARGET := seedswap
VERSION := 1.13.0
ADD_TO_HOME := 1
EDITION_HOSTS := 0
BUILD := build
PREFIX := $(DEVKITPRO)/devkitA64/bin/aarch64-none-elf-
include $(DEVKITPRO)/libounce/switch2_cpu.mk

ARCH := $(SWITCH2_CPU) -mtp=soft -fPIE
CFLAGS := $(ARCH) -std=gnu11 -O2 -Wall -Wextra -Werror -Wno-format-truncation -ffunction-sections -fdata-sections \
    -D__SWITCH__ -D__SWITCH2__ -DADD_TO_HOME=$(ADD_TO_HOME) -DEDITION_HOSTS=$(EDITION_HOSTS) \
    -DSEEDSWAP_VERSION=\"$(VERSION)\" \
    -I$(DEVKITPRO)/portlibs/switch2/include -I$(DEVKITPRO)/libounce/include -I$(DEVKITPRO)/portlibs/switch/include
CXXFLAGS := $(ARCH) -std=gnu++23 -O2 -Wall -Wextra -Wno-format-truncation -Wno-tautological-compare -Wno-missing-field-initializers -ffunction-sections -fdata-sections \
    -D__SWITCH__ -D__SWITCH2__ -DADD_TO_HOME=$(ADD_TO_HOME) -DSEEDSWAP_VERSION=\"$(VERSION)\" \
    -I$(DEVKITPRO)/portlibs/switch2/include -I$(DEVKITPRO)/libounce/include -I$(DEVKITPRO)/portlibs/switch/include -Isource/vendor/libhaze/include
LDFLAGS := $(ARCH) -specs=$(DEVKITPRO)/libounce/switch.specs -Wl,--gc-sections
LIBS := -L$(DEVKITPRO)/portlibs/switch2/lib -L$(DEVKITPRO)/libounce/lib -L$(DEVKITPRO)/portlibs/switch/lib -lzstd -lz -ljson-c -lnx -lm

all: $(TARGET).nro

$(BUILD):
	mkdir -p $@

SOURCES := main ui model util gfx nsp plat_switch font_data compat_game crypto dlcpkg dumpcheck users aoc dlc_game ncz pkg stage fixes compat_words convert mods hosts klfs home home_prebuild vfs_split wb nup nupkg titleinfo stand nup_stream nup_home update nsdpkg
COMPAT := a64 nsofile cmpt compat
HAZE_SOURCES := async_usb_server device_properties event_reactor haze ptp_object_database ptp_object_heap \
    ptp_responder_mtp_operations ptp_responder_ptp_operations ptp_responder usb_session threaded_file_transfer log
NSD := $(patsubst source/vendor/nsd/%.c,%,$(wildcard source/vendor/nsd/*.c))
OBJS := $(addprefix $(BUILD)/,$(addsuffix .o,$(SOURCES))) $(addprefix $(BUILD)/compat_,$(addsuffix .o,$(COMPAT))) \
    $(BUILD)/stb_impl.o $(BUILD)/zbic.o $(BUILD)/sigplugin.o $(BUILD)/standinmod.o $(BUILD)/mtp_install.o \
    $(addprefix $(BUILD)/nsd_,$(addsuffix .o,$(NSD))) \
    $(addprefix $(BUILD)/haze_,$(addsuffix .o,$(HAZE_SOURCES)))
HEADERS := $(wildcard source/*.h) $(wildcard source/compat/*.h)
HAZE_HEADERS := $(shell find source/vendor/libhaze/include -name '*.h' -o -name '*.hpp')

$(BUILD)/%.o: source/%.c $(HEADERS) | $(BUILD)
	$(PREFIX)gcc $(CFLAGS) -c $< -o $@

$(BUILD)/mtp_install.o: source/mtp_install.cpp $(HEADERS) $(HAZE_HEADERS) | $(BUILD)
	$(PREFIX)g++ $(CXXFLAGS) -c $< -o $@

$(BUILD)/haze_%.o: source/vendor/libhaze/source/%.cpp $(HAZE_HEADERS) | $(BUILD)
	$(PREFIX)g++ $(CXXFLAGS) -Wno-unused-parameter -Wno-implicit-fallthrough -c $< -o $@

$(BUILD)/compat_%.o: source/compat/%.c $(HEADERS) | $(BUILD)
	$(PREFIX)gcc $(CFLAGS) -O3 -c $< -o $@

$(BUILD)/sigplugin.o: source/sigplugin.S plugin/seedswap-sig.nso | $(BUILD)
	$(PREFIX)gcc $(ARCH) -c $< -o $@

$(BUILD)/standinmod.o: source/standinmod.S standin/standin.nso | $(BUILD)
	$(PREFIX)gcc $(ARCH) -c $< -o $@

$(BUILD)/nsd_%.o: source/vendor/nsd/%.c $(wildcard source/vendor/nsd/*.h) | $(BUILD)
	$(PREFIX)gcc $(CFLAGS) -c $< -o $@

$(BUILD)/stb_impl.o: source/stb_impl.c source/stb_cfg.h | $(BUILD)
	$(PREFIX)gcc $(filter-out -Werror,$(CFLAGS)) -w -c $< -o $@

$(BUILD)/zbic.o: source/zbic.c source/vendor/zstd-zbic/zstd.inc | $(BUILD)
	$(PREFIX)gcc $(filter-out -Werror,$(CFLAGS)) -w -c $< -o $@.full
	$(PREFIX)objcopy --keep-global-symbol=zbic_decompress $@.full $@

$(BUILD)/$(TARGET).elf: $(OBJS)
	$(PREFIX)g++ $(LDFLAGS) $^ $(LIBS) -o $@

$(BUILD)/$(TARGET).nacp: | $(BUILD)
	$(DEVKITPRO)/tools/bin/nacptool --create "SeedSwap" "local" "$(VERSION)" $@

$(TARGET).nro: $(BUILD)/$(TARGET).elf $(BUILD)/$(TARGET).nacp assets/icon.jpg
	$(DEVKITPRO)/tools/bin/elf2nro $< $@ --nacp=$(BUILD)/$(TARGET).nacp --icon=assets/icon.jpg

clean:
	rm -rf $(BUILD) $(TARGET).nro

.PHONY: all clean
