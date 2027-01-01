# Working on TTQuake

TTQuake is id Software's WinQuake, the software renderer, ported to the
Atari TT and demade for it: the single player game, in TT low (320x480,
256 colours), with the 3D view at half resolution. It is id's C with the
TT's changes inside `#ifdef TTQUAKE`, drivers of its own (`src/*_tt.c`)
and assembly for the hottest loops (`src/*_tt.S`). The same program runs
on a Falcon with an FPU (`tt_falcon`). This file holds the rules and the
lessons that the docs don't: read the docs for what things are.

| For | Read |
| --- | --- |
| what it plays, controls, settings, running it on a TT | [docs/playing.md](docs/playing.md) |
| getting the data, building, `make` | [docs/building.md](docs/building.md) |
| what changed from id's Quake, file by file | [docs/how-it-works.md](docs/how-it-works.md) |
| test scripts, TTQuake's commands, profiles | [docs/testing.md](docs/testing.md) |
| the SidecarT's firmware, which draws the view | [sidecart/README.md](sidecart/README.md) |

## Rules

- **Commit or push only when Neil asks.** No `Co-Authored-By` trailer and
  no attribution lines, in commits or pull requests.
- **No game data in Git**: not `quake106.zip`, not `PAK0.PAK`, not a test
  fixture or a demo. `dist/`, `build/` and `tmp/` are ignored for this
  reason.
- **Folders**: objects in `build/`; only what the TT needs in `dist/`
  (`TTQUAKE.TOS`, and `PAK0.PAK` in `dist/ID1`), and the SidecarT's
  firmware (`<uuid>.uf2` and `.json`, from `make -C sidecart build`), and
  the tests to run on a TT (`dist/TESTS`, from `make tttests`); the
  download, the unpacked data (`tmp/ID1`), test runs (`tmp/runs`) and TOS images
  (`tmp/tos`) in `tmp/`. Nothing points at other checkouts on Neil's
  computer.
- **id's code stays id's**: change it inside `#ifdef TTQUAKE`, with id's
  version in the `#else` where it replaces id's, so the two can be
  compared. New files for the TT
  end in `_tt`. A switch to put id's C back in place of an assembly
  routine is `TT_C...` (`TT_CSPANS`, `TT_CSURF`, `TT_CEDGE`, `TT_CFACE`,
  `TT_CPOLY`, `TT_CHULL`).
- **Headers**: code, scripts and workflows start with
  `Copyright (C) 2026 Neil Rackett` and
  `SPDX-License-Identifier: GPL-3.0-or-later`. A file based on id's says
  so, with id's copyright and GPL-2.0-or-later. An id file with
  substantial changes keeps id's notice, under a header of Neil's for
  "the TTQuake changes". Markdown files have no header.
- **Docs wording**:
  - Leave Hatari's speed against a real TT out of the docs, and any
    figures estimated from it, `tools/fpucost.py`'s included. Real-TT
    numbers go in only once measured on Neil's TT.
  - Write as the rest of the docs do: plain British English, short
    sentences, no marketing.

## Build

```
./build.sh                       # fetch and unpack the shareware data, then compile
STCMD_NO_TTY=1 stcmd make        # compile dist/TTQUAKE.TOS only (agents, CI)
```

gcc 13 `m68k-atari-mintelf` with mintlib, through `stcmd`
([atarist-toolkit-docker](https://github.com/neilrackett/atarist-toolkit-docker)),
`-m68020-60 -mtune=68030 -O2`. Keep the build free of warnings. `make`
doesn't see a change of `OPTFLAGS`: `make clean` first. `host.c` and
`host_cmd.c` both print the time they were built: compiled in the same
second, the linker keeps one copy, and a second apart, two, which makes
the program 28 bytes longer and moves its data. Compare builds by their
code, not their size.

MiNTLib's start-up calls `_checkcpu` before anything else, and the
linker takes TTQuake's (`src/start_tt.S`) in place of MiNTLib's, which
printed that the program needs a 68020 and ended it at once: from the
desktop, an ST showed a flash of text. TTQuake's says what it needs and
waits for a key, on an ST, or a Falcon without an FPU. It must run on a
68000: it is assembled for one (`.arch 68000`, as `.cpu 68000` clashes
with `-m68020-60`), reads the cookie jar itself, and calls nothing in
MiNTLib, which is built for a 68020. It is last in the link, so it moves
nothing. To try it, boot Hatari as an ST with EmuTOS (`--machine st`).
A 1 MB ST can't load the program at all, and TOS says so.

**The start-up logo** (`nr_logo.c`, `.h`: the same two files in all of
Neil's games, so never changed here) has the screen from before
`Host_Init` until it is done (`VID_TT_LogoStart`, `VID_TT_LogoEnd`).
Whatever TTQuake prints to TOS in between would go into the picture:
`Sys_Printf` prints nothing once the mode is set (`sys_video_up`). What a
player must read is said with `TT_Say` before the logo or after
`TT_Restore`, and what only a test needs with `say_test`, which prints
with `-text` alone and logs with `-condebug` always. `-text` has no logo,
and TOS's screen until `Host_Init` is done.

## Test

`tools/test_hatari.sh NAME SCRIPT [SECONDS]` runs a script headless; the
console is `tmp/runs/NAME/hd/ID1/QCONSOLE.LOG`. Hatari runs as a TT with
its CPU at 16 MHz, 2 MB ST-RAM and 16 MB TT-RAM (`tools/hatari_tt.sh`);
keep timings at 16 MHz, so they compare. `MACHINE=falcon` runs a Falcon
with 14 MB and a 68882, from TOS 4.04 in `tmp/tos`: run `shots` on both
after a change to the drivers, and compare each with a build known to be
right, as a Falcon's shots come out as a TT's.

**On Neil's TT** the tests run with no one there: `make tttests` makes
`dist/TESTS`, whose `RUNTESTS.TOS` runs those in `tests/run.lst` and
keeps each one's logs and shots in `TESTS\RUNnn` (`docs/testing.md`). A
test must end the game to run there (`quit`). Ask Neil for the `RUNnn`
folder: `RUN.TXT` in it is the summary, with what TTQuake printed to TOS
(`TTQUAKE.LOG`, which `-condebug` writes). `RUNTESTS.TOS` loads into
ST-RAM and must take none of TT-RAM: in the first run it was in TT-RAM,
and the lean hunk was 10K short.

**Before keeping a change to the renderer**, run `shots` and compare its
PNGs with a build known to be right (`docs/testing.md`). Fixed point moves
the odd texel; anything else is a bug.

**Timing**: `demo1` (a timedemo) and `play` (`ttbench`). A run is
deterministic: the same build gives the same time every run. With
`host_framerate` set, as `play` sets it, every build also plays the same
game: each frame takes the same time, `Host_Frame` draws no random number
of its own, and the random numbers start afresh when the level loads
(`SV_SpawnServer`). Anything that draws a random number a number of times
that depends on how fast the build runs (the mixer's start offset did)
breaks that. A test's `.cfg` becomes `AUTOEXEC.CFG` and runs before the
command line, so a test that loads a map there sets `host_framerate` at
its top. Hatari's time leaves out most of what the 68882 and the
68030's long multiplies and divides cost, so judge a change by
`tools/fpucost.py` on a `PROF=1` run of `demo1`, or of `play` for the
game, not by Hatari's frames a second alone.

## The 68030: lessons

- **The 68882 is the cost Hatari hides.** It takes tens of clocks for each
  operation (a multiply about 70, a divide about 100, a sine hundreds), and
  Hatari counts only its bus cycles. The 68030's `muls.l` takes about 44
  clocks and `divs.l` about 90, and Hatari counts about 5. A change that
  Hatari shows as no faster can be well worth having on a TT, and the
  other way round: price it with `fpucost.py`.
- **Integers, in the formats the code already uses.** Vertices are kept in
  eighths of a unit (`ipos`, `Mod_VertFixed`); the view's rows in 1.12
  (`r_imat`); view space in 2^-15 units; u in 12.20, v in 16.16; 1/z as
  2^39 / z. Clip distances are 64-bit products with the frustum's normals
  in 1.14. `(long long)a * b` compiles to one `muls.l` with a 64-bit
  result; a 64/32 divide is inline `divs.l`, with `bvc` to catch overflow
  and saturate (`TT_Div64`, `m68k_tt.h`). 16-bit multiplies (`muls.w`)
  are cheaper still, where the values fit: cast both operands to `short`.
- **Once a frame, not once a use.** A vertex is projected once for each
  `r_vertstamp` (a frame, or a brush model's transform), and remembers its
  sides of the frustum (`dmask`). A plane's 1/z gradients are kept in the
  plane (`R_PlaneZi`), and a texinfo's axes in view space in the texinfo
  (`D_CalcGradients`). `R_TransformFrustum` and `R_FrustumDists` move the
  stamp on: anything that changes `modelorg` or the view must call one.
- **Only what is drawn.** About 55 surfaces a frame are drawn in demo1,
  far fewer than the faces the edge code sees. Each world face's box is
  checked against the view before its edges (`R_BoxClip`): 226 faces a
  frame went to `R_RenderFace` and 114 of them made no edge; now 116 go
  and 4 make none. A world surface's
  1/z gradients wait (`zilater`, `R_SurfZi`) until `D_DrawSurfaces` draws
  it or `R_BmodelInFront` compares a brush model's surface with it; both
  run under the world's transform. A brush model's are made at once, as
  its transform is gone by then.
- **GCC and floats**: a function that keeps a float in a register across a
  call saves and restores the FPU's registers with `fmovem`, which costs
  more than the work in a short function. Put the float work in a
  `noinline` helper of its own (`R_FixSetup`, `R_VDistSet`, `R_NodeSide`).
- **GCC 13 can compare a float without testing it.** A float a function
  returns comes back in d0. Stored with `move.l` and then compared, it was
  branched on with `fbcc`, on whatever the 68882 had last tested. So the
  planes' `signbits` (`Mod_LoadPlanes`) were wrong wherever the last test
  had been negative, and changed with what ran before. Test such a float's
  bits (`Q_FORDER`), and run `tools/fpcc.py` after a build: it lists each
  `fbcc` with no FPU instruction before it, after a call or a function's
  start, and lists none now. GCC does the same with a float it puts
  together in d0 itself, as an inline byte swap does.
- **The 256-byte caches.** A long C path misses the instruction cache all
  the way; `tools/funcstat.py` shows the misses. The inner loops are
  assembly, short, with their variables in registers: GCC kept span_p and
  the like in memory and called a function for each edge.
- **Where code lands moves its time.** Moving the code (a function added
  before it, or aligned to the cache's 16-byte lines) changes the total by
  up to 1% in either direction, and aligning GCC's functions to 16 bytes
  made it slower overall. So each assembly file starts on a cache line of
  its own (`.balign 16`), `TT_PAD` bytes in, and a change to the C before
  it no longer moves its loops. demo1 was timed with each file at each of
  the eight places (0 to 14): 4 was best for the spans and 12 for the
  edges; for c2p, the surface blocks, the alias spans and a face's edges
  (`r_draw_tt.S`) no place was clearly better, so they take 0, as do the
  sound and the hull test, which weren't timed. The C still moves: a
  change worth less than about 1% to it can't be told from where it
  happens to land. And `.balign 16` is from the start of the program's
  text, which TOS loads at the start of the largest free block: run from
  Hatari's desktop, as `test_hatari.sh` runs it and as `TT_PAD` was
  timed, TTQuake's basepage and text are 14 bytes into a line. 2 bytes
  lower, demo1 took 1.8% longer. Neil's TT can't put it there: a resident
  program that hooks GEMDOS with the XBRA id `PALN` starts every
  program on a 4-byte boundary, so TTQuake is 0, 4, 8 or 12 bytes
  in, wherever the memory below leaves it. `RUNTESTS.TOS` keeps the
  first few bytes of the largest block while TOS loads TTQuake, to put
  it 12 bytes in, the fastest of those in Hatari: with TTQuake drawing
  the view, demo1 took 1.7% longer than at 14, and up to 1.1% longer
  again at the others. `TT_PAD` was timed at 14, so a TT like Neil's
  might gain by timing it again at 12. With the cartridge drawing the
  view the TT runs other code: the four took the same time, 14 took 1.8%
  longer, and on Neil's TT 4 and 12 gave the same times. From a TT's
  desktop TTQuake lands where it lands: the log's `program at` gives the
  address.
- **Spans** (`d_scan_tt.S`): perspective every 16 pixels. A span's set-up
  took longer than its pixels, so the row terms carry from one span to the
  next (a surface's spans come a row apart, bottom up), and the last
  segment's steps multiply by a table of reciprocals. Where Z is the same
  along the row (`G_ZU` 0: floors and ceilings, the view not rolled), a
  span longer than 16 takes one step from end to end, and its z buffer is
  a fill: about a fifth of the spans in `play`. The pixels themselves are
  the texel reads, which miss the data cache most of the time.
- **The surface's gradients** (`D_DrawSurfSpans`) are floats, about a
  hundred FPU instructions a surface: half what `D_CalcGradients` and
  `D_DrawSpans8` took, as what is the same for a texinfo is made once
  (`D_TexinfoView`). Doing the scaling and conversion in integers, on the
  floats' bits, took as long as the 68882 had: its range is wide, and the
  68030's instructions to follow it were many. The 68882 isn't slow next
  to integer code that has to do its work.
- **Brush models that don't turn** (nearly all) take `R_FrustumDists`
  instead of `R_TransformFrustum`, before and after; `D_DrawSurfaces` does
  the same.
- **The alias models' transform** is made once, in `R_AliasCheckBBox`, and
  kept for `R_AliasDrawModel` (`alias_setent`). The view model never goes
  through the bounding box check, so it is made afresh.
- **Particles**: `R_PartSkip` thins them where they are made;
  `R_RocketTrail` steps further instead. They are made in floats, by id's
  code, and moved and drawn in fixed point: a particle is converted the
  first time it is drawn (`fresh`), into unions with the floats, and
  `D_DrawParticle` projects it with `muls.l` and `divs.l`. Fields of their
  own took 72 KB of the hunk for the 2048 particles.
- **Which side of an axial plane** needs no 68882. A float's bits, with
  the sign folded in (`Q_FORDER`, mathlib.h), order as the float does, so
  a compare of two ints finds it. Most of the BSP's and the hulls' planes
  are axial: `Mod_PointInLeaf`, `BOX_ON_PLANE_SIDE`,
  `SV_RecursiveHullCheck`, `R_LightPoint`'s walk and
  `SV_HullPointContents` (`world_tt.S`) take this path, and use the 68882
  only for a slanted plane or a plane that splits a trace. The hull test
  tries a slanted plane in integers too (`hull->iplanes`, 16-bit
  multiplies), and leaves it to the 68882 only within a unit of the plane,
  where the rounding could get the side wrong: a few times a frame.
- **The game** costs nothing in demo1, as a timedemo runs no server, but
  in `play` it is a good part of a frame: the QuakeC VM
  (`PR_ExecuteProgram`), the physics' traces through the hulls, and the
  monsters' moves. Profile `play`, not demo1, for a change to it
  (`docs/testing.md`, `PROFSTART`). A change to the game must leave it
  playing as id's C does. To show that, log a hash of every edict's fields
  and of `pr_globals` each server frame (at the end of `SV_Physics`), in
  the change's build and in one with id's C (its `#else`, or a `TT_C...`
  switch), and compare the logs of `play` and `levels`: as every build
  plays the same game, they must match frame for frame. Run both with
  `sv_holdunseen 0`, as holding monsters changes the game (below). Hash
  the fields by `pr_fielddefs` and `pr_globaldefs`, and a string by what
  it says, not its offset: some are offsets of the engine's own memory
  (the world's model name, `mapname`), which moves between builds of
  different sizes. Pointers (the edicts' `area` links) differ too: leave
  them out. Where a routine stands alone, check it against id's C on
  every call as well: the hull test (`world_tt.S`) was, in `play` and
  `levels`. The monsters ask for their leaf each time they think
  (`PF_checkclient`), so it is kept in the edict until they move.
- **Monsters out of sight** were most of the game's time in `play`: the
  game took 75 ms a frame (`fpucost.py`) with id's code, and 25 with
  `sv_holdunseen 2`, within a millisecond of a build with every monster
  frozen. Those on patrol cost the most, as they walk every tenth of a
  second; those standing guard think as often, to look for the player.
  `sv_holdunseen` holds a monster that hasn't found anyone while none of
  the leaves it touches is in the player's sight (`SV_FatPVS`, as
  `SV_WriteEntitiesToClient` sends from): with 2, guards and patrols; with
  1, guards only, which saved a quarter as much. A held monster couldn't
  have seen the player (`PF_checkclient` tests fewer leaves), and none is
  held for a tenth of a second after a monster has spotted the player
  (`sight_entity_time`), so that those near it wake. With 1 the monsters
  wake as in id's Quake: in 300 frames of E1M2 and E1M3 the same monsters
  hunted the player at each step. With 2 a patrol that would have walked
  into sight doesn't (E1M3's), so 2, the default, changes the game a
  little, and saves most where there are patrols: Hatari's time for E1M3
  fell by a quarter, for E1M2 by a sixth.
- **The QuakeC interpreter** runs about 700 statements a frame in `play`,
  and its time is the instruction cache's misses: each statement jumps to
  code that isn't in the cache, and each instruction of the loop's head
  takes 9 to 13 clocks in Hatari. Its simple statements in assembly
  (arithmetic, compares, loads, stores, jumps, handing calls and returns
  back to the C) made no difference: QuakeC calls so often that each run
  of them was three or four statements, and the assembly missed the cache
  as the C did. Don't try it again without the calls and returns.
- **Cvars by name**: QuakeC asks for four cvars a frame of `play` by name
  (`PF_cvar`), and each time `Cvar_FindVar` compared the name with every
  cvar's, 112 calls of `Q_strcmp`: 1.8 ms a frame by `fpucost.py`. It
  keeps the cvars of the last 16 names' addresses now (`cvar.c`), and
  checks the one it finds by its name. A slot for each address's low bits
  put two of `play`'s four names in one slot, each putting the other out,
  and saved half as much.
- **The 2D over the view** cost more than its letters. In EmuMD's `demo1`
  the messages took 8.3 s of 56.6 (`con_notifytime 0`, 48.3 s).
  `VID_Update` put each row they drew in together at full width, the 3D
  under the 2D, and converted it (`c2p_full2`); it now copies the view
  first, as it does a row with no 2D, and converts only the groups of 16
  pixels the 2D drew in (`compose_groups`). `Con_DrawNotify` draws each
  line at the console's width, and a space drew nothing but still marked
  its rows; `Draw_Character` returns at once for a blank character now
  (`draw_blank`). `demo1` took 52.7 s. What is left is the letters:
  drawing them, putting their groups together, a byte at a time, and
  converting them. Four bytes at a time, as a long, was slower: four in
  five longs of a message's groups have some of a letter in them.
  `compose_groups` is `noinline`, as inlined it took the registers of
  `VID_Update`'s loop over the rows, which kept `y` on the stack.
- **The status bar** is drawn by id's `Sbar_Draw` only when something on
  it changes, but then all of it, and its 48 rows were converted whole,
  once for each page: in EmuMD's `demo1`, in about 270 of its 969 frames,
  3.9 s of the 52.7. Each bar row is now kept as it was converted
  (`bar_copy`, 15 KB of the hunk's high end), and only the groups of 16
  pixels that differ from it are converted, to each page in turn
  (`bar_dirty`, `convert_bar`): an ammo count is 5 groups of the 20, the
  face 2. `demo1` took 50.3 s. Most of what is left of the bar is reading
  a row and its copy for each row the bar drew (`bar_changes`): with the
  data cache on or off, it took the same, and GCC's loop took 1.7 times
  as long as `cmpm.l`. While nothing draws on the bar, `bar_busy` skips
  all of it.
- **Sound** is mixed into a 16 KB ring in ST-RAM (1.3 seconds) that the
  DMA loops over; the mixer's cost grows with the time a frame takes, so
  it falls as the frame rate rises. id's mixer kept 0.1 seconds ahead of
  the DMA (`_snd_mixahead`). Even with the renderer's extra updates
  (`S_ExtraUpdate`), the waits between updates at two or three frames a
  second were longer, and the DMA played what its last pass had left in
  the ring: it sounded like noise, and a recording of demo1 repeated
  itself at the ring's length (8 KB then, 0.654 seconds). `S_Update_` now
  mixes ahead by a quarter more than the longest recent wait, and a 32nd
  of a second, so a sound starts about a quarter of a wait late. It cost
  1.3 ms a frame of `play`. To check the sound, record a run (Hatari's
  `--avirecord`) and look for repeats at the ring's length, or for a
  sample from PAK0 in its spectrum.
- **Light styles**: an animated style changes every tenth of a second of
  the game, which is every frame of `play`, and each surface it lights is
  made again: 942 surfaces were made in `play`'s 100 frames, 391 with the
  styles held. `r_flatlightstyles 1` (the default) holds each at its
  average; `shots` sets it 0, so that it compares the renderer with id's.
- **The gun**: no monster is in view in `play`'s 100 frames, so its
  models' time is the view model's: about 80 triangles a frame reach the
  back-face test, 30 are drawn, and 34 go through id's clipper first, 24
  of them for the near plane. `r_drawviewmodel 0` is the largest single
  setting.
- **The TT drawing the view** (December 2026, `r_ent_tt.c`): what it can
  leave out, as id's renderer itself has little left to give. By
  `fpucost.py`:

    | ms a frame | before | now | with `r_halfrows 1` |
    | --- | --- | --- | --- |
    | `play` | 332 | 291 | 232 |
    | `still`, before with the settings below at 0 | 415 | 39 | 39 |
    | `demo1` | 530 | 494 | 419 |

  - **1/z only where it is read**, models behind walls left out, and the
    gun kept as pictures: `play` 332 to 290 ms, most of it the gun's. The
    models are checked before the world's spans are drawn, with their
    places on the screen (`R_AliasCheck`), so each is transformed once.
    With `r_guncache 0` and `r_halfrows 0`, `shots` is byte for byte what
    it was.
  - **The gun's pictures** are looked up by its frame and its transform.
    Keyed by its light too, a third missed in `play` and two thirds in
    demo1, as id's light comes from the level's east and turns against the
    gun. Made at one light, from above, and shaded as they are put back, 3
    in 100 missed in `play`.
  - **Half the world's rows** (`r_halfrows`): 290 to 232 ms. Off by
    default: Neil's choice (27 December 2026). The rows of
    id's renderer are globals (`r_refdef`'s, `ycenter`, `yscale`,
    `screenwidth`), swapped for the world's while it is drawn
    (`R_WorldRows`). Drawing alternate rows on alternate frames was turned
    down: at 5 frames a second it combs. Half the columns would save less,
    as most of a span's cost is its set-up and its divides.
  - **The world kept** (`r_keepworld`) while the view, the doors and lifts
    in it and the lights are the last frame's (`WorldSight`): a frame puts
    its picture and its 1/z back and draws the models. Firing kicks the
    view, so it is drawn again for a few frames after each shot.
  - **Rows converted only when they differ** (`put_view`, `vid_tt.c`):
    `still` 66 to 39 ms. The sums take 3 ms of it (`R_RowSums`), the game
    most of the rest.
  - The next things down are each 1 to 2% of `play`: `R_BmodelInFront` in
    integers, and converting a pair of half rows once.
- **The TT drawing the view, as more of a demake** (January 2027): what
  is left is the world's texturing, so these draw less of it. Neil's aim
  was 7 to 10 frames a second on a TT without the cartridge. By
  `fpucost.py`, ms a frame:

    | | `play` | `demo1` |
    | --- | --- | --- |
    | before | 292 | 494 |
    | `d_affine 1.5`, the default now | 257 | 474 |
    | and `r_halfrows 1` | 215 | 406 |
    | and `d_flat 2` | 203 | 375 |
    | and `d_flat 3` | 189 | |
    | and `d_flat 4` | 172 | 337 |
    | and `viewsize 80` (the `fast` test) | 166 | |
    | and `vid_scanlines 1` | 159 | |

  - **No real TT has run it**: Neil's has 4 MB of TT-RAM, too little for
    the TT to draw. With the accelerator, `fpucost.py` gave 58.9 ms a frame
    of `play` where his TT took about 67 (`RUN04`), so a TT may take a
    seventh longer than these.
  - **Affine spans** (`d_affine`, `D_AffineSpans`, `tt_affinespans`): a
    surface whose texels would be within 1.5 pixels of their places is
    drawn with one pair of steps, from a first-order expansion at the
    centre of its spans' box. 78% of `play`'s surfaces, but the small
    ones: the spans are still 51 ms, most of it the rest's pixels and
    divides. At 3 a frame took 3 ms less; with every surface affine, 20
    less, and the near walls swim. The bound must use 1/z's least value over the box (`lo`, with
    `z0` added): with the range's two ends mixed up, every surface passed,
    and the ceilings came out in stripes.
  - **Flat surfaces** (`d_flat`, `R_FlatColour`, `tt_flatspans`): by mip
    level, so the far ones first. Off by default, as it shows. A cache of
    256 surfaces' colours, each made by `R_BuildLightMap`, missed 40% of
    the time and took 7 ms a frame; each face's average light, kept from
    the level's load (4 bytes a face), takes under 1. The colours are
    picked as a TT's 4-bit palette shows them: picked from id's 8 bits, a
    dark wall's nearest colour was a different hue on the screen.
  - **The geometry is the floor.** With everything flat, the BSP, the
    faces' edges and the edge list are still about 80 ms of `play`, c2p 29
    (21 with scanlines) and the game and client 35: that is 7 frames a
    second before a texel is drawn.
  - **More TT-RAM buys little**: the time is the 68030's, and a table
    that misses its 256-byte data cache costs more than the register
    arithmetic it would replace. With 16 MB the surface cache is 1 MB
    (`vid_tt.c`): `demo1` took 375.9 s in Hatari with 256 KB, 371.4 with
    1 MB and 370.9 with 4 MB (`-surfcachesize`), so surfaces are made for
    coming into view, not for want of room. With the accelerator, `play`
    took the same lean as with 16 MB (21.3 frames a second in EmuMD).
    What 16 MB does give is a TT that can draw the view at all:
    `tests/run.lst` times each setting there, and `fast` all of them
    but scanlines, which Neil turned down for how they look (1 January
    2027).
  - **Tried and not kept**: a draw distance (nodes past 512 units left
    out: 173 to 166 ms in `play`, as the PVS leaves little that far); c2p
    writing with `movem.l` (no faster); skipping the groups of 8 pixels
    that are the last frame's (5 to 8% of them are, while moving); half
    the columns on top of half the rows (about 15 ms, for half the detail
    again).
- **Where a frame of `play` went before that** (`fpucost.py`, by object
  file, 333 ms in all): the world's spans and z buffer 33%, its BSP, edges and set-up
  30%, the 2D and c2p 10%, the gun 9%, the game 8%, sound 3%, the surface
  cache 2%. With every setting at its fastest (`viewsize 80`, no gun,
  scanlines, `d_mipcap 1`, steady lights, `-sndspeed 6258`) a frame takes
  262 ms, 79% of the default's. Each on its own saves: no gun 9.6%,
  `viewsize 80` 7.1% (90, 3.8%), scanlines 2.5%, 6258 Hz 1.7%,
  `d_mipcap 1` 1.1%. A build whose world spans, z buffer and view c2p
  did nothing (to find the bound) still took 188 ms: its BSP, edges and
  set-up alone, 99 ms, are all that 10 frames a second allow, and the
  gun (30) and the game (25) come on top.
- **The edges missed the instruction cache**: each went through
  `R_RenderFace`, `R_ClipEdge`, the projection and `R_EmitEdge`, several
  KB of C, so every instruction after a call back missed. A world face
  with no planes to clip against (two edges in three in `play`) now takes
  `R_FaceEdges` (`r_draw_tt.S`), its state in registers, and calls back
  only to project a vertex: 1.2% of `play`, 1.1% of demo1. The edge
  itself was not much of the time: what is left of the BSP, edges and
  set-up is spread over twenty functions and more, the largest
  (`R_BoxClip`, its 16-bit multiplies) a tenth of it. Deciding most of
  its planes with a bound from the box's sizes, without three of the six
  multiplies, made it slower in Hatari's count, where `muls.w` costs
  little; on a TT it might not be.
- **The game in real time** takes several of its steps for each frame
  drawn: `host_maxsteps` (default 1, id's tenth of a second) lets a frame
  move the game on by up to four tenths, in steps of a tenth. With the
  monsters out of sight held, a step costs about 24 ms of `play`
  (`host_framerate 0.2` and `0.4`: the game 48 and 97 ms a frame, against
  25), so 4 keeps real time at about 405 ms a frame, against 333 in slow
  motion. Before the monsters were held, a step cost 71 ms. The default
  stays at 1: each frame shows a tenth of a second of the game, as at 10
  frames a second, where in real time a monster moves four times as far
  between frames.
- **A level's load** held the screen for 10 s and more in Hatari after
  "Playing demo from demo1.dem": E1M3's, lean, 9.7 s from there to
  `R_NewMap`'s end. Two things took most of it. id's loop to resample the
  sounds from 11025 Hz read `sc->width` from memory each sample, as a
  store of a byte might have changed it: 5.2 s. And MiNTLib's `fread`,
  unbuffered, made 18 GEMDOS calls each time: a byte and the rest, and
  four times its test for a terminal (an `Fcntl` and three `Fseek`s).
  An alias model is read about 128 bytes at a time (`Mod_ReadNext`), so
  the models' 2,300 reads were 42,000 calls. Hatari answers GEMDOS for
  nothing, and a TT's TOS doesn't. The 8-bit sounds now take a loop of
  their own (`snd_mem.c`), and the files go through GEMDOS itself
  (`sys_tt.c`), a read smaller than 4 KB through a buffer: 6.1 s. Trace
  GEMDOS (`--trace gemdos`) after a change to how a file is read.
- **A Falcon without an FPU**, as most were sold, would need a build of
  its own in soft float. One was tried in December 2026, and not kept:
  - **The build:** TTQuake's C with `-m68030 -msoft-float`, linked with
    `-m68000 -msoft-float`. MiNTLib's `m68020-60` libraries use the FPU,
    and `-msoft-float` alone still picks them. `TT_CHULL` was set, as the
    hull test's slanted planes use the 68882, and `TT_FRound`
    (`m68k_tt.h`) was rewritten in C.
  - **The times:** a Falcon at 16 MHz, priced by `fpucost.py` with the
    68882's clocks and the long multiplies' doubled for 16 MHz.

    | ms a frame | 68882 | soft float |
    | --- | --- | --- |
    | `demo1` | 834 | 2,330 |
    | `play` | 511 | 1,323 |
    | `play` with the Quake Accelerator | 80 | 276 |
  - **Where the time went:** two thirds of the soft float's frame was
    GCC's float routines. A third of the frame was doubles, nearly all of
    them libm's `sin` and `cos` (`AngleVectors`, `CalcGunAngle`,
    `V_CalcRefdef`). Another third was floats: the hull tests,
    `SV_AddToFatPVS`, `BoxOnPlaneSide`, and 110,000 compares in 100
    frames, each a call.
  - **What might win it back:** a table of sines (the angles are already
    1/65536 of a turn when sent); the hull test's assembly, with its
    slanted planes in soft float; and compares by `Q_FORDER`. A guess,
    untried: `play` with the accelerator at 130 to 150 ms.
  - **Until then:** a Falcon without one gets a message and stops, as an
    ST does (`start_tt.S`, in Build above).

## Memory

A level takes 2.4 to 4.2 MB of the hunk's low end (E1M7 the least, E1M4
the most), about 0.43 MB of its high end (the surface cache among it), and
1 to 2 MB of the cache for sounds and models (`tests/mem.txt`, `ttmem`).
With 4 MB of TT-RAM only about 2.8 MB is free, against the 5.3 MB minimum,
and 1.8 MB of ST-RAM, 1.5 MB once the screens are made: 4.2 MB in both.
All but E1M7 and E1M8 take 4.3 to 4.6 MB of the hunk before any sound or
model. Of E1M4's 2.6 MB of world, the vertices are 632 KB (76 bytes each,
for the projection kept a frame), the faces 465 KB, the textures 440 KB
and the light 205 KB; the edicts are 535 KB and the QuakeC 413 KB. Doing
without the textures' largest mips would save 0.3 to 0.4 MB, which still
leaves too little for the cache.
id's Quake read a map whole into the hunk's temporary space before it
unpacked it (1.4 MB for `start`); TTQuake reads it a lump at a time
(`Mod_ReadLump`). An alias model, too, was read whole there (192 KB for
the player) while it was made at the low end; it is read as it is parsed
now (`Mod_ReadNext`), its frames, texture coordinates and triangles
straight to where they are kept, and the models it makes are the same
byte for byte. With 8 MB, the most the hunk then holds in a level is
3.4 to 4.5 MB (`ttmem`'s "the most held"), under id's 5.3 MB minimum,
which stands.
With less, and the Quake Accelerator, TTQuake runs lean (`tt_lean`): the
TT keeps only what the game needs, and 2 MB of ST-RAM and 4 MB of TT-RAM
play every level. The hunk is then 2936K of TT-RAM and the cache has
1391K of ST-RAM besides (`Cache_Arena`, `zone.c`). Besides the hunk,
TTQuake takes 1128K of TT-RAM lean (its program, lean's stack and
`LIB_NEEDS`), so lean needs 3560K of TT-RAM free. Hatari has 4065K free;
Neil's TT, with its AUTO folder and desk accessories, 3593K (3536K in
`RUN01`, with `RUNTESTS.TOS` in TT-RAM), and 1766K of ST-RAM. A level
takes 1.5 to 1.9 MB of the hunk's low end, and the most the hunk holds
is while it loads a model that the cache let go, so it depends on the
levels before: 2.22 MB in `tests/mem.txt` (E1M3), and 2.24 MB (E1M4)
with the smaller hunk the 224 KB stack left. Until the cartridge made the packs itself,
the TT made them, at the hunk's top, and that was the most: 2.45 MB;
then each model read whole, 2.35 MB. `LEAN_HUNK` (`sys_tt.c`) is 2432K,
136 KB over the most held, as 2.5 MB was 159 KB over 2.35 MB, and
`LEAN_TOTAL` 1 MB more for the cache, 3456K: nothing more, as a TT's
desk accessories and AUTO folder programs take some of the 2+4 MB. Short
of either, TTQuake says how many K more it needs, and of which RAM. Look
at "the most held" after a change to what a level loads.
MiNTLib set up its time zone, 72 KB of TT-RAM, the most it took, the
first time it turned a file's date into a time: in an `fstat`, as when
TTQuake first created a file, or wrote to TOS's console, a text stream to
MiNTLib. When a pak was copied to the cartridge's card, before the hunk
was planned, that took 88 KB from the hunk. TTQuake has no use for the
local time: `sys_tt.c` has its own `mktime`, `tzset`, `timezone` and
`tzname`, in UTC, so MiNTLib's `localtime.o` isn't linked, and `stdout`
is binary (`main`). MiNTLib then takes nothing once the hunk is made, and
`LIB_NEEDS` fell from 96K to 24K. To see what MiNTLib takes, trace GEMDOS
(Hatari's `--trace gemdos`) for its `Malloc`s; the link map's cross
reference (`-Wl,-Map=FILE,--cref`) shows what pulls in a library's object.
Before lean, a build that kept a second hunk in ST-RAM and left out the
textures' largest mips still couldn't load `start` with 2 and 4 MB: what
drawing needs had to go. The cartridge makes a level's pack from the
paks, lean or not, so it is the same either way.
Drawing takes 165 KB more of the hunk's low end since `r_ent_tt.c`
(December 2026): the kept world 47 KB, the gun's pictures 96 KB, the
particles' places and the models' checks the rest. It comes from the hunk
when TTQuake isn't lean, never from the BSS, which lean pays for too.
`d_flat` (January 2027) added 4 bytes a face for its average light, and 68
bytes after each texture's pixels for its flat colours: 18 to 30 KB of a
level's most held, and nothing lean, which loads neither faces nor pixels.
With 8 MB (`TTRAM=8`) the hunk is 6.6 MB, and `tests/mem.txt` loads every
level, the cache filling what each leaves of the hunk and of ST-RAM, with
68 KB to 1.3 MB free in all: what the cache leaves, which depends on what
it kept from the levels before.
With 16 MB the surface cache is 1 MB, not 256 KB (`vid_tt.c`), the hunk
is 14.6 MB, and `tests/mem.txt` loads every level with 4.8 to 7.2 MB of
the hunk free, and ST-RAM's cache unused: the cache keeps every level's
sounds and models.
The game's stack is 224 KB (`GAME_STACK`, `tt.h`), as id's renderer
keeps its largest arrays on it: the edges and surfaces, and the spans or
a brush model's clipped edges. Until December 2026 it was 192 KB, with
id's warp buffer on it too (63 KB, which TTQuake never used, as it
doesn't warp the view), and every frame `R_ScanEdges`' spans ran over the
end of the BSS, the loudest rows of `snd_scaletable` among it, unseen
until `tt_falcon` landed there. `ttmem` gives the most of the stack used
so far, 177 KB in `tests/mem.txt`, and the game stops with an error if a
frame reaches its last KB (`check_stack`). Look at `ttmem` after adding
to a function's locals on the renderer's path.
Lean, the stack is 80 KB (`LEAN_STACK`, `tt.h`), which `main` chooses
before it plans the hunk (`plan_memory`), so the hunk has the rest. Lean
used 137 KB of it, nearly all of it PAK0's directory, 128 KB on the stack
at once (`COM_LoadPackFile`, which reads it 64 files at a time now). The
deepest now is a level's load, under id's 32 KB arrays in
`Host_Loadgame_f` and `CL_ParseServerInfo`: 53 KB in `tests/mem.txt`
and in `save`. Hatari's GEMDOS drive runs none of a hard disk driver's
code on the stack, and the interrupts come on top, hence the rest.
`m68k-atari-mintelf-gcc -fstack-usage` (`make clean`, then
`make OPTFLAGS=-fstack-usage`) gives each function's frame in
`build/*.su`.

## Xpad (gamepads)

Anything that reads Xpad: read `lib/xpad/.claude/skills/xpad/SKILL.md`
first.

- `lib/xpad` is the atarist-xpad submodule, pinned to a release tag
  (v1.1.12), and nothing in it is changed here; only its consumer half
  (`xpad.c`) is built. The README carries the licence line, linking to the
  licence at that tag: keep the tag in step when the submodule moves.
  `build.sh` and the workflows check it out.
- `src/in_pad_tt.c`: `IN_PadFind` in `main`, in user mode before `Super`
  (`xpad_find` uses Supexec; `-noxpad` skips it). The buttons press
  Quake's keys through `Key_Event`; the menus' keys by `key_dest`,
  `M_Asking` (the quit menu) and `key_count` below 0
  (`SCR_ModalMessage`). The IKBD's joystick packets go through
  `IN_PadJoystick`, in order with the keys.
- At three frames a second a quick press comes and goes between frames:
  `IN_Accumulate`, from `S_ExtraUpdate`, keeps what it reads, and
  `IN_PadFrame` presses and lets go of a button seen down there and up
  now. A 100 ms tap came through in Hatari.
- Testing: a throwaway provider in `tmp/`, never committed, run from the
  `AUTO` folder of the run's drive (a copy of `test_hatari.sh` that copies
  it there). It publishes one analogue pad, prints the address of a `go`
  word (in the run's `log`, through `--conout`), and plays a script of
  buttons and sticks from `etv_timer` once the host writes 1 there
  (`hatari-debug w l ADDR 1` through the FIFO). The test's `.cfg` binds
  the keys to `+` aliases that `echo`, and `/` to `edict 1` for the
  player's `origin` and `v_angle`. Start the script well after the level's
  name is in the log: while the level loads the console is forced down,
  and `/` and Space go to it.

## The SidecarT: lessons

- **Build both and test with `MDFW`.** `make -C sidecart build` for the
  RP2040 (it fails the link when RAM runs short) and
  `emu/emumd/tools/mdfw build` (in `sidecart`) for EmuMD, then the tests
  with `MDFW=`, or `make emutest TEST=...`, which builds TTQuake and the
  EmuMD firmware first (`docs/testing.md`). EmuMD runs the firmware's poll on its
  emulator thread, every 256 reads of ROM4, so there are no races; its
  RP2040 takes no time to draw and its flash none to write. It shows that
  the pictures are right, never how fast they come. Its build is for the
  host: the `section` attributes don't exist there, so `R_HOLE_A`,
  `R_HOLE_B` and `R_SCRATCH_X` are empty under `MDFW_VERSION`.
- **What helped the TT's own drawing, here** (December 2026,
  v0.9.0-beta.6, "The TT drawing the view" above):
  - **Only the rows that changed** are copied while the view stays where it
    is: the firmware's row sums (`MD_SUMS_*`, `MD_CAP_ROWSUMS`), read by
    `SC_RowSums` only when a frame's view record is the last one's, so a
    moving view costs nothing. Standing still in E1M1 (`tests/still.txt`)
    went from 48.1 ms a frame to 29.4 in EmuMD, by `fpucost.py`: the
    RP2040 then sets the rate, 29 ms in `play`. The sums are taken in
    `md_video_c2p`, two adds a long, as the last frame isn't there to
    compare with: the frame buffer is the z buffer, and the chunky view is
    drawn over. 32 bits, as one row in 65,536 would be wrong with 16.
  - **Models behind walls** (`R_AliasHidden`): a third of the models drawn
    in `demo1`. All 970 views of `demo1` came out byte for byte as before.
    What it saves the RP2040 is only known once a TT has run it.
  - Not here: the gun's pictures (96 KB) and the kept world (45 KB) have
    no RAM to go in, and half the rows would only save the TT's wait, 13 ms
    of 82 in `demo1` and 3 of 71 in `play`, for half the detail.
  - An older firmware has no `MD_CAP_ROWSUMS`, and the TT copies all of
    each frame from it, as before.
- **Comparing two firmwares' views**: `MDOPT=view=DIR` writes each view,
  and `host_framerate` must be set in a timedemo too: the view's kick from
  damage fades by real time, so two runs' views differed in 24 frames.
- **The RP2040's RAM is full.** The linker requires 11 KB of heap at boot
  (`memmap_rp.ld`: the settings take it, and without it the firmware goes
  back to Booster each start), and 112 bytes are spare. Tables the TT
  never reads go in the window's holes (`CART_HOLE_A`, `CART_HOLE_B`,
  both nearly full) and in the 2 KB of SCRATCH_X below core 1's stack.
  More edges or surfaces must come from somewhere else in that list.
  The ROM3 ring (`commRing`) has RAM's last 4 KB to itself: its DMA wraps
  at 4 KB, so it must start on a 4 KB boundary, and in `.bss` it pushed
  `.bss` up to the next one, wasting 3.6 KB once `.data` passed
  0x20002000. FatFs's SDIO driver is linked but never runs (the card is
  on SPI), so its interrupt handler is kept in flash, not RAM.
- **The arena.** The renderer's largest buffers (`MD_ARENA`, gathered by
  `memmap_rp.ld`) are one block of at least 144 KB (`MD_ARENA_MIN`, which
  the link checks), and `md_build.c` makes a level's pack in it while no
  frame is drawn, with the window's frame and chunky view after LEVEL's
  request. What doesn't fit goes to a file on the card
  (`/quake/cache/MAKING.TMP`): each face's corners and its record.
- **Core 0's stack is 4 KB.** E1M3's BSP is 86 deep, so the world's walk
  and the brush models' clipping keep stacks of their own
  (`R_WalkWorld`, `R_ClipBPoly`): don't put recursion back.
- **The cartridge makes the packs** (`md_build.c`), from its copy of
  `PAK0.PAK`, as `sc_pack_tt.c` made them on the TT until December 2026.
  The first pass reads and checks the level's files and adds up what each
  part of the pack takes, the tiers (light in 4 bits, mip 1 dropped,
  quarter skins) are fitted from those sums, and the second pass writes
  the pack into flash. The vertices, the faces' extents and the models'
  sizes are worked in doubles and rounded once to a float, as the 68882
  did. Its packs for every level of `tests/mem.txt` were the TT's byte
  for byte, but for the header's version, id, check, sum and drops: after
  a change to it, compare them again (`MDOPT=pack=DIR`). Every record is
  read at its offsets by hand: check them against `bspfile.h` and
  `modelgen.h` (a face's were 4 bytes out, which failed every level).
- **The card's cache.** A pack made goes to `/quake/cache/<id>.PAK`, and
  a level whose id and check match one there is loaded from it. The id
  hashes the firmware's version, the paks' sizes and directories, and the
  request; `STAMP.TXT` holds the same hash without the request, and
  another empties the folder, so a new firmware, or a pak copied, clears
  the packs that can't be used. `scinfo`'s result says `made`, `from SD
  card` or `in flash already`.
- **The paks' copy** (`SC_Start`, in `main`): in user mode, before the
  hunk is planned, through 16 KB of GEMDOS memory; each 2 KB command goes
  through `Supexec`, as do HELLO and the waits. The TT stays at most
  `MD_COPY_AHEAD` chunks ahead of what the card has written, so the
  command queue never fills, and a retried chunk (a new token, so the
  firmware runs it again) is let pass. HELLO again after each pak resets
  the copy's state for the next.
- **The box while the pack is made** (`SC_PackBox`, `VID_TT_Box`): about
  20 s in Hatari with nothing else moving, when the TT made the pack,
  which looked like a hang. Redrawn ten times a second it added 2 s to
  the pack; twice a second, and then only its step and its bar, about
  0.1 s. `SC_NewMap` shows the step and bar the firmware publishes
  (`MD_ST_PACK_STEP`, `MD_ST_PACK_BAR`), and gives up after a minute with
  neither moving.
- **Skins at half size**: a texel of an alias model's skin, taken at
  half size, can be the colour of the unused area around the skin's
  pieces, where id's own drawing at full size takes the piece's. It
  showed as blue pixels on the gun. `make_skin` (`md_build.c`) takes, for
  each texel, the first of its block that isn't the skin's commonest
  colour, or failing that, a neighbour's.
- **The cartridge isn't reset with the TT.** It runs from power on, so
  what it keeps carries on from one run of TTQuake to the next. Its
  particles' random numbers did: in Neil's second run on his TT, a shot's
  particles were where the run before had left them, not EmuMD's, which
  starts afresh with Hatari. They now start afresh with each level
  (`R_ClearParticles`), as the TT's game's do.
- **Versions**: `sidecart/version.txt`; `tools/bump_version.sh` copies it
  to the firmware's other files and to `mdfw.ini`. A new firmware for
  Neil's hardware gets a new pre-release number.

## On the real TT

TTQuake first ran on Neil's TT on 9 December 2026, through
`RUNTESTS.TOS` (`tmp/RUN01`, not kept in Git): TOS 3.06, 2 MB of ST-RAM
and 4 MB of TT-RAM, lean, with the Quake Accelerator v0.9.0-beta.3.
Every test with the accelerator ran and quit, and has in each run since.

| Frames a second | `RUN01` | `RUN04` |
| --- | --- | --- |
| `play` (`ttbench 100`) | 13.74 | 14.26 |
| `demo1` | 11.4 | 12.0 |
| `shots` (with its pauses for the shots) | 9.5 | 10.0 |

- `RUN04` (10 December, `tmp/RUN04`) ran v0.9.0-beta.5, and the build
  that converts only the groups the 2D drew in and the status bar's that
  changed, and keeps the cvars of the last names asked for (The 68030:
  lessons). Against `RUN03`:
  - `demo1` took 80.9 s, against 85.3: 4.5 ms a frame less. With
    `con_notifytime 0`, 79.0 s against 81.6: 2.7 ms a frame, nearly all
    of it the status bar's, as a timedemo runs no QuakeC.
  - `play` took 7.0 s, against 7.3: 2.7 ms a frame less.
  - Its shots were `RUN03`'s byte for byte, but for the blinking cursors
    of the console and the menus.
  - The most held in each level rose by the status bar's copy, 15 KB:
    E1M4's, the most, was 2,351,056 bytes, as in Hatari.
- The cartridge took 0.0 s for a level whose pack was in flash already.
  In `RUN01` and `RUN02` the packs came from the card, made in an earlier
  run, in 13.8 to 14.8 s (E1M7's, 594 KB, in 8.9 s): 15 ms a KB. The
  firmware of the third run (`tmp/RUN03`, v0.9.0-beta.4) was new, so it
  made them afresh, in 18.3 to 19.5 s (E1M7's in 11.3 s): a pack from
  the card took three quarters of the time of making one. Both write the
  flash, and its erase was a 4 KB sector at a time: the pack starts 32 KB
  into one of the flash's 64 KB blocks, and `md_pack_begin` lined its
  blocks up with the pack's offsets, not the flash's. v0.9.0-beta.5
  erases the flash's blocks: in `RUN04` it made the packs in 11.9 to
  13.1 s (E1M7's in 7.7 s), two thirds of the time, and loaded them from
  the card in 7.6 to 8.3 s (E1M7's in 5.3 s), 8 ms a KB, a little over
  half the time.
- Its pictures were EmuMD's: of the 23 shots of `save`, `levels`, `shots`
  and `menus`, four differed in one pixel of the view, a dark colour one
  step out, and two in the menu's blinking cursor. With v0.9.0-beta.4 a
  shot's particles were EmuMD's too, which in `RUN02` they hadn't been
  (The SidecarT: lessons).
- `sc_stats 1` (`RUN03`) gave the RP2040's time to draw a frame, and how
  long the TT waited for it, each over 100 frames:
  - In `play` the RP2040 took 29 ms a frame, and the TT waited 2.7 ms of
    its 73: in the game the TT sets the rate.
  - In `demo1` the RP2040 took 38 to 58 ms a frame, 46 on average, and
    the TT waited 13 ms of its 84: in busy scenes the RP2040 counts too.
  - The RP2040 draws a frame from when `VID_Update` sends it until the
    next `VID_Update` waits for it, while the TT runs the next frame. So
    time saved between the two, the game's among it, counts only as far
    as the TT takes longer than the RP2040; time saved in `VID_Update`'s
    own work, the copy and the 2D put over the view, counts every frame.
  - The counts and overflows were EmuMD's: more than 320 particles in
    `demo1`'s explosions, and one frame over the 1216 edges.
  - In `RUN04` the RP2040 took as long, and the TT waited as long: 3.1 ms
    of its 71 in `play`, 13 ms of its 82 in `demo1`. What the TT saved in
    `VID_Update` it saved every frame.
- With `con_notifytime 0`, as the `sc_stats` runs had it, `demo1` took
  81.6 s, against 85.3 s: the messages over the view cost at least 3.8 ms
  a frame (The 68030: lessons, "The 2D over the view"). In `RUN04`, 79.0 s
  against 80.9: 2.0 ms.
- 3593K of TT-RAM was free to TTQuake, and 1766K of ST-RAM (Memory,
  above).
- TTQuake's basepage was 4 bytes into a cache line, not 14, and in a
  second run (`tmp/RUN02`) 12 ("Where code lands moves its time"). The
  times were the same in both: `play` 7.3 s and `demo1` 85.3 s. In
  `RUN03` the runner put it 12 bytes in, as it aims to, and the times
  were the same again.
- Not yet run there: TTQuake drawing the view itself, which needs more
  TT-RAM than 4 MB, and a Falcon.
