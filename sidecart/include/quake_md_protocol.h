/*
 * Copyright (C) 2026 Neil Rackett
 * SPDX-License-Identifier: GPL-2.0-or-later
 *
 * File: quake_md_protocol.h
 * Description: TTQuake <-> Quake Accelerator (MD/Quake) protocol: the
 *              layout of the cartridge window, the status words, the
 *              commands, the records of a frame and the level pack. One
 *              header for both sides: TTQuake (m68k, big-endian) and the
 *              firmware (RP2040 and EmuMD, little-endian).
 *
 * After atarist-rott's rott_md_protocol.h, whose transport this is.
 *
 * The TT runs Quake: the server, the client, the sound, the 2D. The
 * Multi-device draws the 3D view, as id's software renderer would, from
 * a pack of the level in its flash, and from what the TT sends each
 * frame: the view, the entities with each alias model's pose, the lights,
 * and the particle effects. The finished view goes to the window as TT
 * low planes, each pixel of the view two of the screen's across, for the
 * TT to copy to its screen.
 *
 * The Multi-device makes each level's pack itself, from copies of the
 * TT's PAK files on its microSD card (/quake/ID1/PAK0.PAK, and so on),
 * which the TT sends it the first time (PAK_WRITE). It keeps each pack it
 * makes on the card too (/quake/cache), so a level is made only once.
 *
 * Transport (as ROTT): ST -> MD by ROM3 reads ($FB0000 + word, framed by
 * sidecart_stubs.S and decoded in an interrupt into a queue); MD -> ST by
 * the 64 KB ROM4 window ($FA0000), which the TT reads.
 *
 * Words: everything is 16-bit words; 32-bit values go low word first
 * (md_put32 / md_get32). Bytes in a command's buffer go high byte first
 * in each word, as the 68030 stores them (md_get_bytes). Floats are IEEE
 * singles on both sides, sent as their 32 bits.
 */

#ifndef QUAKE_MD_PROTOCOL_H
#define QUAKE_MD_PROTOCOL_H

/* sc_cart_tt.S includes this for the addresses: what follows the
 * constants is for C only. */
#ifndef __ASSEMBLER__
#include <stdint.h>
#endif

#define MD_PROTOCOL_VERSION 3

/* ------------------------------------------------------------------ */
/* ROM4 window ($FA0000), byte offsets                                  */
/* ------------------------------------------------------------------ */

#define MD_ROM4_BASE 0xFA0000
#define MD_ROM3_BASE 0xFB0000

#define MD_HEADER_SIZE 0x0400 /* cartridge header and boot stub */

/* Status block: MD_STATUS_WORDS words (MD_ST_*). */
#define MD_STATUS_OFFSET 0x0400
#define MD_STATUS_WORDS 64

/* The finished view: MD_ST_VIEW_H rows of MD_ST_VIEW_ROW bytes, TT low's
 * eight interleaved planes, each pixel of the view two of the screen's,
 * rows one after another. 120 rows of 320 bytes at most. While the MD
 * draws a frame it is the MD's z buffer, so the TT reads it only once
 * MD_ST_READY_SEQ says the frame is there, and sends the next frame only
 * once it has copied this one. */
#define MD_VIEW_MAX_W 160 /* the view's pixels, each two of the screen's */
#define MD_VIEW_MAX_H 120
#define MD_FRAME_OFFSET 0x0480
#define MD_FRAME_BYTES (MD_VIEW_MAX_W * 2 * MD_VIEW_MAX_H) /* 38,400 */
#define MD_FRAME_END (MD_FRAME_OFFSET + MD_FRAME_BYTES)    /* $9A80 */

/* The view as the MD draws it, a byte a pixel, MD_VIEW_MAX_W a row. The
 * TT reads the rows the 2D draws over, to put them together itself. */
#define MD_CHUNKY_OFFSET MD_FRAME_END
#define MD_CHUNKY_BYTES (MD_VIEW_MAX_W * MD_VIEW_MAX_H) /* 19,200 */
#define MD_CHUNKY_END (MD_CHUNKY_OFFSET + MD_CHUNKY_BYTES) /* $E580 */

#define MD_TOKEN_OFFSET 0xF000 /* the MD writes the ST's token here    */
#define MD_SEED_OFFSET 0xF004  /* the next token's seed                */
#define MD_CMD_MAGIC 0xABCD    /* the first word of every command      */
#define MD_READY_OFFSET 0xF00A /* both bytes MD_READY_MAGIC when up     */
#define MD_READY_MAGIC 0x51    /* 'Q'                                   */

/* Result text: the version after HELLO, or why something failed. Bytes
 * in ST order (read with move.b). A failure's begins with MD_NAME ": ". */
#define MD_RESULT_OFFSET 0xF100
#define MD_RESULT_SIZE 256
#define MD_NAME "Quake Accelerator"

/* A sum of each of the finished view's rows, MD_CAP_ROWSUMS: while the
 * view stays where it is, the TT copies only the rows whose sums differ
 * from those of what its page holds. MD_VIEW_MAX_H words of each sum's low
 * half, and as many of its high half. */
#define MD_SUMS_HI_OFFSET 0xEF10
#define MD_SUMS_LO_OFFSET 0xF010 /* up to the result text */

#if (MD_CHUNKY_END > MD_SUMS_HI_OFFSET)
#error "the view overlaps the protocol block"
#endif

/* ------------------------------------------------------------------ */
/* Status words                                                         */
/* ------------------------------------------------------------------ */

#define MD_ST_MAGIC 0      /* MD_STATUS_MAGIC once the firmware is up  */
#define MD_ST_PROTO 1      /* MD_PROTOCOL_VERSION                      */
#define MD_ST_READY_SEQ 3  /* seq of the newest finished frame         */
#define MD_ST_VIEW_ROW 4   /* its bytes a row (the view's width x 2)   */
#define MD_ST_VIEW_H 5     /* its rows                                 */
#define MD_ST_ERRORS 6     /* sticky MD_ERR_* bits                     */
#define MD_ST_CMDS 7       /* commands taken (low 16 bits)             */
#define MD_ST_CHKERRS 8    /* checksum errors the decoder saw          */
#define MD_ST_DROPS 9      /* commands dropped, the queue full         */
#define MD_ST_CAPS 10      /* MD_CAP_*                                 */
#define MD_ST_FRAMES 12    /* frames drawn (low 16 bits)               */
#define MD_ST_PACK_STATE 13 /* MD_PACK_*                               */
#define MD_ST_PACK_ID 14   /* 2 words: the pack in flash, or 0         */
#define MD_ST_PACK_MAX_KB 18 /* the flash a pack may have, KB          */
#define MD_ST_RENDER_US 20 /* the last frame: drawing it, us           */
#define MD_ST_C2P_US 21    /* the last frame: its planes, us           */
#define MD_ST_EDGES 22     /* the last frame's counts: edges           */
#define MD_ST_SURFS 23     /* surfaces                                 */
#define MD_ST_SPANS 24     /* spans                                    */
#define MD_ST_BUILDS 25    /* surfaces built into the cache            */
#define MD_ST_ALIAS 26     /* alias models drawn                       */
#define MD_ST_PARTS 27     /* particles drawn                          */
#define MD_ST_WORLD_US 28  /* the world (edges and spans), us          */
#define MD_ST_MODELS_US 29 /* entities and particles, us               */
#define MD_ST_OVERFLOWS 30 /* MD_OVF_* this frame                      */
#define MD_ST_ANSWER 32    /* the ask word of the last HELLO or LEVEL
                              run, once it has run                      */
#define MD_ST_PACK_STEP 33 /* MAKING: what it is doing (MD_PS_*)       */
#define MD_ST_PACK_BAR 34  /* MAKING: how far, of 256                  */
#define MD_ST_PAKS_OK 35   /* bit n: HELLO's pak n is on the card      */
#define MD_ST_COPY_STATE 36 /* PAK_WRITE: MD_CS_*                       */
#define MD_ST_COPY_DONE 37 /* 2 words: its bytes on the card so far    */

#define MD_STATUS_MAGIC 0x4D51 /* 'MQ' */

#define MD_CAP_LEVEL 0x0002    /* takes LEVEL: makes packs from the paks */
#define MD_CAP_PAK_COPY 0x0004 /* takes PAK_WRITE: it has an SD card     */
#define MD_CAP_ROWSUMS 0x0008  /* fills MD_SUMS_* for each frame         */

#define MD_PACK_NONE 0      /* no pack, or not one it can use          */
#define MD_PACK_MAKING 1    /* LEVEL: making it (MD_ST_PACK_STEP)      */
#define MD_PACK_READY 3     /* the pack MD_ST_PACK_ID is in use        */
#define MD_PACK_ERROR 4     /* see MD_ST_ERRORS and the result text    */

/* MD_ST_PACK_STEP, while MAKING */
#define MD_PS_LOOKING 0 /* for a pack made before: in flash, on the card */
#define MD_PS_READING 1 /* reading the level's files                   */
#define MD_PS_ERASING 2 /* making room in the flash                    */
#define MD_PS_PACKING 3 /* making the pack, into the flash             */
#define MD_PS_LOADING 4 /* a pack made before, from the card           */
#define MD_PS_SAVING 5  /* the pack to the card, for next time         */

/* MD_ST_COPY_STATE */
#define MD_CS_IDLE 0
#define MD_CS_COPYING 1
#define MD_CS_DONE 2  /* in place under HELLO's name: send HELLO again */
#define MD_CS_ERROR 3 /* stopped: why is in the result text           */

#define MD_ERR_BAD_CMD 0x0001  /* unknown command or bad record        */
#define MD_ERR_PACK_SIZE 0x0002 /* the level is larger than the flash  */
#define MD_ERR_ORDER 0x0004    /* LEVEL or PAK_WRITE out of order      */
#define MD_ERR_PACK_CRC 0x0008 /* the pack didn't go into flash whole  */
#define MD_ERR_PACK_BAD 0x0010 /* the pack's contents make no sense    */
#define MD_ERR_NO_PACK 0x0020  /* FRAME without the pack it names      */
#define MD_ERR_FRAME 0x0040    /* a FRAME's parts out of order         */
#define MD_ERR_NO_SD 0x0080    /* no SD card                           */
#define MD_ERR_NO_PAK 0x0100   /* a pak HELLO names isn't on the card  */
#define MD_ERR_PAK_DIFF 0x0200 /* or is, but not the same as the TT's  */
#define MD_ERR_LEVEL 0x0400    /* it couldn't make the level: why is in
                                  the result text                       */

/* Something the MD ran out of and did without, this frame. */
#define MD_OVF_EDGES 0x0001
#define MD_OVF_SURFS 0x0002
#define MD_OVF_SPANS 0x0004
#define MD_OVF_CACHE 0x0008 /* a surface too large for the cache      */
#define MD_OVF_POSES 0x0010 /* an entity or its pose did not fit       */
#define MD_OVF_PARTS 0x0020

/* ------------------------------------------------------------------ */
/* Commands                                                             */
/* ------------------------------------------------------------------ */
/* As ROTT's: write commands carry three longwords (d3, d4, d5) and a
 * buffer of at most MD_CMD_MAX_BYTES; sync commands carry d3 and d4. */

#define MD_CMD_MAX_BYTES 2048

/* Commands the TT waits on carry an ask word in d5, which the MD puts in
 * MD_ST_ANSWER once it has run the command: the TT knows then that what
 * it reads is the answer, not what was there before. */

/* HELLO (write). d3 = MD_HELLO_MAGIC, d4 = MD_PROTOCOL_VERSION, d5 = ask.
 * Buffer: the TT's paks (MD_HELLO_*). Fills the status block, looks for
 * each pak on the card, and puts the firmware's name and version in the
 * result, or what the card lacks. */
#define MD_CMD_HELLO 0x0040
#define MD_HELLO_MAGIC 0x5155414BUL /* 'QUAK' */

/* PAK_WRITE (write, MD_CAP_PAK_COPY). d3 = offset, d4 = the pak's size,
 * d5 = (pak << 16) | bytes in this chunk (at most MD_CMD_MAX_BYTES).
 * Buffer: those bytes of HELLO's pak number pak, in order; offset 0 starts
 * a copy. The MD writes them to a file of its own and, after the last,
 * checks it against what HELLO said of the pak and puts it in place under
 * the pak's name, replacing what was there; MD_ST_COPY_* say how far it
 * has got. Writing to the card takes longer than sending a chunk, so the
 * TT sends one only while MD_ST_COPY_DONE is at most MD_COPY_AHEAD chunks
 * behind it, which keeps the command queue from filling. */
#define MD_CMD_PAK_WRITE 0x0047
#define MD_COPY_AHEAD 2

/* LEVEL (write). d3 = this part's first word of the request, d4 = the
 * request's words, d5 = ask, on the part that ends it. Buffer: the request
 * (MD_LV_*), cut into parts of at most MD_CMD_MAX_BYTES, sent in order.
 * With the last part the MD answers, then makes the level's pack (MAKING,
 * with MD_ST_PACK_STEP and MD_ST_PACK_BAR) unless its flash holds it
 * already. It goes READY with the pack in MD_ST_PACK_ID and a line for the
 * TT's console in the result ("991 KB, light in 4 bits, made"), or ERROR,
 * with why in the result. */
#define MD_CMD_LEVEL 0x0048

/* FRAME (write). d3 = frame seq (1-65535), d4 = (part << 8) | parts,
 * d5 = pack id. A frame's records (MD_REC_*), cut into parts of at most
 * MD_CMD_MAX_BYTES and sent in order; the MD draws the frame once it has
 * the last, into MD_FRAME_OFFSET, then sets MD_ST_READY_SEQ. */
#define MD_CMD_FRAME 0x0046
#define MD_FRAME_MAX_BYTES (12 * 1024) /* all of a frame's parts */
#define MD_MAX_ENTS 127                /* MD_REC_ENT records a frame   */

/* ------------------------------------------------------------------ */
/* HELLO's buffer: the paks                                             */
/* ------------------------------------------------------------------ */
/* The paks of the TT's ID1, as COM_AddGameDirectory finds them: PAK0.PAK,
 * and PAK1.PAK with the registered game. The card keeps them as
 * /quake/<name>. */
#define MD_MAX_PAKS 4
#define MD_HELLO_NUMPAKS 0
#define MD_HELLO_PAKS 1 /* MD_HELLO_NUMPAKS of these:                  */
#define MD_HP_FILES 0   /* files in it                                 */
#define MD_HP_SIZE 1    /* 2 words: its bytes                          */
#define MD_HP_DIROFS 3  /* 2 words: its directory's offset             */
#define MD_HP_DIRSUM 5  /* 2 words: md_sum_value of its directory      */
#define MD_HP_NAME 7    /* "ID1/PAK0.PAK", bytes, 0-terminated         */
#define MD_HP_NAME_WORDS 8
#define MD_HP_WORDS (MD_HP_NAME + MD_HP_NAME_WORDS)
#define MD_HELLO_WORDS (MD_HELLO_PAKS + MD_MAX_PAKS * MD_HP_WORDS)

/* ------------------------------------------------------------------ */
/* LEVEL's request                                                      */
/* ------------------------------------------------------------------ */
/* What goes in the level's pack, and where each file is in the paks: the
 * models of the TT's list (cl.model_precache, and a few the TT loads
 * itself), and the BSP files, the world first, then the b_*.bsp of the
 * boxes. A file is a pak (in HELLO's list) and the file's place in it. */
#define MD_LV_NUMMODELS 0 /* the models table's entries, [0] unused     */
#define MD_LV_NUMBSPS 1   /* the BSP files                               */
#define MD_LV_COLORMAP 2  /* a file: gfx/colormap.lmp                     */
#define MD_LV_FILES (MD_LV_COLORMAP + MD_LF_WORDS) /* the BSPs' files, then
                                                      the models          */
#define MD_LF_PAK 0       /* the pak, in HELLO's list                    */
#define MD_LF_POS 1       /* 2 words: the file's offset in it            */
#define MD_LF_LEN 3       /* 2 words: its bytes                          */
#define MD_LF_WORDS 5
#define MD_LM_TYPE 0      /* a model: MD_MOD_*                           */
#define MD_LM_SUB 1       /* brush: its submodel                         */
#define MD_LM_FILE 2      /* alias and sprite: its file; brush: the BSP's
                             number in MD_LF_POS                          */
#define MD_LM_WORDS (MD_LM_FILE + MD_LF_WORDS)
#define MD_LEVEL_WORDS(numbsps, nummodels)                             \
  (MD_LV_FILES + (numbsps) * MD_LF_WORDS + (nummodels) * MD_LM_WORDS)

/* ------------------------------------------------------------------ */
/* A frame's records                                                    */
/* ------------------------------------------------------------------ */
/* Each record is a word of its type, a word of its length in words
 * (after these two), then that many words. The records end with
 * MD_REC_END, or when the parts do. */

#define MD_REC_END 0x00

/* The view: the first record. */
#define MD_REC_VIEW 0x01
#define MD_V_ORG 0      /* 6 words: r_refdef.vieworg, 3 floats       */
#define MD_V_ANGLES 6   /* 6 words: r_refdef.viewangles              */
#define MD_V_FOVX 12    /* 2 words: fov_x                             */
#define MD_V_TIME 14    /* 2 words: cl.time, float                    */
#define MD_V_OLDTIME 16 /* 2 words: cl.oldtime, float                 */
#define MD_V_W 18       /* the view's pixels across (multiple of 8)   */
#define MD_V_H 19       /* and down                                    */
#define MD_V_LEAF 20    /* the view's leaf in the world              */
#define MD_V_FLAGS 21   /* MD_VF_*                                     */
#define MD_V_AMBIENT 22 /* r_refdef.ambientlight                       */
#define MD_V_GRAVITY 23 /* sv_gravity, for the particles               */
#define MD_V_MIPCAP 24  /* d_mipcap: no mip finer than this (0-3)      */
#define MD_V_PARTSKIP 25 /* r_particles: one particle in n, 0 none      */
#define MD_VIEW_WORDS 26

#define MD_VF_FULLBRIGHT 0x0004 /* r_fullbright                           */

/* The leaves the view can see (Mod_LeafPVS of MD_V_LEAF): bit i (byte
 * i >> 3, bit i & 7, bytes high first in each word) is leaf i + 1. */
#define MD_REC_PVS 0x02

/* d_lightstylevalue[0..63], as the TT's R_AnimateLight leaves them. */
#define MD_REC_STYLES 0x03
#define MD_STYLES 64

/* Dynamic lights: n of them, MD_DLIGHT_WORDS each. */
#define MD_REC_DLIGHTS 0x04
#define MD_DL_ORG 0    /* 6 words: origin                       */
#define MD_DL_RADIUS 6 /* 2 words: radius (less its decay so far) */
#define MD_DL_MINLIGHT 8 /* 2 words: minlight                   */
#define MD_DL_FLAGS 10   /* MD_DLF_*                            */
#define MD_DLIGHT_WORDS 11
#define MD_DLF_MODELS 0x0001 /* a muzzle flash: lights models, not walls */
#define MD_MAX_DLIGHTS 8

/* One entity: MD_ENT_WORDS words, then for an alias model its pose. */
#define MD_REC_ENT 0x05
#define MD_E_MODEL 0   /* its index in the pack's models (cl.model_precache) */
#define MD_E_FLAGS 1   /* MD_EF_*                                   */
#define MD_E_FRAME 2   /* brush: frame (0, 1: alternate textures);
                          sprite: frame in the pack's list            */
#define MD_E_SKIN 3    /* alias: skin in the pack's list            */
#define MD_E_ORG 4     /* 6 words: origin                           */
#define MD_E_ANGLES 10 /* 6 words: angles                           */
#define MD_ENT_WORDS 16
/* An alias model's pose follows: the frame's bboxmin and bboxmax (two
 * trivertx, 4 words) and its numverts trivertx (2 words each), bytes v[0],
 * v[1], v[2], lightnormalindex. */
#define MD_POSE_BBOX_WORDS 4

#define MD_EF_VIEWMODEL 0x0001 /* the gun: drawn last, at its own depth */

/* Particle effects, as the client asked for them since the last frame.
 * Each event: a word of its type, a word of its length in words, then
 * those words: org, a vector (6 words, 3 floats), and for some types
 * more (MD_PEA_*). The MD clears its particles with each LEVEL. */
#define MD_REC_PARTS 0x06
#define MD_PE_EXPLOSION 1  /* org                        R_ParticleExplosion */
#define MD_PE_BLOB 2       /* org                        R_BlobExplosion     */
#define MD_PE_EFFECT 3     /* org, dir, color, count     R_RunParticleEffect */
#define MD_PE_LAVA 4       /* org                        R_LavaSplash        */
#define MD_PE_TELEPORT 5   /* org                        R_TeleportSplash    */
#define MD_PE_TRAIL 6      /* start, end, type           R_RocketTrail       */
#define MD_PE_ENTITY 7     /* org                        R_EntityParticles   */
#define MD_PE_EXPLOSION2 8 /* org, colorstart, colorlength                  */
#define MD_PE_DARKFIELD 10 /* org                        R_DarkFieldParticles */
#define MD_PEA_ORG 0       /* 6 words: org, or a trail's start            */
#define MD_PEA_VEC 6       /* 6 words: EFFECT's dir, TRAIL's end          */
#define MD_PEA_EFFECT_COLOR 12
#define MD_PEA_EFFECT_COUNT 13
#define MD_PEA_TRAIL_TYPE 12
#define MD_PEA_X2_START 6  /* EXPLOSION2's colorstart and colorlength     */
#define MD_PEA_X2_LENGTH 7
#define MD_PE_WORDS 6      /* an event of org alone                       */
#define MD_PE_EFFECT_WORDS 14
#define MD_PE_TRAIL_WORDS 13
#define MD_PE_X2_WORDS 8

/* ------------------------------------------------------------------ */
/* The level pack                                                       */
/* ------------------------------------------------------------------ */
/* Made by the MD from LEVEL's request and the paks on its card, written
 * to its flash and read there in place. Little-endian; every offset is in
 * bytes from the pack's start and a multiple of 4. The header is the first
 * MD_PACK_HEADER_BYTES. */

#define MD_PACK_MAGIC 0x31504B51UL /* "QKP1" */
#define MD_PACK_VERSION 3
#define MD_PACK_HEADER_BYTES 256

#define MD_MAX_MODELS 256 /* MAX_MODELS */
/* the models table: cl.model_precache, and a few the TT loads itself */
#define MD_MAX_PACK_MODELS (MD_MAX_MODELS + 8)
#define MD_MAX_BSPS 32         /* the world and the b_*.bsp files       */
#define MD_MAX_ALIAS_VERTS 340 /* an alias model's vertices (Chthon 325) */

#ifndef __ASSEMBLER__

typedef struct {
  uint32_t magic;
  uint32_t version;
  uint32_t id;
  uint32_t size;       /* bytes in the pack, header included          */
  uint32_t nummodels;  /* entries in the models table                 */
  uint32_t models;     /* offset: md_pmodel_t[nummodels]               */
  uint32_t numbsps;    /* brush model files: the world, then b_*.bsp   */
  uint32_t bsps;       /* offset: md_pbsp_t[numbsps]                   */
  uint32_t numsurfaces; /* all the bsps' faces together               */
  uint32_t flags;      /* MD_PKF_*                                     */
  uint32_t colormap;   /* offset: gfx/colormap.lmp's 64 x 256 bytes   */
  uint32_t check;      /* a second hash of what it was made from, as the
                          id is the first                              */
  uint32_t sum;        /* md_sum_value of its bytes after the header   */
  uint32_t drops;      /* textures without mip 1: (of how many << 16) |
                          how many                                     */
  uint32_t reserved[50];
} md_pack_header_t;

#define MD_PKF_LIGHT4 0x0001  /* light in 4 bits a sample (MD_LIGHT4)  */
#define MD_PKF_QUARTER 0x0002 /* the skins at a quarter size, not half */

/* Models: one for each of cl.model_precache, [0] unused. */
#define MD_MOD_NONE 0
#define MD_MOD_BRUSH 1  /* data: index in bsps; sub: its submodel      */
#define MD_MOD_ALIAS 2  /* data: offset of an md_palias_t               */
#define MD_MOD_SPRITE 3 /* data: offset of an md_psprite_t              */
typedef struct {
  uint16_t type;
  uint16_t sub;
  uint32_t data;
} md_pmodel_t;

/* A BSP: its lumps, each an offset and a count. */
typedef struct {
  uint32_t planes, numplanes;       /* md_pplane_t                 */
  uint32_t verts, numverts;         /* md_pvert_t                  */
  uint32_t nodes, numnodes;         /* md_pnode_t                  */
  uint32_t leafs, numleafs;         /* md_pleaf_t, [0] the solid leaf */
  uint32_t marksurfaces, nummarksurfaces; /* uint16_t face numbers */
  uint32_t faces, numfaces;         /* md_pface_t                  */
  uint32_t vertlist, numvertlist;   /* uint16_t vertex numbers     */
  uint32_t texinfo, numtexinfo;     /* md_ptexinfo_t               */
  uint32_t textures, numtextures;   /* md_ptexture_t               */
  uint32_t lighting, lightbytes;    /* the light                   */
  uint32_t submodels, numsubmodels; /* md_psubmodel_t              */
  uint32_t firstsurface;            /* its faces' first number among
                                       all the pack's surfaces       */
  uint32_t reserved;
} md_pbsp_t;

typedef struct {
  float normal[3];
  float dist;
  uint8_t type;
  uint8_t signbits;
  uint8_t pad[2];
} md_pplane_t;

typedef struct {
  int16_t v[3]; /* in eighths of a unit */
} md_pvert_t;
#define MD_VERT_SCALE 8

/* A node and a leaf begin alike, so either can be walked as a node:
 * contents is 0 for a node and negative for a leaf. */
typedef struct {
  int16_t contents;
  int16_t parent; /* node, -1 for the head */
  int16_t minmaxs[6];
  uint16_t planenum;
  int16_t children[2]; /* >= 0 a node, < 0 the leaf -1 - n */
  uint16_t firstsurface;
  uint16_t numsurfaces;
  uint16_t pad;
} md_pnode_t;

typedef struct {
  int16_t contents;
  int16_t parent;
  int16_t minmaxs[6];
  uint16_t firstmarksurface;
  uint16_t nummarksurfaces;
} md_pleaf_t;

typedef struct {
  uint16_t planenum;
  uint8_t flags;   /* SURF_*: PLANEBACK, DRAWSKY, DRAWTURB, DRAWTILED */
  uint8_t numverts;
  uint16_t firstvert; /* in vertlist: the face's corners in order */
  uint16_t texinfo;
  uint8_t styles[4];
  int32_t lightofs; /* -1 for none */
  int16_t texturemins[2];
  int16_t extents[2];
} md_pface_t;

typedef struct {
  float vecs[2][4];
  float mipadjust;
  uint16_t texture;
  uint16_t flags;
} md_ptexinfo_t;

/* A texture's mips: offsets[0] is 0 when mip 0 is left out (as for every
 * wall), and a mip left out is drawn from the next. */
typedef struct {
  uint16_t width, height;
  int16_t anim_total, anim_min, anim_max;
  int16_t anim_next;       /* texture number, -1 none */
  int16_t alternate_anims; /* texture number, -1 none */
  uint16_t reserved;       /* 0 */
  uint32_t offsets[4];
} md_ptexture_t;

typedef struct {
  float mins[3], maxs[3];
  float origin[3];
  float radius;
  uint32_t headnode;
  uint32_t firstface, numfaces;
} md_psubmodel_t;

/* MD_PKF_LIGHT4: each face's light, a style after another, is a byte of
 * the samples' least, a byte of their range, then a nibble a sample (the
 * first high): least + (n * range + 7) / 15 (md_light4). lightofs is the
 * offset of the first style's two bytes. Without it, a byte a sample.
 * md_light_bytes gives a style's bytes, either way. */

/* An alias model: the triangles and skins, and no frames, which the TT
 * sends as each entity's pose. The skins may be smaller than the model's
 * own: the stverts are for the pack's skins. */
typedef struct {
  float scale[3];
  float scale_origin[3];
  uint16_t numverts, numtris;
  uint16_t numskins; /* single skins and groups' skins, in order */
  uint16_t skinwidth, skinheight;
  uint16_t size;      /* the model's size (mdl_t's), rounded: when it is
                         far enough to be drawn a point at a time */
  uint32_t stverts;   /* uint16_t s, t; s's bit 15: on the seam */
  uint32_t triangles; /* uint16_t v[3]; v[0]'s bit 15: faces front */
  uint32_t skins;     /* numskins of skinwidth x skinheight bytes */
} md_palias_t;
#define MD_STV_ONSEAM 0x8000
#define MD_TRI_FRONT 0x8000

/* A sprite: its frames, single and groups', in order. */
typedef struct {
  uint16_t type;
  uint16_t numframes;
  uint16_t maxwidth, maxheight;
  float beamlength;
  uint32_t frames; /* md_pspriteframe_t[numframes] */
} md_psprite_t;

typedef struct {
  uint16_t width, height;
  float up, down, left, right;
  uint32_t pixels;
} md_pspriteframe_t;

/* ------------------------------------------------------------------ */
/* Value helpers (both endians)                                         */
/* ------------------------------------------------------------------ */

static inline void md_put32(uint16_t *p, uint32_t v) {
  p[0] = (uint16_t)(v & 0xFFFFu);
  p[1] = (uint16_t)(v >> 16);
}

static inline uint32_t md_get32(const uint16_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 16);
}

/* 4 bytes of id's files, little-endian, from any address. */
static inline uint32_t md_le32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
         ((uint32_t)p[3] << 24);
}

/* A float as its 32 bits, low word first. */
static inline void md_put_f(uint16_t *p, float f) {
  union { float f; uint32_t u; } v;
  v.f = f;
  md_put32(p, v.u);
}

static inline float md_get_f(const uint16_t *p) {
  union { float f; uint32_t u; } v;
  v.u = md_get32(p);
  return v.f;
}

/* MD_PKF_LIGHT4: a style's bytes for a face of n samples, and a sample
 * from its nibble; without it, a byte a sample. */
static inline unsigned md_light_bytes(unsigned n, int light4) {
  return light4 ? 2u + ((n + 1u) >> 1) : n;
}

static inline unsigned md_light4(unsigned least, unsigned range,
                                 unsigned nibble) {
  /* (x * 4370) >> 16 is x / 15 for x to 4693, and x is at most
   * 15 * 255 + 7: no divide */
  return least + (((nibble * range + 7u) * 4370u) >> 16);
}

/* Unpack n bytes carried ST-style (high byte first in each word). */
static inline void md_get_bytes(uint8_t *dst, const uint16_t *src,
                                unsigned n) {
  unsigned i;
  for (i = 0; i + 1u < n; i += 2u) {
    const uint16_t w = src[i >> 1];
    dst[i] = (uint8_t)(w >> 8);
    dst[i + 1u] = (uint8_t)(w & 0xFFu);
  }
  if (i < n) dst[i] = (uint8_t)(src[i >> 1] >> 8);
}

/* Fletcher's sums over bytes as little-endian 16-bit words (n even):
 * a pak's directory, and a pack's bytes. Start both at 0; md_sum_value()
 * gives the word. */
typedef struct {
  uint32_t a, b;
} md_sum_t;

static inline void md_sum(md_sum_t *s, const uint8_t *p, unsigned n) {
  uint32_t a = s->a, b = s->b;
  for (; n >= 2u; n -= 2u, p += 2) {
    a += (uint32_t)p[0] | ((uint32_t)p[1] << 8);
    b += a;
  }
  s->a = a;
  s->b = b;
}

static inline uint32_t md_sum_value(const md_sum_t *s) {
  return s->a ^ (s->b << 16) ^ (s->b >> 16);
}

#endif /* __ASSEMBLER__ */

#endif /* QUAKE_MD_PROTOCOL_H */
