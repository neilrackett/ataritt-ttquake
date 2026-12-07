# TTQUAKE

<img src="./docs/images/ttquake.png" alt="TTQUAKE playing the Necropolis, the shareware episode's third level, in TT low resolution" width="640" height="480"/>

Quake for the Atari TT, by [Neil Rackett](https://neilrackett.com/atarist)

## Introduction

Quake, the 1996 first-person shooter, on an Atari TT!

TTQUAKE is a demake of id Software's Quake for the TT030, built from the
source code id released under the GPL. It plays the single player game
from the shareware episode's data, in TT low resolution: 256 colours, with
the 3D view in big pixels and the status bar, menus and console at
320x240. A TT is a long way short of the Pentium Quake was written for,
so much of it has been rewritten for the 68030, and a few things are left
out, but it plays the whole episode: the start map and the eight levels,
with their monsters, weapons and sound.

- [Playing](docs/playing.md): what it plays and leaves out, controls,
  settings, and running it on a TT
- [Building](docs/building.md): getting the shareware data, and building
- [How it works](docs/how-it-works.md): what changed from id's Quake, and
  why
- [Testing](docs/testing.md): scripted test runs and profiles in Hatari
- [TTQUAKE Accelerator](sidecart/README.md): firmware for a SidecarTridge
  Multi-device that draws the 3D view, while the TT runs the rest

## Run

TTQUAKE plays Quake's own data, which isn't included here. The shareware
episode is free to download, and `build.sh` fetches it for you. On a Mac or
Linux:

1. Run `./build.sh` (see [Building](docs/building.md)), which downloads
   shareware Quake 1.06, takes `PAK0.PAK` out of it and compiles the game
1. Copy `TTQUAKE.TOS` and the `ID1` folder in `dist` to a folder on your
   TT's hard disk and run `TTQUAKE.TOS`

To try it first, `make play` plays it in [Hatari](https://www.hatari-emu.org).

## Controls

Quake's own keys, with the TT's keyboard, mouse and a joystick in port 1:

| Input | Action |
| --- | --- |
| Up and down, joystick forward and back | Move forward and back |
| Left and right, joystick left and right | Turn |
| `,` and `.` | Strafe left and right |
| Alt | Strafe while held |
| Shift | Run |
| Control, left mouse button, joystick fire | Fire |
| Right mouse button | Move forward |
| Space, Return | Jump |
| `1` to `8`, `/` | Choose a weapon, or the next |
| Tab | Scores |
| Esc | Menu |
| `-` and `=` | Make the view smaller or larger: smaller is faster |

See [Playing](docs/playing.md) for the rest.

## System requirements

- Atari TT030 with its 68882, 2MB ST-RAM and 8MB or more of TT-RAM
- A VGA colour monitor, for TT low resolution
- About 19MB of hard disk space

Every level of the shareware episode loads with 8MB of TT-RAM, and with
room to spare with 16MB, in Hatari; it has not been tried on a TT. 4MB is
not enough: a level needs more than that.

A [SidecarTridge Multi-device](https://sidecartridge.com) with the
[TTQUAKE Accelerator](sidecart/README.md) can draw the 3D view in the
TT's place. It is optional, and so far has been run in an emulator only.

## Build

1. Install [atarist-toolkit-docker](https://github.com/neilrackett/atarist-toolkit-docker),
   whose `stcmd` carries the gcc 13 `m68k-atari-mintelf` cross compiler,
   and `curl`, `unzip` and `lha`
1. Open the command line and navigate to the project directory
1. Run `./build.sh` to fetch the shareware data and compile the game
1. `TTQUAKE.TOS` and its `ID1` folder will be created in `dist`

`stcmd make` compiles the program alone, into `dist/TTQUAKE.TOS`.

## Credits

- Created by [Neil Rackett](https://neilrackett.com/atarist)
- [Quake](https://github.com/id-Software/Quake) (1996) by id Software,
  whose GPL source code it is built from, and whose shareware episode it
  plays
- [awinquake](https://aminet.net/package/game/shoot/awinquake_src) by
  Peter McGavin, an earlier port to the 68k Amiga, as a reference

TTQUAKE is not affiliated with or endorsed by id Software, whose name, game
and data are the copyright and trademarks of their respective owners. No
game data is included: `build.sh` downloads the shareware episode from id's
own release.

## License

Released under [GNU General Public License v3.0 or later](LICENSE). id
Software's source code is GPL-2.0-or-later.
