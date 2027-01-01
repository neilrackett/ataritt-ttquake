# How TTQuake works

TTQuake is id Software's WinQuake source code, the software renderer and
all, with drivers of its own for the TT, and the parts that take most of
the 68030's time rewritten for it. The changes to id's files are inside
`#ifdef TTQUAKE`, apart from a few that GCC 13 needed, so id's code is
still there to compare.

## The TT's limits

Quake was written for a Pentium, whose floating point unit multiplies in a
few clocks. The TT's 68882 takes tens of clocks for each operation, and
the 68030's own 32-bit multiply and divide take about 44 and 90. The
68030's caches hold 256 bytes of code and 256 of data. So most of what is
rewritten does one or more of these:

- works in integers instead of floats, with 16-bit multiplies where they
  are enough;
- does a piece of work once a frame, or once a level, instead of each time
  it is needed, and keeps the result;
- keeps a loop short enough to stay in the 256-byte cache, in assembly
  where GCC's code was too long or kept its variables in memory.

## Files

| File | What it is |
| --- | --- |
| `src/*.c`, `src/*.h` | id's WinQuake, with the TT's changes in `#ifdef TTQUAKE` |
| `src/sys_tt.c` | files, time, memory, the command line and the main loop, on TOS |
| `src/vid_tt.c` | the screen: TT low or a Falcon's 320x240, the canvas and the 3D view |
| `src/in_tt.c` | the keyboard, mouse and joystick, from the IKBD |
| `src/in_pad_tt.c` | the joystick, and gamepads through Xpad |
| `src/snd_tt.c` | DMA sound, and a Falcon's crossbar |
| `src/c2p_tt.S` | chunky to planar conversion |
| `src/d_polyse_tt.S` | the models' triangles: their left edges and spans |
| `src/d_scan_tt.S` | the world's textured spans and the z buffer |
| `src/r_draw_tt.S` | the edges of a face wholly inside the view |
| `src/r_edge_tt.S` | spans from the edges that cross each scan line |
| `src/r_surf_tt.S` | the surface cache's blocks: textures with their light |
| `src/snd_mix_tt.S` | the sound mixer's inner loops |
| `src/world_tt.S` | a clip hull's contents at a point, for the game's physics |
| `src/r_ent_tt.c` | what the TT can leave out when it draws the view: half the world's rows, the world while the view is still, models behind walls, the gun's drawing |
| `src/tt.h` | what the TT's drivers share |
| `src/nr_logo.c`, `src/nr_logo.h` | the nr_ logo that types itself in as it starts: the same two files as in other games, under the LGPL, so nothing of TTQuake's goes in them |
| `src/start_tt.S` | the machine, checked before anything else runs, in place of MiNTLib's check: on an ST, or a Falcon without an FPU, a message that stays until a key |
| `src/sc_tt.c` | a SidecarT drawing the 3D view: finding it and copying the paks to it, each level, each frame's records, the copy |
| `src/sc_pack_tt.c` | what a level's pack for the SidecarT holds, and where its files are |
| `src/sc_cart_tt.S` | the SidecarT's commands, and copying its view to the screen |
| `sidecart/` | the SidecarT's firmware (its [README](../sidecart/README.md)) |
| `lib/xpad/` | [Xpad](https://github.com/neilrackett/atarist-xpad), a submodule: `xpad.c` finds and reads a gamepad provider's block |

## The screen

TTQuake sets its mode as soon as it has its memory, before Quake's own
start-up (`VID_TT_LogoStart`, from `game_main`), so that all of the
loading is under the nr_ logo, for three seconds at least. A pak being
copied to a SidecarT, or too little memory, is said on TOS's screen
before that, and an error while loading after the logo is taken down.
With `-text` the mode is set once Quake has loaded, and what it prints
goes to TOS's screen until then.

TT low is 320x480 in 256 colours, in eight interleaved planes. Quake draws
into chunky buffers in TT-RAM, one byte a pixel, and each frame is
converted into planes on one of two screens in ST-RAM, which then swap.

- The canvas is 320x240: the status bar, menus, console and messages. Each
  of its rows is two lines of the screen (`c2p_full2`).
- The 3D view is at most 160x120. Each of its pixels is two screen pixels
  across and four lines down (`c2p_half4`), square as the canvas's are.
  Drawing a quarter of the pixels is the largest saving there is.
- Where the 2D draws over the view, such as a message or the console,
  each group of 16 pixels it drew in is put together at full width and
  converted again with `c2p_full2`, over the view's.
  Outside the view, the canvas's rows are converted only when something
  has drawn on them. id's code draws the whole status bar again when a
  number on it changes, so its rows are kept as they were converted, and
  only the groups of 16 pixels that changed are converted again.
- While the player stands still, most of the view's rows are the ones the
  page has already. Each row has a sum of its pixels, and only the rows
  whose sums differ from the page's are converted, or copied from a
  SidecarT, which makes the sums as it converts the frame (`put_view`). A
  row the 2D drew over counts as different.
- With `vid_scanlines 1`, each canvas row goes to the first of its two
  lines only (`c2p_full1`, `c2p_half2`), and the second, made black once,
  stays so: half the writes to ST-RAM, which the CPU reaches more slowly
  than TT-RAM.

### On a Falcon

The same program runs on a Falcon030 with an FPU (`sys_tt.c` reads the
`_VDO` cookie; `start_tt.S` stops a machine without an FPU, with a message). Its screen is the Videl's 320x240 in 256
colours, one line a row, which a VGA monitor doubles to 480 lines as TT
low's are. On an RGB monitor or a TV, TOS's mode has 200 lines, and
`vid_tt.c` opens the window to 240 by moving where the picture starts and
ends, as STDL does. The canvas and the view go through the same
conversion, written once for a line 640 bytes on (`c2p_full2`,
`c2p_half4`) and once for 320 (`c2p_falcon_full`, `c2p_falcon_half`), and
`vid_scanlines` does nothing. The palette is the Falcon's, 6 bits a colour;
`ttshot` writes it as a TT's, and each row twice, so that its pictures
compare with a TT's.

The Falcon plays the same DMA sound as the TT, once `snd_tt.c` has
connected the DMA to the DAC in its crossbar, as STDL and the ROTT
Accelerator do. TTQuake puts back what the crossbar was when it quits.

## The world

Quake's renderer draws the world by edges and spans: each visible face's
edges are projected and clipped, sorted into scan lines, and each scan
line's spans of the nearest surface drawn from the surface cache, which
holds each face's texture with its light. TTQuake keeps all of that, and
changes how each step is done.

- **Vertices** (`r_draw.c`): each vertex is transformed and projected once
  a frame, not once for each edge it ends, and in integers. Its position
  is kept in eighths of a unit, the view's rows in 1.12, and u, v and 1/z
  are a 64/32 divide each. A vertex remembers which way it lies of each
  side of the view, so an edge is clipped only when it needs to be.
- **The BSP tree** (`r_bsp.c`): which side of a node's plane the eye is
  on, and whether a node's box is inside the view, are worked out in
  integers.
- **Faces off screen** (`r_bsp.c`, `model.c`): a node's box takes in all
  that is under it, so half the faces of the nodes in view were wholly
  outside it, and their edges were projected and clipped for nothing.
  Each face now has a box of its own, made as the level loads, and is
  checked against the view as a node is. A face wholly inside one side of
  the view isn't clipped against that side.
- **Edges** (`r_draw_tt.S`): most of the faces drawn lie wholly inside
  the view, so none of their edges needs clipping: two edges in three in
  E1M1. Such a face's edges are made in assembly, in one loop with what it
  needs in registers, where the C went through three functions for each
  edge. A face that needs clipping, and a brush model's, take the C.
- **Planes** (`r_draw.c`, `d_edge.c`): many of the faces the edges are
  made for are behind others, and never drawn. So a
  face's 1/z gradients are worked out only when it is drawn, once a frame
  for each plane, and shared by its faces. Likewise a texture's axes in
  view space, and its coordinates across the screen, once a frame for each
  texinfo; a face adds only its own offset and mip level to them
  (`d_scan.c`).
- **Spans** (`r_edge_tt.S`): the step that turns each scan line's edges
  into spans keeps everything in registers.
- **Texturing** (`d_scan_tt.S`): a span is perspective correct every 16
  pixels (id's C did every 8), with a 64-bit divide for each of s and t,
  and steps between without a multiply. The z buffer is written two
  pixels at a time. On a floor or a ceiling, with the view not rolled,
  1/z is the same all along a scan line, so s and t are straight lines
  across it: a span takes one step from its first pixel to its last, two
  divides in all, and its z buffer is a fill.
- **Without perspective** (`d_scan.c`, `d_scan_tt.S`): where 1/z hardly
  changes over a surface, s and t are nearly straight lines across all of
  it, not just along a row. `D_AffineSpans` takes the box of a surface's
  spans and 1/z at its corners, which bound how far a texel would be from
  its place at the box's edge if s and t were straight lines from its
  centre. Within `d_affine` pixels (1.5 by default), the surface's spans
  are drawn with one pair of steps for all of it (`tt_affinespans`): no
  divide, and a span's set-up is four multiplies. Where t doesn't change
  along a row, as on most walls, a pixel is three instructions. About
  three surfaces in four are drawn this way in E1M1, the small and the
  distant ones; the large ones near the player keep their perspective.
- **Flat surfaces** (`d_edge.c`, `r_ent_tt.c`): with `d_flat`, a surface at
  a mip level far enough is one colour: no surface cache, no steps, and a
  span is a fill (`tt_flatspans`). The colour is the texture's smallest
  mip, averaged as the colormap shows it in the surface's light, and the
  light is the average of the face's lightmap, kept for each of its styles
  when the level loads (`Mod_LoadFaces`). It is drawn as two of the
  palette's colours on alternate pixels, either side of the average, as
  the palette has few dark colours; both are chosen as the screen shows
  them, as a TT's palette keeps 4 bits of each of red, green and blue. A
  texture's colours are made the first time each of 32 lights is needed,
  and kept after its pixels. A surface an explosion lights takes the
  average of the lightmap made for it.
- **The surface cache** (`r_surf_tt.S`, `r_light.c`): the blocks of a
  surface are lit in assembly. Dynamic lights are added in integers.
- **Muzzle flashes** (`cl_main.c`, `r_light.c`): a weapon's flash lasts a
  tenth of a second, a frame or two on the TT, and each surface it reached
  was made again twice, to light it and to take the light off. In demo1
  that was a third of the surfaces made. The flash's light is marked as one
  (`dlight_t`'s `flash`) and lights models only, unless `r_muzzlelight`
  is 1.
- **Light styles** (`r_light.c`): a light that flickers or pulses changes
  its style's brightness up to ten times a second, and each surface it
  lights is made again each time. In E1M1 that was most of the surfaces
  made. With `r_flatlightstyles 1`, the default, each style stays at the
  average of its pattern, so a switched light still goes on and off.
- **The light on models** (`r_light.c`): the light at the point a model
  stands on is found by a walk down the BSP tree to the lightmap sample
  below it. For the last 64 points, where that walk ended is kept, and the
  light is read from there again with the light styles as they are. The
  walk goes straight down, so only its height changes: a plane of x or y
  never splits it, and which side of one it is on comes from the floats'
  bits, with no 68882 instruction.

- **Half the rows** (`r_ent_tt.c`): most of what the world costs is by the
  row: each span's set-up and divides, and the edges' order. With
  `r_halfrows 1` (0 is the default) the world is drawn on every other row
  while the view moves, and each row is copied to the one below it, with
  its 1/z.
  The models, the gun, the particles and the 2D are drawn on every row,
  over it.
- **The world while the view is still** (`r_ent_tt.c`): the first frame in
  which the view, the doors and lifts in it and the lights are what they
  were in the last, the world is drawn on every row and kept, with its 1/z.
  After that it is put back, and only the models, the gun and the particles
  are drawn, until something changes. With water, the sky or a texture that
  moves in view, it is drawn again after three tenths of a second.
- **The z buffer** (`r_ent_tt.c`): only the models, sprites and particles
  read it, so the models' and the particles' places in the view are worked
  out before the world's spans are drawn, and 1/z is written only on the
  rows they cover.

## Doors, lifts and other brush models

Most brush models (doors, lifts, ammo boxes) never turn. For those, the
view and the frustum's normals stay as they are, and only the frustum's
distances are worked out again. A brush model's faces are clipped against
the world's BSP tree in integers, each node's plane once for each model.

## Monsters and other models

The models, from the player's weapon to the monsters, are transformed in
fixed point (`r_alias.c`), clipped to the view in integers (`r_aclip.c`),
and their triangles' gradients worked out in integers (`d_polyse.c`). A
model's bounding box is checked against the view in fixed point too, and
the transform made for it is kept for drawing the model. Only a triangle
that crosses the plane just in front of the eye, as the weapon's nearest
do, goes through id's float clipper. A triangle's left edge and its spans
are drawn in assembly (`d_polyse_tt.S`), with the steps in registers, to
the same pixels as id's C.

The server sends every monster and item the player might see from where they
stand, and in demo1 a third of those in view are behind a wall. A model
whose box is behind the world at every pixel it covers isn't drawn
(`r_ent_tt.c`; on a SidecarT, `R_AliasHidden`).

The gun is nearly always the same picture, as it moves with the view: only
the walk's bob and a shot's kick change its place. With `r_guncache 1`, the
default, its pixels are kept each time it is drawn, up to 24 pictures of
it, and put back while its place is within a fraction of a unit of a
picture's. It is drawn last, over everything. Its light comes from above
the player, not from the level's east as id's does, so turning doesn't
change it, and a picture is darkened to the light where the player stands
as it is put back (`r_ent_tt.c`).

## Particles

Explosions, blood, sparks and trails make particles by the hundred, and
each is drawn on its own. `r_particles` makes one in that many: one in two
by default. A particle moves and is drawn in fixed point (`r_part.c`,
`d_part.c`): the effects still make it in floats, and the first time it is
drawn its position, speed, colour and ramp are converted once, into the
same room as the floats.

## The game

The game itself runs as id wrote it: QuakeC for the monsters and items,
and Quake's physics, and in play it is a good part of each frame. The
physics and the monsters' moves ask the BSP trees which side of a plane a
point is on thousands of times a frame, some 45 nodes down the clip hulls
each time. Most planes are axial, and for those the answer comes from the
floats' bits, which order as the floats do once a negative one's are
turned about (`Q_FORDER` in `mathlib.h`), with no 68882 instruction. That
is so in a hull's contents at a point (`world_tt.S`), the traces through
the hulls (`world.c`), finding the leaf a point is in (`model.c`) and
linking an entity into the leaves it touches.

A slanted plane, in a hull's contents at a point, is tried in integers
first. Each plane is kept in shorts as well as floats (`model.c`), and the
point is turned into eighths of a unit. Where that puts the point more than
a unit from the plane, more than the rounding can, the side is sure.
Nearer, the 68882 decides as in id's C, so the answer is always id's.

Many of QuakeC's fields are floats that hold whole numbers, such as an
entity's `movetype` and `solid`, and the physics compares them, and the
boxes the entities take up, for every entity, every frame. These compares
are made on the floats' bits (`Q_FGT` and `Q_FIS` in `mathlib.h`), as are
an entity's next think time against the frame's end (`sv_phys.c`), with
the same answers as the 68882's.

Each monster looks for the player each time it thinks, and asks which leaf
it is in to do so. The leaf is kept with the monster until it moves
(`pr_cmds.c`), as most stand still until they wake.

Most of the game's time went on monsters the player couldn't see: those
standing guard looked for the player ten times a second, and those on
patrol walked their paths, each step a trace through the hull and a check
of the floor at its corners. A monster that hasn't found anyone is now held
still while nothing of it is in the leaves the player could see
(`sv_phys.c`), the ones its entities are sent to the client from. From
there it couldn't see the player either: QuakeC looks for the player only
from a leaf the player could see. And none is held for a tenth of a second
after a monster has spotted the player, the time QuakeC's `FindTarget`
gives the others to wake. So a monster standing guard wakes as in id's
Quake, but a patrol held out of sight doesn't walk into the player.
`sv_holdunseen` chooses: 2, the default, holds both; 1 those standing
guard; 0 none.

Below ten frames a second the game moves on by a tenth of a second a
frame, as id's Quake does, and so runs slower than real time.
`host_maxsteps` lets a frame take up to four tenths, run as steps of a
tenth each (`host.c`, as id's `FPS_20` did in twentieths), so that the
game plays as it does at ten frames a second, nearer real time, at the
cost of the game's work again for each step.

With `host_framerate` set, as the benchmarks set it, the random numbers
start afresh with each level (`sv_main.c`), and with each timedemo
(`cl_demo.c`). Until the command line runs, Quake draws a random number
each time round its main loop, and how many times that is depends on how
fast the build starts. Starting afresh, every build plays the same game.

## Sound

Quake's mixer runs as on a PC, into a 16 KB buffer in ST-RAM that the
TT's DMA sound plays in a loop, 8-bit mono at 12517 Hz (`snd_tt.c`). Sounds
are loaded as 8-bit, and resampled from 11025 Hz as they load, in a loop
of their own for 8 bits to 8, as all of PAK0's are (`snd_mem.c`). The mixer's two inner loops are assembly
(`snd_mix_tt.S`). Each frame, whether each sound is out of earshot, as
most of a level's torches are, is found in integers (`snd_dma.c`).

id's mixer kept a tenth of a second ahead of what the DMA plays. At a few
frames a second its updates come further apart than that, and the DMA
would play what was left in the buffer from its last time round. So the
mixer keeps ahead by a quarter more than the longest recent wait between
its updates, and a 32nd of a second (`snd_dma.c`).

On a TT, `main` turns the internal speaker off (the PSG's port A, bit 6),
and `TT_Restore` turns it on again at the end if it was on.

## Memory

The program and Quake's hunk go in the larger of TT-RAM and what the two
screens and the sound buffer leave of ST-RAM: on a TT with TT-RAM, in
TT-RAM. The cache for sounds and models fills what a level leaves of the
hunk, and then the other RAM's largest block (`Cache_Arena`, `zone.c`):
on a TT, about 1.4 MB of its 2 MB of ST-RAM. It gives up the oldest when
it needs room. What `r_ent_tt.c` keeps takes 165 KB of the hunk, and a face's average
light 4 bytes a face. A shareware level takes
5 to 6 MB, with its sounds and models (the `ttmem` command shows what each part takes). With 8 MB of
TT-RAM the hunk is 6.6 MB, and every level loads. With 16 MB the hunk is
14.6 MB, and the cache keeps every level's sounds and models with about
5 MB to spare. id's Quake read a map whole into the hunk before it
unpacked it, 1.4 MB for `start`; TTQuake reads it a lump at a time, and
its textures one at a time (`Mod_LoadBrushModel`, `model.c`). An alias
model is read as it is parsed, its frames straight to where they are
kept, not whole into the hunk first, which was 192 KB for the player
(`Mod_LoadAliasModel`). The files are read through GEMDOS, not MiNTLib's
stdio, whose unbuffered `fread` made 18 GEMDOS calls each time; a read
smaller than 4 KB goes through a buffer, as a model is read about 128
bytes at a time (`sys_tt.c`).

The game runs on a stack of its own, 224 KB (80 KB lean, below), as id's
renderer keeps its largest arrays there; id's buffer for warping the
view under water isn't among them, as TTQuake doesn't warp it. The
surface cache is 256 KB; with 16 MB it is 1 MB, and surfaces are made
again less often. id's code made room for twice the planes a level has,
and used half; TTQuake makes room for those it has (`model.c`).

### Lean, with the Quake Accelerator

To draw, TTQuake needs a hunk of 5.3 MB, as id's Quake does. With less,
or with `-lean`, `main` (`sys_tt.c`) looks for the Quake Accelerator
before anything else, and if it answers, TTQuake runs lean (`tt_lean`,
`tt.h`): the TT keeps only what the game needs, and the cartridge draws.

- A map's vertices, edges, faces, marks and light are left out; its
  planes, texture axes, visibility, leaves, nodes, clip hulls, entities
  and submodels are loaded, and its textures without their pixels
  (`model.c`).
- An alias model is loaded without its skins.
- There is no z buffer or surface cache (`vid_tt.c`), and there are 512
  particles (`r_part.c`).
- The game's stack is 80 KB, not 224 (`LEAN_STACK`, `tt.h`): the TT
  never draws, and the deepest the stack goes is a level's load.
- If the cartridge stops answering, or a level's pack won't go into its
  flash, the game stops with a message: the TT has nothing to draw with.

A level then takes 1.5 to 1.9 MB of the hunk's low end. The most the
hunk holds is while a level loads a model: 2.24 MB at most, for E1M4
(`ttmem`). So lean needs a hunk of 2432K, and 3456K with the cache. With
2 MB of ST-RAM and 4 MB of TT-RAM, the hunk is 2.9 MB of TT-RAM and the
cache has 1.4 MB of ST-RAM besides, and every level loads. With less,
TTQuake says how many K more it needs, and of which RAM, with the
accelerator and without, and stops.

## A SidecarT

With a SidecarTridge Multi-device running the Quake Accelerator, the
cartridge's RP2040 draws the 3D view, and the TT does the rest. The
firmware and how it works are in [sidecart/README.md](../sidecart/README.md).
On the TT:

- `SC_Start` (from `main`, before the game takes the screen) looks for
  the cartridge. If it is there, it finds the paks as
  `COM_AddGameDirectory` will, and HELLO gives the cartridge each one's
  size, directory and the directory's sum. A pak that isn't on its card,
  or differs, is copied there then, 2 KB a command, with the percentage
  on TOS's screen (as the ROTT Accelerator copies its WAD). It runs in
  user mode, as TOS's calls do, and touches the cartridge through
  `Supexec`. `SC_Init` (from `R_Init`) says what it found.
- `SC_NewMap` (from `R_NewMap`) sends the level's request: the models
  the client has loaded, and where each one's file is in the paks
  (`sc_pack_tt.c`, `COM_FilePlace`). The cartridge makes the level's
  pack from its copies, takes it from its card, or has it in its flash
  already (see its [README](../sidecart/README.md#each-level)). As that
  can take a while, with nothing else on the screen moving, a box under
  the loading plaque says which step it is on, and a bar how far it has
  got (`VID_TT_Box`, drawn straight onto the page on screen, twice a
  second).
- `SC_RenderView` takes the place of `R_RenderView`: it makes the frame's
  records, and the TT draws nothing.
- `VID_Update` copies the frame the cartridge drew while the TT ran the
  game, and sends this one's. Rows under the 2D are put together from the
  cartridge's chunky copy of the view.
- The particle effects (`r_part.c`) go to the cartridge as events, and
  its RP2040 makes and moves the particles.

If it stops answering, the TT draws the view from then on. If a level
won't fit in its flash, or one of its files is found outside the paks,
the TT draws that level. Lean, the game stops instead.

## The keyboard, mouse and joystick

TOS's IKBD handler is replaced with one that reads the IKBD's packets
(`in_tt.c`), as it is the only way to see a key let go. It keeps keys and
buttons in a ring and adds up the mouse's moves, and hands them to Quake
each frame.

A gamepad comes through Xpad: a provider publishes its pads' state in a
block that the cookie jar points at, and `in_pad_tt.c` reads it each
frame (`xpad_find` in `main`, before the game goes into supervisor mode,
and `xpad_read`). As TTQuake reads the IKBD itself, a provider's joystick
and mouse injection never reaches it. The pad's buttons press the keys of
Quake's own controls (`Key_Event`), so the player's bindings move them;
in the menus, they press the keys the menus take, `y` and `n` to a
question (`M_Asking`, or `key_count` below 0 for `SCR_ModalMessage`). A
button lets go of the key it pressed, even if the menu opened or closed
meanwhile, and two buttons on one key press it once. In play an analogue
left stick moves and strafes, and the right one turns and looks, in
`IN_Move`; the d-pad bits a provider folds from a pushed left stick are
left out there, so the stick doesn't turn as well. At three frames a
second, a quick press would come and go between two frames, so the pad
is also read at the renderer's extra updates (`S_ExtraUpdate`,
`IN_Accumulate`), and a button seen down there and up at the frame is
pressed and let go. The joystick in port 1 counts as a pad with one
button, south: its packets come in order with the keys.

## A bug of GCC's

GCC 13 compared a float that a function had returned, and that it had
stored with an integer move, by branching on the 68882's condition codes
without testing the float first: the branch went by whatever the 68882
had last tested. Loading a level, it set the planes' `signbits` wrongly,
and they changed with what had run before (`Mod_LoadPlanes`, `model.c`).
`signbits` chooses the corners of a box to test against a slanted plane
(`BoxOnPlaneSide`). Those tests, and the checks of the models' animation
intervals, now test the float's bits. `tools/fpcc.py` looks for the
pattern in a build, and for a branch with no test before it at all, as
GCC also makes after a byte swap of its own.

## Bugs of id's

- `COM_FileBase` (`common.c`) looked back past the start of a name with no
  `/`, such as `progs.dat`, and copied what came before it as well. GCC
  keeps `progs.dat` as the end of a longer message, so the copy ran past
  the end of `COM_LoadFile`'s buffer, over the frame pointer it had saved,
  and loading a saved game crashed. It now stops at the start of the name,
  and copies no more than its callers' 32 bytes.
- `S_ClearBuffer` (`snd_dma.c`) cleared an 8-bit buffer to 0x80, silence
  for a PC's unsigned 8-bit sound. The TT's DMA plays signed bytes, to
  which 0x80 is the lowest level, so the sound stepped to it and back
  around each level's load. It now clears to 0.
