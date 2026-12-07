/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * File: md_main.c
 * Description: MD/QUAKE command handling, after the ROTT Accelerator's:
 *              the level pack, frames and test frames, published in the
 *              ROM4 status block. Platform-free, so EmuMD can run it;
 *              emul.c brings the Pico up and calls it.
 *
 * Commands arrive decoded and acknowledged by the ROM3 interrupt
 * (md_proto.c); md_main_poll() takes them in order and does the work. A
 * frame comes in parts, which are gathered here; with the last, the
 * renderer draws the view into the window's chunky buffer, using the
 * frame buffer as its z buffer, and the view is converted into the frame
 * buffer for the TT, which has finished copying the frame before.
 */

#include "md_main.h"

#include <stdio.h>
#include <string.h>

#include "debug.h"
#include "hardware/sync.h"
#include "md_pack.h"
#include "md_proto.h"
#include "md_video.h"
#include "pico/stdlib.h"
#include "quake/md_quake.h"
#include "quake_md_protocol.h"

#ifndef RELEASE_VERSION
#define RELEASE_VERSION "dev"
#endif

#define MD_NAME "TTQUAKE Accelerator"

static uintptr_t s_rom_base;
static volatile uint16_t *s_status;
static uint16_t s_errors;
static uint16_t s_frames;

/* A frame's records, gathered from its parts. */
static uint16_t s_frame[MD_FRAME_MAX_BYTES / 2];
static uint32_t s_frame_words;
static uint16_t s_frame_seq;
static unsigned s_frame_part;
static uint16_t s_last_seq; /* the last frame drawn */

/* ------------------------------------------------------------------ */
/* ROM4 helpers                                                         */
/* ------------------------------------------------------------------ */

static inline void status_set(unsigned word, uint16_t value) {
  s_status[word] = value;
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
  status_set32(MD_ST_PACK_DONE, md_pack_done());
  __dmb();
  status_set(MD_ST_PACK_STATE, state);
}

/* Make the frame in the frame buffer the ready one: its size first, the
 * seq last, as the TT polls the seq and then reads the rest. */
static void publish_frame(uint16_t seq, unsigned w, unsigned h,
                          uint32_t render_us, uint32_t c2p_us) {
  status_set(MD_ST_VIEW_ROW, (uint16_t)(w * 2));
  status_set(MD_ST_VIEW_H, (uint16_t)h);
  status_set(MD_ST_RENDER_US,
             (uint16_t)(render_us > 65535u ? 65535u : render_us));
  status_set(MD_ST_C2P_US, (uint16_t)(c2p_us > 65535u ? 65535u : c2p_us));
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

static void cmd_hello(const uint16_t *w, uint32_t n) {
  char text[96];
  if (n < 6 || md_get32(w) != MD_HELLO_MAGIC) {
    add_error(MD_ERR_BAD_CMD);
    return;
  }
  /* A new session: the old errors are history. */
  s_errors = 0;
  status_set(MD_ST_ERRORS, 0);
  status_set(MD_ST_CAPS, MD_CAP_PACK);
  status_set(MD_ST_PACK_MAX_KB, (uint16_t)(md_pack_max() / 1024u));
  s_frame_part = 0;
  publish_pack(md_pack_id() ? MD_PACK_READY : MD_PACK_NONE);
  snprintf(text, sizeof(text), MD_NAME " %s", RELEASE_VERSION);
  write_result(text);
  s_frame_seq = 0;
  s_last_seq = 0;
  answer(w);
  DPRINTF("HELLO: %s\n", text);
}

static void pack_progress(unsigned percent) {
  status_set(MD_ST_PROGRESS, (uint16_t)percent);
}

static void cmd_pack_begin(const uint16_t *w, uint32_t n) {
  uint16_t err = 0;
  if (n < 6) {
    add_error(MD_ERR_BAD_CMD);
    return;
  }
  const uint32_t id = md_get32(w), size = md_get32(w + 2);
  MDQ_SetPack(NULL);
  status_set(MD_ST_PROGRESS, 0);
  publish_pack(MD_PACK_ERASING);
  if (md_pack_begin(id, size, pack_progress, &err)) {
    if (!MDQ_SetPack(md_pack_base())) {
      add_error(MD_ERR_PACK_BAD);
      write_result(MD_NAME ": the pack makes no sense");
      publish_pack(MD_PACK_ERROR);
    } else {
      status_set(MD_ST_PROGRESS, 100);
      publish_pack(MD_PACK_READY);
      DPRINTF("PACK %08lx: in flash already\n", (unsigned long)id);
    }
  } else if (err) {
    add_error(err);
    write_result(MD_NAME ": the pack is too large for the flash");
    publish_pack(MD_PACK_ERROR);
  } else {
    status_set(MD_ST_PROGRESS, 100);
    publish_pack(MD_PACK_WRITING);
  }
  answer(w);
}

static void cmd_pack_data(const uint16_t *w, uint32_t n) {
  /* the view's chunky buffer, free while a pack is written: no frame is
   * drawn until it is done */
  uint8_t *bytes = chunky();
  if (n < 6) {
    add_error(MD_ERR_BAD_CMD);
    return;
  }
  const uint32_t offset = md_get32(w), len = md_get32(w + 4);
  if (len > MD_CMD_MAX_BYTES || n < 6 + (len + 1u) / 2u) {
    add_error(MD_ERR_BAD_CMD);
    return;
  }
  md_get_bytes(bytes, w + 6, len);
  const uint16_t err = md_pack_data(offset, bytes, len);
  if (err) {
    add_error(err);
    write_result(MD_NAME ": the pack came out of order");
    publish_pack(MD_PACK_ERROR);
    return;
  }
  publish_pack(MD_PACK_WRITING);
}

static void cmd_pack_end(const uint16_t *w, uint32_t n) {
  if (n < 6) {
    add_error(MD_ERR_BAD_CMD);
    return;
  }
  const uint16_t err = md_pack_end(md_get32(w), md_get32(w + 2));
  if (err) {
    add_error(err);
    write_result(err & MD_ERR_PACK_CRC ? MD_NAME ": the pack arrived damaged"
                                       : MD_NAME ": the pack makes no sense");
    publish_pack(MD_PACK_ERROR);
  } else if (!MDQ_SetPack(md_pack_base())) {
    add_error(MD_ERR_PACK_BAD);
    write_result(MD_NAME ": the pack makes no sense");
    publish_pack(MD_PACK_ERROR);
  } else {
    publish_pack(MD_PACK_READY);
    DPRINTF("PACK %08lx: written, %lu bytes\n", (unsigned long)md_pack_id(),
            (unsigned long)md_pack_done());
  }
  answer(w);
}

static void render(uint16_t seq) {
  static unsigned s_vw = MD_VIEW_MAX_W, s_vh = MD_VIEW_MAX_H;
  unsigned vw = 0, vh = 0;
  mdq_stats_t st;
  memset(&st, 0, sizeof(st));
  const uint32_t t0 = time_us_32();
  if (MDQ_RenderFrame(s_frame, s_frame_words, chunky(), frame_buffer(), &vw,
                      &vh, &st) &&
      vw && vh && vw <= MD_VIEW_MAX_W && vh <= MD_VIEW_MAX_H) {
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
  md_video_c2p(chunky(), MD_VIEW_MAX_W, frame_buffer(), vw, vh);
  const uint32_t t2 = time_us_32();
  status_set(MD_ST_EDGES, st.edges);
  status_set(MD_ST_SURFS, st.surfs);
  status_set(MD_ST_SPANS, st.spans);
  status_set(MD_ST_BUILDS, st.builds);
  status_set(MD_ST_ALIAS, st.alias);
  status_set(MD_ST_PARTS, st.parts);
  status_set(MD_ST_WORLD_US,
             (uint16_t)(st.world_us > 65535u ? 65535u : st.world_us));
  status_set(MD_ST_MODELS_US,
             (uint16_t)(st.models_us > 65535u ? 65535u : st.models_us));
  status_set(MD_ST_OVERFLOWS, st.overflows);
  status_set(MD_ST_FRAME_KB, (uint16_t)((s_frame_words * 2u + 1023u) / 1024u));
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
  if (n < 6) {
    add_error(MD_ERR_BAD_CMD);
    return;
  }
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

/* A test picture, published as a frame is, to check the copy without a
 * level: a border, a ramp or checks, and a bar a step to the right each
 * frame. */
static void cmd_test(const uint16_t *w, uint32_t n) {
  if (n < 6) return;
  const uint16_t seq = (uint16_t)md_get32(w);
  const uint32_t wh = md_get32(w + 2);
  const uint32_t pattern = md_get32(w + 4);
  unsigned width = wh >> 16, height = wh & 0xFFFFu;
  if (width > MD_VIEW_MAX_W) width = MD_VIEW_MAX_W;
  if (height > MD_VIEW_MAX_H) height = MD_VIEW_MAX_H;
  width &= ~7u;
  if (!width || !height) return;
  const uint32_t t0 = time_us_32();
  uint8_t *c = chunky();
  for (unsigned y = 0; y < height; y++) {
    uint8_t *row = c + y * MD_VIEW_MAX_W;
    for (unsigned x = 0; x < width; x++) {
      uint8_t v;
      if (x < 1 || y < 1 || x >= width - 1 || y >= height - 1) {
        v = 251; /* the border */
      } else if (((x + seq) % width) < 4u) {
        v = 79; /* the bar */
      } else if (pattern & 1u) {
        v = (uint8_t)(x & 15u); /* the greys */
      } else {
        v = (uint8_t)((((x >> 3) + (y >> 3)) & 1u) ? 15 : 0);
      }
      row[x] = v;
    }
  }
  const uint32_t t1 = time_us_32();
  md_video_c2p(c, MD_VIEW_MAX_W, frame_buffer(), width, height);
  const uint32_t t2 = time_us_32();
  publish_frame(seq, width, height, t1 - t0, t2 - t1);
}

static void dispatch(const md_cmd_t *c) {
  const uint16_t *w = md_cmd_words(c);
  const uint32_t n = md_cmd_word_count(c);

  switch (c->command_id) {
    case MD_CMD_HELLO:
      cmd_hello(w, n);
      break;
    case MD_CMD_IDLE:
      break;
    case MD_CMD_PACK_BEGIN:
      cmd_pack_begin(w, n);
      break;
    case MD_CMD_PACK_DATA:
      cmd_pack_data(w, n);
      break;
    case MD_CMD_PACK_END:
      cmd_pack_end(w, n);
      break;
    case MD_CMD_FRAME:
      cmd_frame(w, n);
      break;
    case MD_CMD_TEST:
      cmd_test(w, n);
      break;
    default:
      add_error(MD_ERR_BAD_CMD);
      break;
  }
  /* Only once it has run: the TT waits for HELLO here, then reads what it
   * set. */
  __dmb();
  status_set(MD_ST_LAST_CMD, c->command_id);
}

/* ------------------------------------------------------------------ */

void md_main_init(uintptr_t rom_base) {
  s_rom_base = rom_base;
  s_status = (volatile uint16_t *)(s_rom_base + MD_STATUS_OFFSET);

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
  DPRINTF("MD/QUAKE %s ready\n", RELEASE_VERSION);
}

bool md_main_poll(void) {
  static uint16_t heartbeat;
  status_set(MD_ST_HEARTBEAT, ++heartbeat);
  publish_counters(); /* checksum errors happen without a command */
  md_cmd_t *c = md_proto_peek();
  if (!c) return false;
  dispatch(c);
  md_proto_pop();
  publish_counters();
  return true;
}
