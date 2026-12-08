/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File: md_main.h
 * Description: MD/Quake command handling (md_main.c), platform-free.
 */

#ifndef MD_MAIN_H
#define MD_MAIN_H

#include <stdbool.h>
#include <stdint.h>

/* `rom_base` is where the TT's ROM4 window ($FA0000) lives in RP memory;
 * `sd_ok`, whether the SD card is mounted. Call after md_proto_init(). */
void md_main_init(uintptr_t rom_base, bool sd_ok);

/* Publish the ready magic: the TT may start sending. */
void md_main_ready(void);

/* Run the oldest queued command, if any. Returns true if it ran one. */
bool md_main_poll(void);

/* For md_sd.c and md_build.c: a status word, or two, and the result
 * text, which the TT reads. */
void md_main_status(unsigned word, uint16_t value);
void md_main_status32(unsigned word, uint32_t value);
void md_main_result(const char *fmt, ...)
    __attribute__((format(printf, 1, 2)));

/* The window's frame and chunky view, free while no frame is drawn: a
 * LEVEL's request in its first MD_REQUEST_BYTES, then working memory for
 * md_build.c, and md_sd.c's. */
#define MD_REQUEST_BYTES 4096u
uint8_t *md_main_window(uint32_t *size);

#endif /* MD_MAIN_H */
