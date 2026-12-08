/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File: mdfw_app.c
 * Description: The Quake Accelerator for EmuMD (see ../mdfw.ini), after
 *              the ROTT Accelerator's: what emul.c does after the hardware
 *              set-up, the main loop, Core 1 run in line, and dumps of
 *              what the firmware drew:
 *                --md-option view=<dir>        write vNNNNN_WxH.raw views
 *                                              (a byte a pixel)
 *                --md-option view-every=<n>    every nth (default 1)
 *                --md-option nosd=1            as if it had no SD card
 *              The SD card is the folder --md-sd names (tools/hatari_tt.sh:
 *              tmp/sd, or MDSD).
 */
#include <stdio.h>
#include <string.h>

#include "md_core1.h"
#include "md_main.h"
#include "md_proto.h"
#include "mdfw.h"
#include "quake_md_protocol.h"
#include "target_firmware.h"

/* ---- Core 1: jobs run in line, so the emulator stays deterministic --- */

static md_core1_job_t s_job;
static void *s_job_arg;
void md_core1_init(void) {}
void md_core1_dispatch(md_core1_job_t job, void *arg) {
  s_job = job;
  s_job_arg = arg;
}
void md_core1_wait(void) {
  if (s_job) s_job(s_job_arg);
  s_job = NULL;
}
void md_core1_park(void) {}
void md_core1_unpark(void) {}

/* ---- View dumps ---------------------------------------------------- */

void mdfw_app_view(const uint8_t *chunky, int pitch, int w, int h) {
  static unsigned n;
  const int every = mdfw_option_int("view-every", 1);
  const unsigned k = n++;
  if (every > 1 && k % (unsigned)every) return;
  /* Second: mdfw_option's value is only good until the next call. */
  const char *dir = mdfw_option("view");
  if (!dir) return;
  char name[1024];
  snprintf(name, sizeof(name), "%s/v%05u_%dx%d.raw", dir, k, w, h);
  FILE *f = fopen(name, "wb");
  if (!f) return;
  for (int y = 0; y < h; y++) fwrite(chunky + y * pitch, 1, (size_t)w, f);
  fclose(f);
}

/* ---- The firmware -------------------------------------------------- */

static int app_init(void) {
  const uintptr_t rom4 = mdfw_rom4_base();
  mdfw_rom4_load(target_firmware, target_firmware_length);
  md_proto_init(rom4);
  md_main_init(rom4, !mdfw_option_int("nosd", 0));
  md_main_ready();
  return 0;
}

const mdfw_app_t mdfw_app = {
    .name = MDFW_NAME,
    .version = MDFW_VERSION,
    .init = app_init,
    .poll = md_main_poll,
};
