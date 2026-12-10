# TTQuake with Quake Accelerator

<img src="./docs/images/ttquake.gif" alt="TTQuake playing the Necropolis, the shareware episode's third level, in TT low resolution: an Ogre attacks in a torchlit corridor" width="640" height="480"/>

Quake for the Atari TT & Falcon, by [Neil Rackett](https://neilrackett.com/atarist)

## Introduction

Quake, the 1996 first-person shooter, on an Atari TT!

TTQuake is the full single player shareware episode of id Software's Quake for
the Atari TT with optional (but highly recommended) Quake Accelerator for
[SidecarTridge Multi-device](https://store.sidecartridge.com/products/sidecartridge-multi-device).

A TT is not quite as fast as the Pentium PCs Quake was created for, so it's
been optimised for the 68030 to enable you to play the whole episode: the start
map and the eight levels, including all the monsters, weapons and sound.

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

Supports keyboard, mouse, joystick and [Xpad](https://neilrackett.com/atarist/atarist-xpad) controllers:

| Input                                     | Gamepad                      | Action                                             |
| ----------------------------------------- | ---------------------------- | -------------------------------------------------- |
| Up and down, joystick forward and back    | Left stick, d-pad            | Move forward and back                              |
| Left and right, joystick left and right   | Right stick, d-pad           | Turn                                               |
| `,` and `.`                               | Left stick, shoulder buttons | Strafe left and right                              |
| Alt                                       | West                         | Strafe while held                                  |
| Shift                                     | Left trigger                 | Run                                                |
| Control, left mouse button, joystick fire | South, right trigger         | Fire                                               |
| Right mouse button                        |                              | Move forward                                       |
| Space, Return                             | East                         | Jump                                               |
| `1` to `8`, `/`                           | North (the next)             | Choose a weapon, or the next                       |
| Tab                                       | Select                       | Scores                                             |
| Esc                                       | Start                        | Menu                                               |
| `-` and `=`                               |                              | Make the view smaller or larger: smaller is faster |

Gamepads work through any [Xpad](https://github.com/neilrackett/atarist-xpad)
provider, such as COMpad or MD/Sidepad. See [Playing](docs/playing.md) for
the rest.

## System requirements

### Atari TT

- Atari TT with 2MB ST-RAM and
  - 8MB or more of TT-RAM; _or_
  - 4MB of TT-RAM with Quake Accelerator
- A VGA or colour monitor
- About 19MB of hard disk space

### Atari Falcon

- Falcon with a 68881 or 68882 FPU
- 7MB free RAM; _or_
- 5MB free RAM with Quake Accelerator

### Quake Accelerator

The best way to play TTQuake is with the [Quake Accelerator](sidecart/README.md),
which acts as a GPU to accelerate 3D rendering.

- [SidecarTridge Multi-device](https://sidecartridge.com)
- 30MB free on your microSD card

TTQuake automatically copies the game data it needs the first time it runs.

## Installing

Head over to the [release page](http://neilrackett.com/atarist/ataritt-ttquake), then:

1. Copy `TTQUAKE.TOS` to your hard disk
2. Extract the `ID1` folder from `quake106.zip` and copy it to the same place on your hard disk
3. Install Quake Accelerator from the [SidecarTridge Multi-device app store](https://md-store.sidecartridge.com/#atari-st/176c379f-ecf4-4fd8-a973-44850d76b3dd), or copy the `uf2` and `json` files below to `apps` on your SD card (optional)
4. Run `TTQUAKE.TOS` from GEM Desktop and enjoy!

## Building

1. Install [atarist-toolkit-docker](https://github.com/sidecartridge/atarist-toolkit-docker)
1. Open the command line and navigate to the project directory
1. Run `./build.sh` to fetch Xpad (a submodule) and the shareware data, and compile the game
1. `TTQUAKE.TOS` and its `ID1` folder will be created in `dist`

`stcmd make` compiles the program alone, into `dist/TTQUAKE.TOS`.

## Credits

- Created by [Neil Rackett](https://neilrackett.com/atarist)
- [Quake](https://github.com/id-Software/Quake) (1996) by id Software,
  whose GPL source code it is built from, and whose shareware episode it
  plays
- [awinquake](https://aminet.net/package/game/shoot/awinquake_src) by
  Peter McGavin, an earlier port to the 68k Amiga, as a reference
- [Xpad](https://github.com/neilrackett/atarist-xpad), for gamepads

TTQuake is not affiliated with or endorsed by id Software, whose name, game
and data are the copyright and trademarks of their respective owners. No
game data is included: `build.sh` downloads the shareware episode from id's
own release.

## License

Released under [GNU General Public License v3.0 or later](LICENSE). id
Software's source code is GPL-2.0-or-later.

Controller input via Xpad, Copyright (c) 2026 Neil Rackett,
BSD-2-Clause. See [its licence](https://github.com/neilrackett/atarist-xpad/blob/v1.1.12/LICENSE).
