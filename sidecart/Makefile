# MD/QUAKE: the TTQUAKE Accelerator, Multi-device microfirmware.
# Copyright (C) 2026 Neil Rackett
# SPDX-License-Identifier: GPL-3.0-or-later
#
# Run from the host (not inside stcmd): the firmware needs the Arm GNU
# toolchain on the PATH (or PICO_TOOLCHAIN_PATH); the cartridge stub calls
# stcmd itself.
#
#   make build      release firmware (version.txt as it is), also in ../dist
#   make debug      debug firmware (UART console)
#   make emu        the firmware for EmuMD: build/ttquake-accelerator.mdfw
#   make uart       serial console

VERSION := $(shell cat version.txt)
ROOT_DIR := $(abspath ..)
DIST_DIR ?= $(ROOT_DIR)/dist
DEFAULT_APP_UUID_KEY := 176c379f-ecf4-4fd8-a973-44850d76b3dd
UUID_FROM_FILE := $(strip $(shell [ -f uuid.txt ] && tr -d '\r\n' < uuid.txt))
APP_UUID_KEY_RESOLVED := $(if $(strip $(APP_UUID_KEY)),$(strip $(APP_UUID_KEY)),$(if $(UUID_FROM_FILE),$(UUID_FROM_FILE),$(DEFAULT_APP_UUID_KEY)))
BOARD ?= pico_w
UART_BAUD ?= 115200
UART_DEV ?=

export STCMD_NO_TTY = 1

.PHONY: build
build:
	@echo "Using APP_UUID_KEY: $(APP_UUID_KEY_RESOLVED)"
	SKIP_VERSION_BUMP=1 ./build.sh $(BOARD) release "$(APP_UUID_KEY_RESOLVED)"
	@# Beside the game in the project's dist/, under the unversioned name
	@# desc/app.json's binary URL uses (the version is in the .json).
	mkdir -p $(DIST_DIR)
	cp dist/$(APP_UUID_KEY_RESOLVED)-$(VERSION).uf2 $(DIST_DIR)/$(APP_UUID_KEY_RESOLVED).uf2
	cp dist/$(APP_UUID_KEY_RESOLVED).json $(DIST_DIR)/

.PHONY: debug
debug:
	@echo "Using APP_UUID_KEY: $(APP_UUID_KEY_RESOLVED)"
	SKIP_VERSION_BUMP=1 ./build.sh $(BOARD) debug "$(APP_UUID_KEY_RESOLVED)"

## The firmware for EmuMD's Hatari (tools/test_hatari.sh MDFW=...)
.PHONY: emu
emu:
	emu/emumd/tools/mdfw build

## List candidate UART devices (macOS + Linux)
.PHONY: uart-list
uart-list:
	@for p in /dev/cu.usbmodem* /dev/cu.usbserial* /dev/tty.usbmodem* /dev/tty.usbserial* /dev/ttyACM* /dev/ttyUSB*; do \
		[ -e "$$p" ] && echo "$$p"; \
	done; true

## Serial console (debug builds print to the UART)
.PHONY: uart
uart:
	@dev="$(UART_DEV)"; \
	if [ -z "$$dev" ]; then dev=$$(ls /dev/cu.usbserial* /dev/cu.usbmodem* /dev/ttyUSB* /dev/ttyACM* 2>/dev/null | head -1); fi; \
	[ -n "$$dev" ] || { echo "No UART device: set UART_DEV"; exit 1; }; \
	echo "Opening $$dev at $(UART_BAUD) (Ctrl-A K to quit)"; \
	screen "$$dev" $(UART_BAUD)
