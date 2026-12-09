# Building TTQuake

TTQuake plays shareware Quake's data, which isn't part of this repository:
`build.sh` downloads it from id Software's release, and compiles the game.

## What you need

- [atarist-toolkit-docker](https://github.com/neilrackett/atarist-toolkit-docker),
  for `stcmd`: it carries the gcc 13 `m68k-atari-mintelf` cross compiler
  the game is built with. When `m68k-atari-mintelf-gcc` is on the PATH,
  `make` calls it directly instead.
- `curl`, `unzip` and `lha` (on a Mac, `brew install lha`), to fetch and
  unpack the shareware data.
- [Hatari](https://www.hatari-emu.org) and a TOS 3.06 image (TOS 4.04
  for a Falcon), only to play or test it on the computer you build on.

## Build

```
./build.sh
```

1. [Xpad](https://github.com/neilrackett/atarist-xpad), for gamepads, is
   checked out into `lib/xpad` (`git submodule update --init lib/xpad`),
   if it isn't there yet: TTQuake compiles its `xpad.c`.
1. Shareware Quake 1.06 for DOS, `quake106.zip`, is downloaded into
   `tmp/dl-quake`, the first time only, from a mirror of id's FTP site.
   Its SHA-256 is checked, and nothing in it runs:

   ```text
   ec6c9d34b1ae0252ac0066045b6611a7919c2a0d78a3a66d9387a8f597553239
   ```

   If you have the file already, put it there, or pass its path:
   `./build.sh path/to/quake106.zip`.
2. `PAK0.PAK` is unpacked from the zip's `resource.1`, an LHA archive, into
   `tmp/ID1`, where the test scripts find it, and its SHA-256 checked:

   ```text
   35a9c55e5e5a284a159ad2a62e0e8def23d829561fe2f54eb402dbc0a9a946af
   ```

   It is copied into `dist/ID1`.
3. `TTQUAKE.TOS` is compiled (`Makefile`, `src/`) through `stcmd` into
   `dist`, beside `ID1`, its objects in `build`.

`dist` then holds only what the TT needs. `dist` and `tmp` are ignored by
Git: they hold the game's data, which is id Software's.

Copy `TTQUAKE.TOS` and the `ID1` folder in `dist` (about 19 MB) to a folder
on the TT's hard disk, for example `C:\QUAKE`, and run `TTQUAKE.TOS` from
it. It reads `ID1\PAK0.PAK`, and writes its settings and saved games in
`ID1`.

## make

Run on the host, the `Makefile` runs itself again inside the toolkit,
through `stcmd`:

| Command | What it does |
| --- | --- |
| `make` | compiles `dist/TTQUAKE.TOS` |
| `make clean` | removes `build` and the program, not the game data |
| `make play` | compiles, then plays it in a Hatari window (`tools/play_hatari.sh`) |
| `make test TEST=tests/demo1.txt` | compiles, then runs a test script headless in Hatari (see [Testing](testing.md)) |
| `make emu` | compiles, builds the SidecarT's firmware for EmuMD, then plays it in a window of EmuMD's Hatari, with the firmware drawing the view |
| `make emutest TEST=tests/play.txt` | the same, but runs a test script headless (see [Testing](testing.md#a-sidecart)) |
| `make tttests` | compiles, then makes `dist/TESTS`, the tests to run on a TT with `RUNTESTS.TOS` (see [Testing](testing.md#on-a-tt)) |
| `make build/d_scan.s` | the compiler's assembly listing of a source file |

`OPTFLAGS` adds to the compiler's options. `-DTT_CSPANS`, `-DTT_CSURF`,
`-DTT_CEDGE`, `-DTT_CPOLY` and `-DTT_CHULL` each put id's C back in place
of an assembly routine, to compare them (see [How it works](how-it-works.md)),
and `-DTT_CFACE` the C for a face's edges: `make clean`
first, as `make` doesn't see a change of options. `-DTT_NORENDER` is a
test build that draws no 3D view, to measure what the TT would still do
if something else drew it.

The SidecarT's firmware is built apart, with the Arm GNU toolchain:
`make -C sidecart build` (see its [README](../sidecart/README.md#building)).
It also copies the firmware's `.uf2` and `.json` into `dist`, for the
Multi-device's microSD card.

Playing and testing in Hatari need a TOS 3.06 image in `tmp/tos` (named
`TOS 3.06 - UK.img`), or its path in `TOS`. Hatari runs as a TT with
2 MB of ST-RAM and 16 MB of TT-RAM, its 68030 at 16 MHz with its caches,
and a 68882 (`tools/hatari_tt.sh`). `CLOCK`, `TTRAM` and `STRAM` change
those.

`MACHINE=falcon` runs it as a Falcon instead, with 14 MB and a 68882, on a
VGA monitor. It needs TOS 4.04 in `tmp/tos` (`TOS 4.04 - UK.img`), or its
path in `TOS`. `MONITOR=rgb` or `tv` changes the monitor, and `FPU=none`
takes the FPU away, as a Falcon has none unless one was fitted.
