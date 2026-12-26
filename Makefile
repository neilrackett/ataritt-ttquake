# Copyright (C) 2026 Neil Rackett
# SPDX-License-Identifier: GPL-3.0-or-later
#
# TTQuake: Quake for the Atari TT.
#
#   make           dist/TTQUAKE.TOS
#   make clean     removes build/ and the program (not the game data)
#   make play      plays it in a Hatari window (tools/play_hatari.sh)
#   make test TEST=tests/demo1.txt
#                  a test script headless in Hatari (tools/test_hatari.sh)
#   make emu       plays it with a SidecarT, in EmuMD's Hatari: the
#                  firmware built for EmuMD (make -C sidecart emu) on its
#                  cartridge port
#   make emutest TEST=tests/play.txt
#                  a test script headless with a SidecarT, likewise; the
#                  run is tmp/runs/sc and the script's name, or NAME
#   make tttests   dist/TESTS, the tests to run on a TT: RUNTESTS.TOS
#                  (tests/runtests_tt.c), the list it runs (tests/run.lst)
#                  and the tests; copy the folder beside TTQUAKE.TOS
#
# Built with the gcc 13 mintelf cross compiler from atarist-toolkit-docker.
# Run on the host, this Makefile runs the build in the toolkit through
# stcmd (STCMD_NO_TTY=1 stcmd make does the same by hand). Sources are in
# src/, objects in build/, the program in dist/ beside the ID1 folder that
# holds the game data you copy in.

CC := m68k-atari-mintelf-gcc
NM := m68k-atari-mintelf-nm

.DEFAULT_GOAL := all
.PHONY: all clean play test emu emutest tttests

TEST ?= tests/demo1.txt
EMUFW := $(CURDIR)/sidecart/build/ttquake-accelerator.mdfw

# In Hatari, on the host: each builds first
play: all
	tools/play_hatari.sh

test: all
	tools/test_hatari.sh $(or $(NAME),$(basename $(notdir $(TEST)))) $(TEST)

# With a SidecarT in EmuMD: the firmware for it is built first too
emu: all
	$(MAKE) -C sidecart emu
	MDFW=$(EMUFW) tools/play_hatari.sh

emutest: all
	$(MAKE) -C sidecart emu
	MDFW=$(EMUFW) tools/test_hatari.sh $(or $(NAME),sc$(basename $(notdir $(TEST)))) $(TEST)

ifeq ($(shell command -v $(CC) 2>/dev/null),)

# Not in the toolchain container: run the build there
export STCMD_NO_TTY = 1
export STCMD_QUIET = 1
all clean tttests:
	stcmd make $(MAKEOVERRIDES) $@

else

# Gamepads through Xpad: the lib/xpad submodule, pinned to a release. Only
# its consumer half (xpad.c): xpad_provider.c is for providers.
XPAD := lib/xpad/src

# The TT's 68030 and 68882: the 68020-60 libraries use the FPU, as Quake's
# floating point needs. No frame pointer: a6 is one more register.
CFLAGS := -m68020-60 -mtune=68030 -O2 -fomit-frame-pointer -fno-strict-aliasing -fcommon \
	-std=gnu99 -Wall -Wno-unused-variable -Wno-unused-but-set-variable \
	-Wno-pointer-sign -Wno-missing-braces -Wno-dangling-else \
	-Wno-unused-function -Wno-maybe-uninitialized -Wno-stringop-truncation \
	-Wno-format-overflow -Wno-misleading-indentation -Wno-char-subscripts \
	-Wno-parentheses -Wno-array-bounds -Wno-stringop-overflow \
	-Wno-format-truncation -Wno-restrict -Wno-unused-value -Wno-dangling-pointer \
	-Wno-array-parameter -Wno-trigraphs \
	-DTTQUAKE -Isidecart/include -I$(XPAD) $(OPTFLAGS)
ASFLAGS := -m68020-60 -mtune=68030 -DTTQUAKE -Isidecart/include $(OPTFLAGS)

# id's engine
QUAKE := cl_demo cl_input cl_main cl_parse cl_tent chase cmd common console \
	crc cvar draw d_edge d_fill d_init d_modech d_part d_polyse d_scan d_sky \
	d_sprite d_surf d_vars d_zpoint host host_cmd keys menu mathlib model \
	net_loop net_main net_none net_vcr nonintel pr_cmds pr_edict pr_exec r_aclip \
	r_alias r_bsp r_light r_draw r_efrag r_edge r_misc r_main r_sky r_sprite \
	r_surf r_part r_vars screen sbar sv_main sv_phys sv_move sv_user zone \
	view wad world snd_dma snd_mem snd_mix cd_null
# the TT's own
TT := sys_tt vid_tt in_tt in_pad_tt snd_tt sc_tt sc_pack_tt nr_logo r_ent_tt
# start_tt, MiNTLib's start-up's check of the machine, comes last, so that
# none of the code before it moves
TTASM := c2p_tt d_polyse_tt d_scan_tt r_edge_tt r_surf_tt snd_mix_tt world_tt \
	r_draw_tt sc_cart_tt start_tt

OBJ := $(QUAKE:%=build/%.o) $(TT:%=build/%.o) build/xpad.o $(TTASM:%=build/%.o)
HDR := $(wildcard src/*.h) sidecart/include/quake_md_protocol.h $(XPAD)/xpad.h

all: dist/TTQUAKE.TOS

dist/TTQUAKE.TOS: $(OBJ)
	mkdir -p dist
	$(CC) $(CFLAGS) -o $@ $(OBJ) -lm

build/%.o: src/%.c $(HDR) Makefile
	mkdir -p build
	$(CC) $(CFLAGS) -c -o $@ $<

build/xpad.o: $(XPAD)/xpad.c $(XPAD)/xpad.h Makefile
	mkdir -p build
	$(CC) $(CFLAGS) -c -o $@ $<

build/%.o: src/%.S Makefile
	mkdir -p build
	$(CC) $(ASFLAGS) -c -o $@ $<

# The tests to run on a TT, in dist/TESTS. RUNTESTS.TOS is built for any
# 68000 and needs no FPU, and loads into ST-RAM and takes none of TT-RAM,
# which TTQuake's hunk wants; the names are 8.3 in capitals, as TOS shows
# them.
TESTKIT := dist/TESTS

tttests: all $(TESTKIT)/RUNTESTS.TOS
	cp tests/run.lst $(TESTKIT)/RUN.LST
	for f in tests/*.txt tests/*.cfg; do \
		n=$$(basename $$f | tr a-z A-Z); cp $$f $(TESTKIT)/$$n; done

$(TESTKIT)/RUNTESTS.TOS: tests/runtests_tt.c Makefile
	mkdir -p $(TESTKIT)
	$(CC) -m68000 -O2 -Wall -Wl,--mno-altram,--mno-altalloc -o $@ $<

# Assembly listings on demand, e.g. stcmd make build/d_scan.s
build/%.s: src/%.c $(HDR)
	mkdir -p build
	$(CC) $(CFLAGS) -S -fverbose-asm -o $@ $<

clean:
	rm -rf build dist/TTQUAKE.TOS

endif
