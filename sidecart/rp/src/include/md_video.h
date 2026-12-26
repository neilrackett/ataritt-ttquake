/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File: md_video.h
 * Description: The view's chunky pixels to TT low's eight planes, each
 *              pixel two of the screen's across (md_video.c).
 */

#ifndef MD_VIDEO_H
#define MD_VIDEO_H

#include <stdint.h>

/* Once, at start. */
void md_video_init(void);

/* h rows of w pixels (w a multiple of 8) at src, pitch bytes apart, to
 * h rows of 2w bytes of planes at dst, one after another. dst is 16-bit
 * words as the TT reads them. A sum of each row's pixels goes to lo and hi,
 * a word of it to each. */
void md_video_c2p(const uint8_t *src, int pitch, uint16_t *dst, unsigned w,
                  unsigned h, uint16_t *lo, uint16_t *hi);

#endif /* MD_VIDEO_H */
