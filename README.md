# TTQuake

<img src="./docs/images/ttquake.png" alt="TTQuake playing the Necropolis, the shareware episode's third level, in TT low resolution" width="640" height="480"/>

Quake for the Atari TT & Falcon, by [Neil Rackett](https://neilrackett.com/atarist)

## Introduction

Quake, the 1996 first-person shooter, on an Atari TT!

TTQuake is id Software's Quake for the TT030. It plays the single player
shareware episode.

A TT is not quite as fast as the Pentium PCs Quake was written for, so it's
been optimised for the 68030, and a few things were left out so it can play
the whole episode: the start map and the eight levels, with their monsters,
weapons and sound, and we've added an optional Quake Accelerator for
[SidecarTridge Multi-device](https://store.sidecartridge.com/products/sidecartridge-multi-device) to really make it fly!

- [Playing](docs/playing.md): what it plays and leaves out, controls,
  settings, and running it on a TT
- [Building](docs/building.md): getting the shareware data, and building
- [How it works](docs/how-it-works.md): what changed from id's Quake, and
  why
- [Testing](docs/testing.md): scripted test runs and profiles in Hatari
- [Quake Accelerator](sidecart/README.md): firmware for a SidecarTridge
  Multi-device that draws the 3D view, while the TT runs the rest

## Run

TTQuake plays Quake's own data, which isn't included here. The shareware
episode is free to download, and `build.sh` fetches it for you. On a Mac or
Linux:

1. Run `./build.sh` (see [Building](docs/building.md)), which downloads
   shareware Quake 1.06, takes `PAK0.PAK` out of it and compiles the game
1. Copy `TTQUAKE.TOS` and the `ID1` folder in `dist` to a folder on your
   TT's hard disk and run `TTQUAKE.TOS`

To try it first, `make play` plays it in [Hatari](https://www.hatari-emu.org).

## Controls

Quake's own keys, with the TT's keyboard, mouse and a joystick in port 1:

| Input                                     | Action                                             |
| ----------------------------------------- | -------------------------------------------------- |
| Up and down, joystick forward and back    | Move forward and back                              |
| Left and right, joystick left and right   | Turn                                               |
| `,` and `.`                               | Strafe left and right                              |
| Alt                                       | Strafe while held                                  |
| Shift                                     | Run                                                |
| Control, left mouse button, joystick fire | Fire                                               |
| Right mouse button                        | Move forward                                       |
| Space, Return                             | Jump                                               |
| `1` to `8`, `/`                           | Choose a weapon, or the next                       |
| Tab                                       | Scores                                             |
| Esc                                       | Menu                                               |
| `-` and `=`                               | Make the view smaller or larger: smaller is faster |

See [Playing](docs/playing.md) for the rest.

## System requirements

- Atari TT030 with 2MB ST-RAM and
  - 8MB or more of TT-RAM; _or_
  - 4MB of TT-RAM with Quake Accelerator
- A VGA or colour monitor
- About 19MB of hard disk space

It also runs on a Falcon030 with 14MB and a 68881 or 68882.

A [SidecarTridge Multi-device](https://sidecartridge.com) with
[Quake Accelerator](sidecart/README.md) acts as a GPU to accelerate 3D rendering.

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

TTQuake is not affiliated with or endorsed by id Software, whose name, game
and data are the copyright and trademarks of their respective owners. No
game data is included: `build.sh` downloads the shareware episode from id's
own release.

## License

Released under [GNU General Public License v3.0 or later](LICENSE). id
Software's source code is GPL-2.0-or-later.
