# Quake Accelerator

Microfirmware for the [SidecarTridge Multi-device](https://sidecartridge.com)
that draws TTQuake's 3D view. In the source it goes by MD/Quake for short.

The TT keeps running the game: the server and the QuakeC, the client, the
sound, the status bar, menus and console, and the keyboard and mouse. Each
frame it sends the Multi-device the view, the leaves in sight, the light
styles, the dynamic lights, the entities, each alias model's pose and the
particle effects the client asked for. The Multi-device's RP2040, at
400 MHz, draws the view with id's renderer, ported to it, and converts it
to the TT's eight planes in the cartridge window. The TT copies it to the
screen while the RP2040 draws the next.

Without the Multi-device, or if it stops answering, `TTQUAKE.TOS` draws
the view itself, as it always has, so one program serves both. With too
little memory for the TT to draw, it runs only with the Multi-device:
see [With less memory](#with-less-memory).

## Installation

You need a SidecarTridge Multi-device. The game's data stays on the TT:
the card needs nothing but the firmware.

1. Build the firmware (`make -C sidecart build`, below), or take
   `<uuid>.uf2` and `<uuid>.json` from `dist/`, and copy both into `/apps`
   on the Multi-device's microSD card.
2. On the Booster screen, press Esc for the app list and select TTQuake
   Accelerator. The TT restarts and prints this as it boots, or
   `Quake Accelerator not responding` in place of the first line if the
   firmware isn't running:

   ```
   Quake Accelerator <version> ready
   GPLv3 (c)2026 Neil Rackett

   Run TTQUAKE.TOS from GEM Desktop
   ```

3. Run `TTQUAKE.TOS` as usual. Its console says
   `SidecarT: Quake Accelerator <version> draws the view` when it will
   use the Multi-device, or why it won't, such as `SidecarT: none` or
   `SidecarT: no answer to HELLO`.

To go back to Booster, turn the TT on while holding the Multi-device's
SELECT button.

## Each level

When a level loads, the TT makes a pack of it and sends it to the
Multi-device, which keeps it in its flash. What the game doesn't need, the
TT reads from the level's files as it makes the pack: the faces, their
corners and light, the textures' pixels and the skins. The pack holds what
drawing needs and nothing else:

- each BSP's planes, vertices, nodes, leaves, faces with their vertices,
  texture axes and submodels, without the hulls, the visibility or the
  edges;
- the faces' light;
- the textures' mips 1 to 3 (mip 0 is left out: the view is at most
  160x120), and the sky's and the liquids' mip 0;
- the alias models' triangles and texture coordinates, and their skins at
  half size;
- the sprites;
- the colour map.

The models' frames stay on the TT, which sends each model's pose with the
frame.

A pack is named by its checksum, so entering the same level again, after
dying or loading a game, finds it in the flash and sends nothing. The
flash holds one pack at a time.

When a pack would be larger than the flash, it gives up in this order,
until it fits:

1. light in 4 bits a sample, with each face's least and range;
2. mip 1 of the textures least seen, as few of them as will do: those
   that cover the least of the level for each texel;
3. the skins at a quarter size.

The console says what it gave up, for example:

```
SidecarT: maps/e1m3.bsp, 991 KB, light in 4 bits, no mip 1 in 10 of 73 textures, sent in 19.6 s
```

If a level still won't fit, or doesn't arrive, the TT draws that level
and tries the Multi-device again at the next. With less memory, the game
stops instead (below).

## Each frame

1. The TT runs the game and the client for frame N, and makes the frame's
   records (`SC_RenderView`, in place of `R_RenderView`).
2. In `VID_Update`, it waits for frame N-1, copies it to the screen, and
   sends frame N.
3. The RP2040 draws frame N while the TT runs frame N+1.

So the view is a frame behind the game. `sc_pipeline 0` waits for each
frame instead. Rows where the 2D draws over the view, such as the console
or a message, are put together from the RP2040's chunky copy of the view
and converted on the TT.

The TT's 68030 data cache is turned off only while it touches the
cartridge (`SC_BusBegin` and `SC_BusEnd`).

## With less memory

TTQuake needs 5.3 MB for its hunk to draw the view itself. With less, and
the Multi-device, it runs lean: the TT keeps of each level only what the
game needs (its planes, nodes, leaves, clip hulls and visibility, and its
textures' names and axes), and of each model all but its skins. It has no
surface cache or z buffer, and 512 particles. A TT with 2 MB of ST-RAM
and 4 MB of TT-RAM plays every level this way. `-lean` on the command
line asks for it with more memory.

Lean, the TT has nothing to draw with, so if the Multi-device stops
answering, or a level won't go into its flash, the game stops with a
message. Without the Multi-device, TTQuake says how much more memory it
needs, with and without it, and stops.

## Settings and commands

| | What it does |
| --- | --- |
| `sc_draw 0` or `1` | 0 has the TT draw the view, with the Multi-device still there. |
| `sc_pipeline 0` or `1` | 1 (the default) overlaps the Multi-device's drawing with the TT's next frame. |
| `sc_stats 0` or `1` | 1 prints, every 100 frames, the time waited for the Multi-device, the words sent, and the most edges, surfaces, spans, surfaces made, models and particles in a frame, with what it ran out of. |
| `scinfo` | The Multi-device's state: its version, the pack, errors, and the last frame's counts and times. |
| `-nosidecart` | On the command line: don't look for it. |
| `-lean` | On the command line: run lean, as with too little memory to draw (above). |

## Trying it on a TT

Put these words in `ARGS.TXT` beside `TTQUAKE.TOS`, to log the console to
`ID1/QCONSOLE.LOG` and time `demo1`:

```
-condebug +sc_stats 1 +timedemo demo1
```

`-condebug +sc_stats 1` alone logs a game as you play it. In the log:

- `SidecarT: Quake Accelerator <version> draws the view`: it was found.
- `SidecarT: maps/e1m3.bsp, 991 KB, ... sent in 19.6 s`: the level's
  pack, and how long it took to make and send.
- Every 100 frames, `SidecarT: 100 frames in ... ms; ... ms waiting,
  ... us drawing and ... words sent a frame`: the time the TT waited
  for the Multi-device, and the RP2040's own time to draw a frame. If
  the TT waits, the RP2040 sets the frame rate; if not, the TT does.
- The line after: the most edges, surfaces and particles in a frame, and
  what ran out (`overflows`, in hex: 1 edges, 2 surfaces, 8 the surface
  cache, 10 the entities or a model's pose, 20 particles).
- `SidecarT: ...; the TT draws the view`: it gave up, and why.

`scinfo` in the console shows the same for the last frame. With
`-nosidecart`, the same run times the TT's own drawing. The ROTT
Accelerator's `PINGTEST.TOS` and `UPTEST.TOS` (in `atarist-rott`) test the
cartridge's commands and time copying a view of this size, in TT low,
with its own firmware.

## Limits

The RP2040 has 192 KB of RAM for everything, and the cartridge window's
64 KB holds the frame, its chunky copy and the z buffer. The renderer's
tables are sized to fit:

| | |
| --- | --- |
| surface cache | 40 KB |
| edges | 1,216 |
| surfaces | 400 |
| particles | 320 |
| alias model vertices | 340 (Chthon has 325) |

id's renderer caches each map edge's emitted edge, so a face reuses the
edge its neighbour emitted. That takes a word of RAM for every edge of the
map, which there isn't room for, so each face emits all of its own, and a
frame needs more of them. When the edges or surfaces run out, the faces
not yet drawn are left out of that frame; the world is drawn front to
back, so they are mostly the furthest away. `demo1` to `demo3` need up to
about 1,260 edges and 410 surfaces, and ran out of one or the other in 3
of their 28 stretches of 100 frames. When the particles run out, an
explosion or a teleport has fewer.

## Building

The firmware needs the Arm GNU toolchain and the submodules
(`git submodule update --init --recursive` in the repository root). The
cartridge stub is built with `stcmd`, as the game is.

```sh
export PICO_TOOLCHAIN_PATH=/path/to/arm-none-eabi/bin
make -C sidecart build     # release firmware: dist/<uuid>.uf2 and .json
make -C sidecart debug     # debug firmware, with a serial console
make -C sidecart emu       # the firmware for EmuMD
```

`make build` copies the `.uf2` and `.json` into the repository's `dist/`
too, beside `TTQUAKE.TOS`. `version.txt` holds the version.
`MD_PROTOCOL_VERSION` (`include/quake_md_protocol.h`) must be the same in
`TTQUAKE.TOS` and the firmware: with a mismatch the TT says so and draws
the view itself.

## How it works

| Where | What |
| --- | --- |
| `include/quake_md_protocol.h` | The protocol, shared by both sides: the window's layout, the status words, the commands, a frame's records and the pack's format |
| `../src/sc_tt.c` | The TT's side: HELLO, the frame's records, the copy, giving up |
| `../src/sc_pack_tt.c` | The level's pack, made on the TT |
| `rp/src/md_proto.c` | Decodes the commands, read through ROM3, in an interrupt into a queue |
| `rp/src/md_main.c` | The commands: HELLO, the pack, frames |
| `rp/src/md_pack.c` | The pack in flash |
| `rp/src/md_video.c` | Chunky to planar, into the window |
| `rp/src/quake/` | id's renderer, ported: the BSP, edges, spans, the surface cache, alias models, sprites and particles |
| `target/atarist/` | The cartridge's boot code, which prints the banner |
| `emu/` | The glue for EmuMD |

The transport, the flash pack and the cartridge stub come from the ROTT
Accelerator (`atarist-rott`). Commands go as ROM3 reads, a word each,
framed with a checksum and a token salted for each attempt; the
RP2040 writes the token back to ROM4 when it has a command. Flash writes
hold its interrupts off, so the TT's waits are long enough for an erase.

The renderer is id's C, with these changes for the RP2040:

- The BSP is walked with a stack of its own, not by recursion: core 0's
  stack is 4 KB, and E1M3's BSP is 86 deep.
- Faces store their vertices in order, not edges and surface edges.
- The view's planes go straight to the window; the z buffer is the
  window's frame buffer while the view is drawn, before the planes go
  there.
- Small tables live in the window where the TT never reads, and in the
  2 KB of SCRATCH_X below core 1's stack.
- An alias model's pose comes with the frame, and its skin's texels at
  half size.

The light styles' values come from the TT, so `r_flatlightstyles` holds
them still on the Multi-device too.

## Testing without hardware

The firmware also builds for [EmuMD](https://github.com/neilrackett/emumd),
which runs Multi-device firmware in its own build of Hatari. EmuMD is a
submodule in `emu/emumd`; `mdfw.ini` says how to build the firmware for
it.

```sh
cd sidecart
emu/emumd/tools/mdfw hatari   # once: EmuMD's Hatari
emu/emumd/tools/mdfw build    # build/ttquake-accelerator.mdfw
emu/emumd/tools/mdfw run      # dist/TTQUAKE.TOS on a TT
```

From the repository's root, `make emu` builds TTQuake and the firmware
and plays it with them, as `make play` does, and `make emutest` runs a
test script (see [Testing](../docs/testing.md#a-sidecart)):

```sh
make emu
make emutest TEST=tests/play.txt   # in tmp/runs/scplay
```

EmuMD's RP2040 takes no time to draw, and its flash none to write, so it
shows that the pictures are right, not how fast they come.

## Licence

The firmware is GPL-3.0-or-later (see `../LICENSE`); it includes code from
the ROTT Accelerator, md-doom and the SidecarTridge microfirmware
templates. The renderer in `rp/src/quake/` is based on id Software's
Quake, which is GPL-2.0-or-later, and the protocol header is
GPL-2.0-or-later, as TTQuake's id code includes it.
