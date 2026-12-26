/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File: md_main.c
 * Description: MD/Quake command handling, after the ROTT Accelerator's:
 *              the paks on the card, the level's pack and the frames,
 *              published in the ROM4 status block. Platform-free, so EmuMD
 *              can run it; emul.c brings the Pico up and calls it.
 *
 * Commands arrive decoded and acknowledged by the ROM3 interrupt
 * (md_proto.c); md_main_poll() takes them in order and does the work.
 * HELLO looks for the TT's paks on the card (md_sd.c), PAK_WRITE copies
 * one there, and LEVEL, in parts gathered in the window, has the level's
 * pack made (md_build.c). A frame comes in parts too; with the last, the
 * renderer draws the view into the window's chunky buffer, using the
 * frame buffer as its z buffer, and the view is converted into the frame
 * buffer for the TT, which has finished copying the frame before.
 */

#include "md_main.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "debug.h"
#include "hardware/sync.h"
#include "md_arena.h"
#include "md_build.h"
#include "md_pack.h"
#include "md_proto.h"
#include "md_sd.h"
#include "md_video.h"
#include "pico/stdlib.h"
#include "quake/md_quake.h"
#include "quake_md_protocol.h"

#ifndef RELEASE_VERSION
#define RELEASE_VERSION "dev"
#endif

static uintptr_t s_rom_base;
static volatile uint16_t *s_status;
static uint16_t s_errors;
static uint16_t s_frames;

/* A frame's records, gathered from its parts: in the arena, as a level's
 * pack forgets any frame. */
static uint16_t s_frame[MD_FRAME_MAX_BYTES / 2] MD_ARENA(s_frame);
static uint32_t s_frame_words;
static uint16_t s_frame_seq;
static unsigned s_frame_part;
static uint16_t s_last_seq; /* the last frame drawn */

/* A LEVEL's request, gathered from its parts at the window's start. */
#define LEVEL_MAX_WORDS (MD_REQUEST_BYTES / 2)
static uint32_t s_level_words;

/* ------------------------------------------------------------------ */
/* ROM4 helpers                                                         */
/* ------------------------------------------------------------------ */

static inline void status_set(unsigned word, uint16_t value) {
  s_status[word] = value;
}

static inline uint16_t sat16(uint32_t value) {
  return value > 65535u ? 65535u : (uint16_t)value;
}

static inline void status_set32(unsigned word, uint32_t value) {
  s_status[word] = (uint16_t)value;
  s_status[word + 1] = (uint16_t)(value >> 16);
}

static void add_error(uint16_t bits) {
  s_errors |= bits;
  status_set(MD_ST_ERRORS, s_errors);
}

/* The result text, stored so the TT reads it with byte reads: the cart bus
 * swaps the two bytes of each word. */
static void write_result(const char *text) {
  uint8_t *dst = (uint8_t *)(s_rom_base + MD_RESULT_OFFSET);
  size_t len = strlen(text);
  if (len > MD_RESULT_SIZE - 2) len = MD_RESULT_SIZE - 2;
  memset(dst, 0, MD_RESULT_SIZE);
  for (size_t i = 0; i < len; i++) dst[i ^ 1u] = (uint8_t)text[i];
}

static uint8_t *chunky(void) {
  return (uint8_t *)(s_rom_base + MD_CHUNKY_OFFSET);
}

static uint16_t *frame_buffer(void) {
  return (uint16_t *)(s_rom_base + MD_FRAME_OFFSET);
}

static void publish_counters(void) {
  status_set(MD_ST_CMDS, (uint16_t)md_proto_cmds);
  status_set(MD_ST_CHKERRS, (uint16_t)md_proto_chkerrs);
  status_set(MD_ST_DROPS, (uint16_t)md_proto_drops);
}

static void publish_pack(uint16_t state) {
  status_set32(MD_ST_PACK_ID, md_pack_id());
  __dmb();
  status_set(MD_ST_PACK_STATE, state);
}

/* Make the frame in the frame buffer the ready one: its size first, the
 * seq last, as the TT polls the seq and then reads the rest. */
static void publish_frame(uint16_t seq, unsigned w, unsigned h,
                          uint32_t render_us, uint32_t c2p_us) {
  status_set(MD_ST_VIEW_ROW, (uint16_t)(w * 2));
  status_set(MD_ST_VIEW_H, (uint16_t)h);
  status_set(MD_ST_RENDER_US, sat16(render_us));
  status_set(MD_ST_C2P_US, sat16(c2p_us));
  status_set(MD_ST_FRAMES, ++s_frames);
  __dmb();
  status_set(MD_ST_READY_SEQ, seq);
}

#ifdef MDFW_VERSION
/* EmuMD (emu/mdfw_app.c): each view as drawn, a byte a pixel. */
void mdfw_app_view(const uint8_t *chunky, int pitch, int w, int h);
#endif

/* ------------------------------------------------------------------ */
/* Commands                                                             */
/* ------------------------------------------------------------------ */

/* The ask word of a command the TT waits on (d5), once it has run. */
static void answer(const uint16_t *w) {
  __dmb();
  status_set(MD_ST_ANSWER, w[4]);
}

/* The pack in flash for the renderer, or forgotten if it makes no
 * sense, so that it is made again. */
static bool use_pack(void) {
  if (MDQ_SetPack(md_pack_base())) return true;
  md_pack_forget();
  add_error(MD_ERR_PACK_BAD);
  write_result(MD_NAME ": the pack makes no sense");
  publish_pack(MD_PACK_ERROR);
  return false;
}

static void cmd_hello(const uint16_t *w, uint32_t n) {
  char text[MD_RESULT_SIZE], why[96];
  uint16_t ok = 0;
  if (md_get32(w) != MD_HELLO_MAGIC) {
    add_error(MD_ERR_BAD_CMD);
    return;
  }
  /* A new session: the old errors are history. */
  s_errors = 0;
  status_set(MD_ST_ERRORS, 0);
  /* the TT's paks, on the card or not */
  const uint16_t err = md_sd_hello(w + 6, n - 6, &ok, why, sizeof(why));
  if (err) add_error(err);
  status_set(MD_ST_PAKS_OK, ok);
  status_set(MD_ST_CAPS,
             (uint16_t)(MD_CAP_LEVEL | MD_CAP_ROWSUMS |
                        (md_sd_ok() ? MD_CAP_PAK_COPY : 0)));
  status_set(MD_ST_PACK_MAX_KB, (uint16_t)(md_pack_max() / 1024u));
  s_frame_part = 0;
  s_level_words = 0;
  publish_pack(md_pack_id() ? MD_PACK_READY : MD_PACK_NONE);
  snprintf(text, sizeof(text), MD_NAME " %s%s%s", RELEASE_VERSION,
           why[0] ? ": " : "", why);
  write_result(text);
  s_frame_seq = 0;
  s_last_seq = 0;
  answer(w);
  DPRINTF("HELLO: %s\n", text);
}

static void cmd_pak_write(const uint16_t *w, uint32_t n) {
  const uint32_t offset = md_get32(w), size = md_get32(w + 2),
                 d5 = md_get32(w + 4);
  const uint32_t len = d5 & 0xFFFFu;
  if (len > MD_CMD_MAX_BYTES || n < 6 + (len + 1u) / 2u) {
    add_error(MD_ERR_BAD_CMD);
    return;
  }
  md_sd_copy(offset, size, d5 >> 16, w + 6, len);
}

static void cmd_level(const uint16_t *w, uint32_t n) {
  uint16_t *req = (uint16_t *)md_main_window(NULL);
  const uint32_t first = md_get32(w), total = md_get32(w + 2);
  const uint32_t words = n - 6;
  if (first == 0) s_level_words = 0;
  /* a retry of a part already taken */
  if (first < s_level_words && first + words <= s_level_words) return;
  if (first != s_level_words || total > LEVEL_MAX_WORDS ||
      words > total - first) {
    add_error(MD_ERR_ORDER);
    write_result(MD_NAME ": the level's request came out of order");
    publish_pack(MD_PACK_ERROR);
    s_level_words = 0;
    return;
  }
  memcpy(req + first, w + 6, words * 2u);
  s_level_words += words;
  if (s_level_words < total) return;

  /* All of it: the TT waits for the pack while it is made. */
  status_set(MD_ST_PACK_STEP, MD_PS_LOOKING);
  status_set(MD_ST_PACK_BAR, 0);
  publish_pack(MD_PACK_MAKING);
  answer(w);
  s_frame_part = 0;
  MDQ_SetPack(NULL); /* the arena is md_build.c's meanwhile */
  const uint16_t err = md_build_level(req, total);
  if (err) {
    add_error(err);
    MDQ_SetPack(NULL);
    publish_pack(MD_PACK_ERROR);
  } else if (use_pack()) {
    publish_pack(MD_PACK_READY);
    DPRINTF("LEVEL %08lx: ready\n", (unsigned long)md_pack_id());
  }
}

static void render(uint16_t seq) {
  static unsigned s_vw = MD_VIEW_MAX_W, s_vh = MD_VIEW_MAX_H;
  unsigned vw = 0, vh = 0;
  mdq_stats_t st;
  memset(&st, 0, sizeof(st));
  const uint32_t t0 = time_us_32();
  /* the renderer takes only a size that fits the window */
  if (MDQ_RenderFrame(s_frame, s_frame_words, chunky(), frame_buffer(), &vw,
                      &vh, &st)) {
    s_vw = vw;
    s_vh = vh;
  } else {
    /* still a frame, black, at the last size: the TT waits for one */
    add_error(MD_ERR_BAD_CMD);
    vw = s_vw;
    vh = s_vh;
    for (unsigned y = 0; y < vh; y++)
      memset(chunky() + y * MD_VIEW_MAX_W, 0, vw);
  }
#ifdef MDFW_VERSION
  mdfw_app_view(chunky(), MD_VIEW_MAX_W, (int)vw, (int)vh);
#endif
  const uint32_t t1 = time_us_32();
  md_video_c2p(chunky(), MD_VIEW_MAX_W, frame_buffer(), vw, vh,
               (uint16_t *)(s_rom_base + MD_SUMS_LO_OFFSET),
               (uint16_t *)(s_rom_base + MD_SUMS_HI_OFFSET));
  const uint32_t t2 = time_us_32();
  status_set(MD_ST_EDGES, st.edges);
  status_set(MD_ST_SURFS, st.surfs);
  status_set(MD_ST_SPANS, st.spans);
  status_set(MD_ST_BUILDS, st.builds);
  status_set(MD_ST_ALIAS, st.alias);
  status_set(MD_ST_PARTS, st.parts);
  status_set(MD_ST_WORLD_US, sat16(st.world_us));
  status_set(MD_ST_MODELS_US, sat16(st.models_us));
  status_set(MD_ST_OVERFLOWS, st.overflows);
  publish_frame(seq, vw, vh, t1 - t0, t2 - t1);
#if defined(_DEBUG) && (_DEBUG != 0)
  if ((s_frames & 63u) == 0) {
    DPRINTF("frame %u: render %lu us (world %lu, models %lu), c2p %lu us, "
            "edges %u surfs %u spans %u builds %u ovf %x\n",
            s_frames, (unsigned long)(t1 - t0), (unsigned long)st.world_us,
            (unsigned long)st.models_us, (unsigned long)(t2 - t1), st.edges,
            st.surfs, st.spans, st.builds, st.overflows);
  }
#endif
}

static void cmd_frame(const uint16_t *w, uint32_t n) {
  const uint16_t seq = (uint16_t)md_get32(w);
  const uint32_t d4 = md_get32(w + 2);
  const unsigned part = (d4 >> 8) & 0xFFu, parts = d4 & 0xFFu;
  if (md_get32(w + 4) != md_pack_id() || !md_pack_id()) {
    add_error(MD_ERR_NO_PACK);
    return;
  }
  /* A retry of a part already taken, or of a frame already drawn. */
  if (seq == s_last_seq ||
      (seq == s_frame_seq && s_frame_part && part + 1u == s_frame_part)) {
    return;
  }
  if (part == 0) {
    s_frame_words = 0;
    s_frame_seq = seq;
    s_frame_part = 0;
  } else if (seq != s_frame_seq || part != s_frame_part) {
    add_error(MD_ERR_FRAME);
    s_frame_part = 0;
    return;
  }
  const uint32_t words = n - 6;
  if (s_frame_words + words > sizeof(s_frame) / 2) {
    add_error(MD_ERR_FRAME);
    s_frame_part = 0;
    return;
  }
  memcpy(s_frame + s_frame_words, w + 6, words * 2u);
  s_frame_words += words;
  s_frame_part = part + 1;
  if (s_frame_part >= parts) {
    s_frame_part = 0;
    s_last_seq = seq;
    render(seq);
  }
}

static void dispatch(const md_cmd_t *c) {
  const uint16_t *w = md_cmd_words(c);
  const uint32_t n = md_cmd_word_count(c);

  /* every command starts with d3 to d5, a long each */
  if (n < 6) {
    add_error(MD_ERR_BAD_CMD);
    return;
  }
  switch (c->command_id) {
    case MD_CMD_HELLO:
      cmd_hello(w, n);
      break;
    case MD_CMD_PAK_WRITE:
      cmd_pak_write(w, n);
      break;
    case MD_CMD_LEVEL:
      cmd_level(w, n);
      break;
    case MD_CMD_FRAME:
      cmd_frame(w, n);
      break;
    default:
      add_error(MD_ERR_BAD_CMD);
      break;
  }
}

/* ------------------------------------------------------------------ */

void md_main_init(uintptr_t rom_base, bool sd_ok) {
  s_rom_base = rom_base;
  s_status = (volatile uint16_t *)(s_rom_base + MD_STATUS_OFFSET);
  md_sd_init(sd_ok);

  status_set(MD_ST_MAGIC, MD_STATUS_MAGIC);
  status_set(MD_ST_PROTO, MD_PROTOCOL_VERSION);
  write_result(MD_NAME " " RELEASE_VERSION);
  md_video_init();
  md_pack_init();
  MDQ_Init();
  if (md_pack_id() && !MDQ_SetPack(md_pack_base())) md_pack_forget();
  status_set(MD_ST_PACK_MAX_KB, (uint16_t)(md_pack_max() / 1024u));
  publish_pack(md_pack_id() ? MD_PACK_READY : MD_PACK_NONE);
}

void md_main_ready(void) {
  /* Both bytes of the ready word, so a byte read at either address sees
   * it. */
  *(volatile uint16_t *)(s_rom_base + MD_READY_OFFSET) =
      (uint16_t)((MD_READY_MAGIC << 8) | MD_READY_MAGIC);
  DPRINTF("MD/Quake %s ready\n", RELEASE_VERSION);
}

void md_main_status(unsigned word, uint16_t value) {
  status_set(word, value);
}

void md_main_status32(unsigned word, uint32_t value) {
  status_set32(word, value);
}

void md_main_result(const char *fmt, ...) {
  char text[MD_RESULT_SIZE];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(text, sizeof(text), fmt, ap);
  va_end(ap);
  write_result(text);
}

uint8_t *md_main_window(uint32_t *size) {
  if (size) *size = MD_CHUNKY_END - MD_FRAME_OFFSET;
  return (uint8_t *)(s_rom_base + MD_FRAME_OFFSET);
}

bool md_main_poll(void) {
  publish_counters(); /* checksum errors happen without a command */
  md_cmd_t *c = md_proto_peek();
  if (!c) return false;
  dispatch(c);
  md_proto_pop();
  return true;
}
