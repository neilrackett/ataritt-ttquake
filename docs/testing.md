# Testing TTQuake

`make test TEST=tests/SCRIPT.txt` builds, then runs
`tools/test_hatari.sh SCRIPT tests/SCRIPT.txt`. That runs `TTQUAKE.TOS`
headless in Hatari as the target TT (see [Building](building.md#make)),
fast-forwarded, with the game data in `tmp/ID1`. The run's folder is
`tmp/runs/SCRIPT` (or `NAME`): Quake's console is logged to
`hd/ID1/QCONSOLE.LOG` there, and every screenshot the script took is a PNG.

```
tools/test_hatari.sh NAME SCRIPT [SECONDS]
```

The run ends when the console says a timedemo's or `ttbench`'s frames a
second, that the game quit, or an error (or `UNTIL`, a pattern for
`grep`); or after SECONDS (600 by default).

- `PRG` names another program to run, to compare two builds.
- `PROF=1` also writes Hatari's profile (see below), and `PROFSTART` and
  `PROFEND` say when it starts and ends.
- `BRK` is a condition for Hatari's debugger, such as `pc = Host_Error` or
  `a6 = $7300a1a8`: the first time it holds, the registers and the top of
  the stack go to the run's `log` (see below).
- `FAST=off` runs in real time, not fast-forwarded.
- `CLOCK`, `TTRAM` and `STRAM` set the CPU's MHz and the RAM, as for
  `make play`; `TOS` names the TOS image, and `DATA` the folder that holds
  `ID1`.
- `MACHINE=falcon` runs it on a Falcon, with `MONITOR` and `FPU`, as for
  `make play`. A Falcon's `shots` compare with a TT's: `ttshot` writes
  its pictures in the same form.
- `MDFW` names a SidecarT's firmware built for EmuMD
  (`sidecart/build/ttquake-accelerator.mdfw`): the run is in EmuMD's
  Hatari, with the firmware drawing the view (below).

## Scripts

A script is TTQuake's command line, one or more words a line, as Quake
takes it: `-condebug` logs the console (`ID1/QCONSOLE.LOG`, and what
TTQuake prints to TOS in `TTQUAKE.LOG`), and `+` runs a console command
once the game is up. Lines starting `#` are comments. A `.cfg` file with
the same name beside the script becomes `ID1/AUTOEXEC.CFG` for the run,
for commands that must come one after another, with `wait` between them.

`-text` leaves out the nr_ logo: TOS's screen stays until TTQuake has
loaded, with what it prints meanwhile, its memory first. Without it only
what a player must read is printed there, before the logo or after an
error, and `TTQUAKE.LOG` has the same either way.

| Script | What it does |
| --- | --- |
| `demo1` | plays demo1 as a timedemo, then quits: its frames a second, and with `PROF=1` the profile to read |
| `play` | plays 100 frames of E1M1 (`ttbench`), walking and turning, with the game's logic and sound; every build plays the same game, frame for frame (`host_framerate`) |
| `still` | the same, but standing still for the 100 frames |
| `fast` | `play`, with the settings that gain the most when the TT draws the view (`fast.cfg`: `r_halfrows 1`, `d_flat 4`, `viewsize 80`; not `vid_scanlines`, which darkens the screen) |
| `shots` | takes four screenshots of demo1, at frames 60, 160, 260 and 400, drawn as id's renderer does: the lights animated, the world on every row, in perspective and textured, and the gun afresh (`r_flatlightstyles 0`, `r_halfrows 0`, `r_guncache 0`, `d_affine 0`, `d_flat 0`) |
| `mem` | loads the start map and each of the episode's levels in turn, and logs what each takes of the memory (`ttmem`) |
| `save` | saves a game in E1M1, goes to the start map, loads the game again and takes a screenshot |
| `menus` | opens each menu over E1M1 and takes a screenshot of it |
| `levels` | takes screenshots of view sizes 120 and 70, the console over the game, E1M2 after `changelevel`, and E1M2 again after `kill` |

## On a TT

`make tttests` makes `dist/TESTS`: `RUNTESTS.TOS`, which runs the tests on
a TT with no one there, the list it runs (`RUN.LST`, from `tests/run.lst`)
and the scripts. Copy the folder beside `TTQUAKE.TOS`, and run
`RUNTESTS.TOS` in it from the desktop.

- It runs each test in `RUN.LST` in turn: a script's name, then any words
  to add to its command line, such as `-nosidecart`. A script's `.cfg`
  becomes `ID1\AUTOEXEC.CFG`, as in Hatari. Each must end the game:
  `quit` at the end of its `.cfg`, `ttbench 100 quit` or
  `timedemo demo1 quit`.
- Before each test it waits five seconds, and Esc stops the run.
- Each test's results go in a folder in `TESTS\RUNnn`, named by its place
  in the list and its name (`01MEM`): `QCONSOLE.LOG`, `TTQUAKE.LOG` (what
  TTQuake printed to TOS, such as its memory) and the `SHOT*.RAW`s.
  `RUN.TXT` there gives the TOS, its cookies, the RAM free before each
  test, and how each ended, with the lines worth reading from its logs.
- The files the tests would change (`ID1`'s `.CFG` and `.SAV` files and
  `QCONSOLE.LOG`, and the `SHOT*.RAW`s and `TTQUAKE.LOG` beside
  `TTQUAKE.TOS`) wait in
  `TESTS\KEEP`, and come back when the tests end or Esc stops them. Each
  test starts without them, from Quake's defaults, as in Hatari.
  `ARGS.TXT` isn't read, as the runner gives TTQuake its command line.
- If a test hangs, reset the TT and run `RUNTESTS.TOS` again: it says that
  test didn't end, keeps its log, and carries on with the next. Once a run
  has ended, the next is `RUNnn` afresh, even if tests have been added to
  `RUN.LST` since.
- With `-condebug`, TTQuake writes what it prints to TOS to `TTQUAKE.LOG`
  as well, beside `TTQUAKE.TOS`, and doesn't wait for a key when it stops
  at the start for want of memory. The runner first redirected TTQuake's
  output to a file (`Fforce`), and on Neil's TT the file came back empty.
- `RUNTESTS.TOS` stays in memory while TTQuake runs, in ST-RAM: TTQuake
  has the TT-RAM it has on its own, and the cache in ST-RAM is 66K
  smaller. In TT-RAM, in the first run on Neil's TT, it left 3536K free,
  10K short of what lean needs, and every test stopped at the start.
- Where TTQuake's code falls in the 68030's 16-byte cache lines moves its
  time: demo1 took 1.8% longer in Hatari with it 2 bytes lower. TOS
  loads a program at the start of the largest free block, and the runner
  keeps the first few bytes of that block while TOS loads TTQuake, so
  that its basepage is 12 bytes into a line. From Hatari's desktop, as
  `tools/test_hatari.sh` runs it, it is 14 bytes in, but Neil's TT
  starts every program on a 4-byte boundary (a resident program whose
  XBRA id is `PALN`), and 12 was the fastest of 0, 4, 8
  and 12 in Hatari. With TTQuake drawing the view, demo1 takes 1.7%
  longer there than at 14; with the cartridge drawing it, the four took
  the same time, and 14 took 1.8% longer. If three tries can't put the
  basepage there, the runner says where it is.

## TTQuake's commands

Beside Quake's own console commands, TTQuake has these for testing:

| Command | What it does |
| --- | --- |
| `ttshot` | saves the screen on show and the palette as `SHOTnn.RAW`, beside the program; the test script turns them into PNGs (`tools/raw2png.py`) |
| `ttbench FRAMES [still] [quit]` | once the console has gone, plays FRAMES frames, walking forward for 20 and turning right for 9, round and round, and logs the frames a second; with `still`, stands still; with `quit`, quits after |
| `timedemo DEMO quit` | Quake's `timedemo`, which then quits |
| `ttmem [all]` | logs the hunk's size, what its low and high ends hold, the most they have held together since the last `ttmem` (the least the hunk could be, as the cache gives way), what the cache holds and what is free, in the hunk and in the other RAM, and the most of the game's stack used so far; with `all`, every block and cache entry |

## Checking the drawing

Before a change to the renderer, keep the shots from a build that is
known to be right, and compare the new build's with them:

- Run `shots` with both builds (`PRG=` for the other one), and compare
  the PNGs side by side, with a third image of where they differ.
- Integer arithmetic in place of id's floats moves a texel here and there
  along edges and in distant textures. That is expected. A difference
  anywhere else, a missing face, a crack between faces, or a model drawn
  wrong, is a bug.
- `shots` animates the lights, and draws the world on every row, in
  perspective and textured, and the gun afresh each frame (`r_halfrows 0`,
  `d_affine 0`, `d_flat 0`, `r_guncache 0`), as id's renderer does, so
  that what it checks is the renderer, whatever the defaults.
- To check a change to `d_affine` or `d_flat`, take the shots with it set
  (a copy of `shots.cfg`) and look at them beside the others. With
  `d_affine 1.5` a few texels in a hundred differ, scattered over the
  small and distant surfaces; stripes, or a texture that slides over a
  large wall, are a bug.
- While the player stands still, the world is kept (`r_keepworld`). To
  check a change to that, take shots standing still with it at 1 and at 0:
  they are the same, but for water, the sky and textures that move.
- Particles differ between builds with different `r_particles`. Between
  any other two builds they are the same: they are scattered with random
  numbers, and those start afresh with each timedemo.

## Profiles

`PROF=1` profiles the run from when the game is up until a timedemo ends.
`PROFSTART` and `PROFEND` name functions to start and end it instead, the
first time each is reached: `PROFSTART=IN_BenchStart PROFEND=Host_Quit_f`
profiles the 100 frames of `play`. It writes:

- `tmp/runs/NAME/profile.txt`, Hatari's profile, which
  `tools/profsum.py` sums for each function, with what it calls;
- the profile by address, in the run's `log`, which these read:
  - `tools/fpucost.py LOG [FRAMES] [TOP]`: each function's cycles a frame,
    with the 68882's instructions and the 68030's 32-bit multiplies and
    divides priced as the real chips take them, as Hatari doesn't;
  - `tools/funcstat.py LOG FRAMES FUNC...`: a function's instructions a
    frame, cycles an instruction, and cache misses.

  Both read the run's `profile.txt` as well as its `log`: Hatari is
  stopped once the profile is saved, and its log can lose the end of the
  profile, most often with several runs at once.

Hatari runs the same way every time, so a profile changes only when the
program does. To time two builds against each other, run the same script
with each, one at a time.

`tools/fpcc.py` lists the branches on the 68882's condition codes with
no FPU instruction before them, after a call or from a function's start,
in `build/*.o`: GCC 13's way of comparing a float in d0 without testing
it (see [How it works](how-it-works.md#a-bug-of-gccs)). It should list
none.

To profile a piece of a function on its own, make it a function of its own
with `__attribute__((noinline))`; otherwise GCC folds it into its caller,
and its cost disappears into the caller's.

## A SidecarT

`make emutest` builds TTQuake and the firmware for EmuMD, and runs a test
with it, in `tmp/runs/sc` and the script's name (`NAME` for another);
`make emu` plays it in a window, as `make play` does. EmuMD's Hatari must
be built first, once (`sidecart/emu/emumd/tools/mdfw hatari`).

```
make emutest TEST=tests/shots.txt
```

By hand, `make -C sidecart emu` builds the firmware, and `MDFW` runs a
test, or `tools/play_hatari.sh`, with it:

```
MDFW=$PWD/sidecart/build/ttquake-accelerator.mdfw tools/test_hatari.sh scshots tests/shots.txt
```

EmuMD's SD card is a folder, `tmp/sd`, or `MDSD`. The first run copies
`PAK0.PAK` there (the run's `log` shows the percentage), and each level's
pack goes in its `quake/cache`: empty the folder, or give a new one, to
test the copy or the making of a pack. `MDOPT=pack=DIR` puts each pack
the firmware makes or loads in `DIR` too, named by its id, and
`MDOPT=nosd=1` runs it without a card.

- Compare its `shots` with a run without it. The view is a frame behind
  the game, so a message or the gun can be a frame apart, and the walls
  have no mip 0, so close up they are blurrier; nothing else should
  differ.
- `+sc_stats 1` on the command line prints, every 100 frames, the most
  edges, surfaces and particles the firmware drew in a frame, and which it
  ran out of (see [its README](../sidecart/README.md#limits)).
- The console says how large each level's pack is, what it gave up to
  fit, and whether the firmware made it, took it from its card, or had it
  in its flash.

EmuMD's RP2040 takes no time to draw, and its flash none to write, so the
frames a second of these runs say nothing about a real SidecarT.

Two tools measured how TTQuake would fare with a SidecarT drawing the 3D
view, before there was one:

- **A build that draws no 3D view.** `make clean` first, then
  `make OPTFLAGS=-DTT_NORENDER`. Profiled with `play`, it gives what the
  TT would still do each frame.
- **`tools/census.sh`.** It loads each map in a run of its own and lists
  the models it loads (`mcache`). Then `tools/sccensus.py` sums each
  level's BSP, light, textures and models against the flash a level
  could have.

## Crashes

A bus or address error shows in the run's `log` as a Hatari warning with
the PC. TTQuake logs where `main` is at start (`program at`), so
`m68k-atari-mintelf-nm -n dist/TTQUAKE.TOS` gives the function: the PC
less `main`'s address there, plus `main`'s address in the list. A run goes
the same way every time, so a register that ends up wrong has the same
value in the next run too, and `BRK` (`a6 = $...`) stops just after the
instruction that set it.
