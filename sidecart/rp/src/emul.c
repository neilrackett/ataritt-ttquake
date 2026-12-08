/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File: emul.c
 * Description: MD/Quake boot sequence, from the ROTT Accelerator's. Brings
 *              up the ROM4 emulator, the ROM3 command channel, Core 1 and
 *              the SD card, then hands over to md_main.c, which serves
 *              TTQuake's commands for ever.
 *
 * RAM is short: the app's settings are let go once read, which leaves the
 * heap to FatFs, whose objects are allocated (hw_config.c, md_sd.c).
 */

#include "emul.h"

#include <stdint.h>

#include "aconfig.h"
#include "commemul.h"
#include "constants.h"
#include "debug.h"
#include "ff.h"
#include "md_core1.h"
#include "md_main.h"
#include "md_proto.h"
#include "memfunc.h"
#include "pico/stdlib.h"
#include "romemul.h"
#include "sdcard.h"
#include "settings/settings.h"
#include "target_firmware.h"

void emul_start(void) {
  const uintptr_t rom_base = (uintptr_t)&__rom_in_ram_start__;

  /* Every byte the TT can see must be deterministic: clear the 64 KB,
   * then put the cartridge header back. */
  ERASE_FIRMWARE_IN_RAM();
  COPY_FIRMWARE_TO_RAM((uint16_t *)target_firmware, target_firmware_length);

  if (init_romemul(false) < 0) panic("init_romemul failed");
  if (commemul_init() < 0) panic("commemul_init failed");
  md_proto_init(rom_base);
  md_core1_init();

  /* The app's settings, read at boot, aren't needed again. */
  settings_deinit(aconfig_getContext());
  /* The card, and /quake on it, at the global settings' SPI speed,
   * mounted in its object's own FATFS (hw_config.c). */
  sd_card_t *card = sd_get_by_num(0);
  const bool sd_ok =
      card && sdcard_initFilesystem(&card->state.fatfs, "/quake") ==
                  SDCARD_INIT_OK;
  if (!sd_ok) DPRINTF("SD card unavailable\n");

  md_main_init(rom_base, sd_ok);
  md_main_ready();
  for (;;) {
    md_main_poll();
  }
}
