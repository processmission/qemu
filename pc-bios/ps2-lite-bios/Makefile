#
# Sony PlayStation 2 lite BIOS Makefile
#
# Copyright (c) 2026 Process Mission
# Copyright (c) 2026 Mig Yang <temashking@foxmail.com>
#
# SPDX-License-Identifier: GPL-2.0-or-later
#

include config.mak
VPATH=$(SRC_DIR)
all: ps2-lite-bios.bin

NULL :=
SPACE := $(NULL) #
TARGET_PREFIX := $(patsubst %/,%:$(SPACE),$(TARGET_DIR))

quiet-@ = $(if $(V),,@$(if $1,printf "%s\n" "$(TARGET_PREFIX)$1" && ,))
quiet-command = $(call quiet-@,$2 $@)$1

EXTRA_CFLAGS += -march=r3000 -mabi=32 -EL -msoft-float \
	-mno-abicalls -fno-pic -G0 -ffreestanding -nostdlib

OBJS = reset.o ee.o iop_entry.o romdir.o iop_kernel.o sif.o services.o irx.o

%.o: %.S lite-bios.h Makefile config.mak
	$(call quiet-command, $(CC) $(EXTRA_CFLAGS) -c -o $@ $<,Assembling)

%.o: %.c iop.h lite-bios.h Makefile config.mak
	$(call quiet-command, $(CC) $(EXTRA_CFLAGS) -Os -Wall -fno-common \
		-fno-strict-aliasing -fno-stack-protector \
		-fno-asynchronous-unwind-tables -c -o $@ $<,Compiling)

ps2-lite-bios.elf: $(OBJS) lite-bios.lds Makefile config.mak
	$(call quiet-command, $(LD) $(LDFLAGS) -nostdlib \
		-T$(SRC_DIR)/lite-bios.lds -EL -o $@ $(OBJS),Linking)

%.bin: %.elf
	$(call quiet-command, $(OBJCOPY) -O binary $< $@,Extracting raw object)

clean:
	rm -f *.o ps2-lite-bios.bin ps2-lite-bios.elf *~

distclean: clean

.PHONY: all clean distclean
