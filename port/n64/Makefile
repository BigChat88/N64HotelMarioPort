# port/n64/Makefile - the N64 build, with libdragon (n64brew/libdragon). Run from the repository's root, inside the
# toolchain container: tools/build_n64.py does that. Needs build/recomp (tools/build_port.py) and build/n64/fs
# (the packed files from your disc, tools/build_n64.py).
#
# Output: build/n64/HotelMario.z64. It holds the game from your own disc: keep it to yourself.

BUILD_DIR = build/n64/obj
N64_MKDFS_ROOT = build/n64/fs
include $(N64_INST)/include/n64.mk

N64_ROM_TITLE = "Hotel Mario"
N64_ROM_SAVETYPE = eeprom16k
N64_ROM_REGIONFREE = true

MUSASHI = tools/ext/Musashi
RECOMP_SRC  = $(wildcard build/recomp/*.c)
RUNTIME_SRC = $(filter-out port/window.c port/audio.c port/gamefiles.c port/display.c,$(wildcard port/*.c))
N64_SRC     = port/n64/window_n64.c port/n64/audio_n64.c port/n64/display_n64.c port/n64/discpak.c \
              port/n64/inflate.c port/n64/xa_codec.c port/n64/intro_n64.c
MUSASHI_SRC = $(MUSASHI)/m68kcpu.c $(MUSASHI)/m68kops.c $(MUSASHI)/softfloat/softfloat.c

RECOMP_OBJ  = $(RECOMP_SRC:%.c=$(BUILD_DIR)/%.o)
RUNTIME_OBJ = $(RUNTIME_SRC:%.c=$(BUILD_DIR)/%.o) $(N64_SRC:%.c=$(BUILD_DIR)/%.o)
MUSASHI_OBJ = $(MUSASHI_SRC:%.c=$(BUILD_DIR)/%.o)

# The upstream code is written for -w on every platform; libdragon's -Werror would stop on its old-style C
COMMON = -w -fno-strict-aliasing -ftrivial-auto-var-init=zero -Iport -Iport/n64 -I$(MUSASHI) '-DMUSASHI_CNF="musashi_conf.h"'
ifeq ($(N64_TRACE),1)
COMMON += -DN64_TRACE
endif
# Test ROMs: N64_INPUT='30000:b1,36000:b1' plays that input script (port/inputscript.c) instead of the pad,
# N64_SHOTS='20,40' writes the picture to the log at those seconds (tools/n64/log_shots.py), N64_TRACE=1 the --trace log
# N64_CHECK=1 decodes every line the display keeps again and logs those that changed unseen (stale lines)
ifeq ($(N64_CHECK),1)
COMMON += -DN64_CHECK
endif
# N64_PROF='70,130' samples where the CPU is 2000 times a second between those seconds and logs the busiest
# addresses ([prof] lines; tools/n64/prof_report.py names the functions)
ifneq ($(N64_PROF),)
COMMON += -DN64_PROF=$(N64_PROF)
LDFLAGS += --wrap=memset --wrap=memcmp --wrap=memcpy
endif
ifneq ($(N64_SHOTS),)
COMMON += -DN64_SHOTS=$(N64_SHOTS)
endif
ifneq ($(N64_INPUT),)
COMMON += '-DN64_INPUT="$(N64_INPUT)"'
endif
# N64_POKE='ms:addr=value;...' writes words into the CD-i memory at those times; N64_SAVE=080f starts with a save
ifneq ($(N64_POKE),)
COMMON += '-DN64_POKE="$(N64_POKE)"'
endif
ifneq ($(N64_SAVE),)
COMMON += -DN64_SAVE=0x$(N64_SAVE)
endif
# The test options are recorded: when they change (a test ROM, then a normal one), the N64 files are built again, so a
# normal ROM never keeps a test option
.DEFAULT_GOAL := all
TEST_FLAGS := $(BUILD_DIR)/test_flags.txt
$(shell mkdir -p $(BUILD_DIR) && echo '$(N64_TRACE)|$(N64_INPUT)|$(N64_SHOTS)|$(N64_CHECK)|$(N64_PROF)|$(N64_POKE)|$(N64_SAVE)' > $(TEST_FLAGS).new && \
        (cmp -s $(TEST_FLAGS).new $(TEST_FLAGS) || cp $(TEST_FLAGS).new $(TEST_FLAGS)))
$(N64_SRC:%.c=$(BUILD_DIR)/%.o) $(BUILD_DIR)/port/inputscript.o $(BUILD_DIR)/port/interp.o: $(TEST_FLAGS)

$(RECOMP_OBJ):  CFLAGS += $(COMMON) -Os -include port/n64/n64_recomp.h
$(RUNTIME_OBJ): CFLAGS += $(COMMON) -include port/n64/n64_prefix.h
$(MUSASHI_OBJ): CFLAGS += $(COMMON) -include port/n64/n64_prefix.h

all: build/n64/HotelMario.z64

build/n64/HotelMario.z64: $(BUILD_DIR)/HotelMario.dfs
$(BUILD_DIR)/HotelMario.dfs: $(wildcard build/n64/fs/*)
$(BUILD_DIR)/HotelMario.elf: $(RECOMP_OBJ) $(RUNTIME_OBJ) $(MUSASHI_OBJ)

# n64.mk names the ROM after the ELF in BUILD_DIR; the ROM goes one folder up
build/n64/HotelMario.z64: $(BUILD_DIR)/HotelMario.elf
	@echo "    [Z64] $@"
	$(N64_SYM) $< $<.sym
	cp $< $<.stripped
	$(N64_STRIP) -s $<.stripped
	$(N64_ELFCOMPRESS) -o $(dir $<) -c $(N64_ROM_ELFCOMPRESS) $<.stripped
	@rm -f $@
	$(N64_TOOL) $(N64_TOOLFLAGS) --toc --output $@ --align 256 $<.stripped --align 8 $<.sym --align 16 $(BUILD_DIR)/HotelMario.dfs
	$(N64_ED64ROMCONFIG) $(N64_ED64ROMCONFIGFLAGS) $@

clean:
	rm -rf $(BUILD_DIR) build/n64/HotelMario.z64

# every .d below BUILD_DIR (make's ** is only one folder deep: the recompiled code never saw m68k.h change)
-include $(shell find $(BUILD_DIR) -name "*.d" 2>/dev/null)

.PHONY: all clean
