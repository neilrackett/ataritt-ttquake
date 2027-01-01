# Playing TTQuake

TTQuake plays the data of shareware Quake 1.06: `PAK0.PAK`, which
`build.sh` downloads and puts in `dist/ID1` ([building](building.md)).

## What it plays

- The shareware episode, Dimension of the Doomed: the start map, where
  you choose the skill, and the episode's eight levels, E1M1 to E1M8.
- Its monsters, weapons, items, doors, lifts and secrets, run by the
  game's own QuakeC, as on a PC.
- Its sound effects and ambient sounds.
- The demos on the title screen.
- The console, and Quake's menus and settings.

The registered game's `PAK1.PAK`, copied into `ID1` beside `PAK0.PAK`,
should load as on a PC, but has not been tried.

## What it leaves out

These are the compromises the TT needs, and they are deliberate:

- The 3D view is drawn at half the resolution of the screen, at most
  160x120, each pixel two screen pixels wide and four high. The status
  bar, menus, console and messages are drawn at 320x240, each pixel two
  screen lines high.
- With the TT drawing the view, a wall, floor or ceiling that is small on
  the screen, far away or seen square on is textured without perspective,
  which is faster. Its texture is at most a pixel or so of the view out of
  place. The setting `d_affine 0` draws them all in perspective.
- Sound is 8-bit mono at 12517 Hz.
- Particles (blood, sparks, explosions, trails) are thinned out: one in
  two is drawn, and the setting `r_particles` changes that (see below).
- A weapon's flash lights the weapon and the monsters near it, but not the
  walls: lighting them meant making their lit textures again, twice, each
  time you fired. Explosions and rockets still light the walls. The
  setting `r_muzzlelight` puts the flash back on the walls.
- Lights that flicker or pulse stay at their average brightness. Each
  time one changed, the lit textures of the walls it lights were made
  again: in E1M1, most of the textures made. The setting
  `r_flatlightstyles 0` animates them again.
- When the TT draws fewer than ten frames a second, the game runs slower
  than on a PC. Quake moves it on by at most a tenth of a second a frame,
  as id's Quake does, so the monsters, their missiles and you all move at
  the speed the TT draws them, and each frame shows as much of the game
  as it would at ten frames a second. The setting `host_maxsteps` lets
  the game move on by up to four tenths a frame, in steps of a tenth:
  real time, down to two and a half frames a second. Each step adds the
  game's work again, so the frames come a little further apart, and the
  monsters move further between them, leaving you less time to answer.
- A monster that hasn't found you holds still while it is out of your
  sight: it doesn't stand guard or walk its patrol where you couldn't see
  it. It wakes as in id's Quake when it could see you, or when a monster
  near it does, but a patrol doesn't walk into you from out of sight.
  Moving the monsters you can't see took a good part of the game's time.
  The setting `sv_holdunseen` changes which monsters are held.
- No multiplayer: the network and the multiplayer menu do nothing.
- No CD music: the shareware episode has none.
- No video modes menu: TT low is the only mode, and on a Falcon its
  320x240 in 256 colours.

## Controls

Quake's own keys, as its `default.cfg` binds them, with these for the TT:

| Input | Action |
| --- | --- |
| Up and down | Move forward and back |
| Left and right | Turn |
| `,` and `.` | Strafe left and right |
| Alt | Strafe while held |
| Shift | Run |
| Control | Fire |
| Space, Return | Jump |
| `1` to `8` | Choose a weapon |
| `/` | The next weapon |
| `a` and `z` | Look up and down |
| `d` and `c` | Swim up and down |
| Tab | Scores |
| `-` and `=` | Make the view smaller or larger |
| `` ` `` | The console |
| Esc | Menu |
| F1, F2, F3, F4 | Help, Save, Load, Options |
| F6, F9 | Quicksave, Quickload |
| F10 | Quit |
| Help | Zoom in and out (Quake's F11) |
| Undo | Pause |
| Keypad `(`, `)`, `/` | Page Up, Page Down, End (look up, look down, centre the view) |
| Keypad `8`, `4`, `6`, `2` | The arrow keys |
| Left mouse button | Fire |
| Right mouse button | Move forward |

Moving the mouse turns you, and moves you forward and back; with `\`
held, it looks up and down instead. A joystick in port 1 moves and turns
as the arrow keys do, and its button fires. The Options menu changes the keys, and Quake keeps
them in `ID1/CONFIG.CFG`.

### Gamepads

A gamepad works through any [Xpad](https://github.com/neilrackett/atarist-xpad)
provider, such as COMpad (a Bluetooth pad on the serial port) or MD/Sidepad
(one through a SidecarTridge, which then can't run the Quake Accelerator),
installed before TTQuake starts. Its
console says `Xpad:` and the provider's name when it finds one. TTQuake
reads the first pad plugged in.

| Button | Key | Action |
| --- | --- | --- |
| D-pad | The arrow keys | Move and turn |
| Left stick | | Move and strafe, as far as it is pushed |
| Right stick | | Turn, and look up and down |
| South, right trigger | Control | Fire |
| East | Space | Jump |
| West | Alt | Strafe while held |
| North | `/` | The next weapon |
| Left and right shoulder | `,` and `.` | Strafe left and right |
| Left trigger | Shift | Run |
| Right stick's click | End | Centre the view |
| Select | Tab | Scores |
| Start | Esc | Menu |

A button presses its key, so changing a key in the Options menu moves its
button too. The sticks go as fast as the keys at their edge, and the right
stick turns more slowly near its centre, for aiming. As with the look keys,
once you let go of the right stick the view levels again as you walk; Invert
Mouse inverts it too. In the menus, the d-pad moves, south
chooses and east goes back; to a question, south is yes and east no. A
joystick's button chooses in the menus too. Start TTQuake with `-noxpad` to
ignore a provider.

## Settings

Type these in the console, or put them in `ID1/AUTOEXEC.CFG`:

| Setting | What it does |
| --- | --- |
| `viewsize 30` to `120` | The view's size, as `-` and `=` change it. Up to 100 the status bar shows with the inventory above it, at 110 without it, and at 120 neither shows. A smaller view is faster. |
| `r_particles 0` to `4` | Draws one particle in that many: 1 draws them all, 2 (the default) half, 0 none. Fewer is faster in a fight. |
| `r_muzzlelight 0` or `1` | 1 lets a weapon's flash light the walls, as in id's Quake; 0 (the default) lights only the models. 1 is slower each time you fire. |
| `r_flatlightstyles 0` or `1` | 1 (the default) holds a light that flickers or pulses at its average brightness; 0 animates it, as id's Quake does, which is slower where there are such lights. |
| `r_halfrows 0` to `2` | With the TT drawing the view, how many rows the walls, floors and ceilings are drawn on: 0 (the default) every row; 1 every other row while the view moves, each shown twice so that there are no gaps, and every row once it is still, which is faster; 2 always every other row. Monsters, items and your weapon always have every row. |
| `d_affine 0` to `3` | With the TT drawing the view, how far out of place a texture may be, in pixels of the view, for its wall, floor or ceiling to be drawn without perspective, which is faster. 1.5 is the default; 0 draws them all in perspective, as id's Quake does; a larger number is a little faster, and textures begin to swim as you turn. |
| `d_flat 0` to `4` | With the TT drawing the view, which walls, floors and ceilings are drawn in one colour, their texture's average in their own light, which is faster: 0 (the default) none; 1 the furthest; 2 and 3 nearer ones too; 4 all of them. Doors, lifts and boxes of ammunition are drawn as the walls are. Water, lava, the sky, monsters and your weapon keep their textures. |
| `r_keepworld 0` or `1` | With the TT drawing the view, 1 (the default) keeps the picture of the level while you stand still, and draws only what moves in it; 0 draws it all again each frame, which is slower. |
| `r_guncache 0` or `1` | With the TT drawing the view, 1 (the default) keeps pictures of the weapon in your hands and uses them again, lit evenly from above; 0 draws it afresh each frame, lit from one side of the level, as id's Quake does, which is slower. |
| `r_drawviewmodel 0` or `1` | 0 leaves out the weapon in your hands, which is faster; the status bar still shows which you hold. |
| `host_maxsteps 1` to `4` | How far the game may move on for each frame drawn, in tenths of a second. 1 (the default) plays in slow motion below ten frames a second, as id's Quake does; 2 to 4 nearer real time, with a few fewer frames a second. |
| `sv_holdunseen 0` to `2` | Which monsters hold still while out of your sight, until they find you: 2 (the default) those standing guard and those on patrol; 1 those standing guard only, which then wake just as in id's Quake; 0 none, as id's Quake. A lower setting is slower. |
| `vid_scanlines 0` or `1` | 1 draws every other line of the screen and leaves the rest black, as a 15 kHz monitor shows a picture: darker, but half the writes to the screen, which is faster. A Falcon's screen has one line a row, so it does nothing there. |
| `volume 0` to `1` | The sound effects' volume. |

With the TT drawing the view, the settings that gain the most frames a
second, for the detail they cost, are `r_halfrows 1`, then `d_flat` from 2
up to 4, then `vid_scanlines 1` and a smaller `viewsize`.

Start TTQuake with `-nosound` for no sound at all, and `-sndspeed 6258` for
sound at 6258 Hz, which takes less of the 68030's time (a TT's only: a
Falcon has no 6258 Hz). `-text` leaves out the logo, and shows what
TTQuake prints as it loads instead. A program can't be
given a command line when it's a `.TOS`: rename it `TTQUAKE.TTP`, or put
the words in a file called `ARGS.TXT` beside it.

## With a SidecarT

A SidecarTridge Multi-device running the Quake Accelerator draws the 3D
view, and the TT runs the rest. TTQuake uses one when it finds it, and
draws the view itself when it doesn't. Its console says which. With too
little memory for the TT to draw (below), TTQuake runs only with it. See
[sidecart/README.md](../sidecart/README.md) to install it, and for its
settings.

The first time, TTQuake copies `PAK0.PAK` to the cartridge's SD card
before the game starts, which takes a while; Esc cancels it. Each level
is then made from that copy as it loads, which also takes a while the
first time: a box under the loading plaque says what is being done, and a
bar shows how far it has got. The cartridge keeps each level it has made
on its card, and the last in its flash, so a level comes quicker after
that.

## On the TT

- A TT030 with its 68882, TOS 3.06, 2 MB of ST-RAM and 8 MB or more of
  TT-RAM, or 4 MB of TT-RAM with the Quake Accelerator.
  The program and Quake's memory go in TT-RAM; the screens and the sound's
  buffer in ST-RAM, and what they leave of it holds sounds and models.
- Quake takes the largest block of free memory, less 24 KB, or as many MB
  as `-mem` says. For the TT to draw, it needs at least 5.3 MB, and a
  level takes 5 to 6 MB, with its sounds and models. With 8 MB of TT-RAM,
  every level of the shareware episode loads; with 16 MB, each
  loads with about 5 MB to spare.
- With less, TTQuake runs only with the Quake Accelerator, and keeps only
  what the game needs ([With less memory](../sidecart/README.md#with-less-memory)):
  with 2 MB of ST-RAM and 4 MB of TT-RAM, every level loads.
  Without it, TTQuake says how much more memory it needs, and stops.
- It needs the TT's own video, a VGA monitor for TT low, and a 68030, and
  stops with a message on any machine but a TT or a Falcon.
- Saved games and `CONFIG.CFG` go in `ID1`, so the folder must be on a
  disk you can write to.
- The TT's own speaker is off while TTQuake runs, and comes back on when
  it quits, if it was on. The sound comes from the TT's sound outputs.

## On a Falcon

- A Falcon030 with a 68881 or 68882, which a Falcon has only if one was
  fitted. Without one, TTQuake stops with a message.
- About 7 MB of free memory, or 5 MB with the Quake Accelerator, as all
  of a Falcon's memory is ST-RAM.
- A VGA monitor shows the screen as on a TT: 320x240, each row two lines.
  An RGB monitor or a TV shows 240 lines where TOS shows 200, so the top
  and bottom rows may be under the screen's edges. Where TOS's screen
  can't be made taller, the console says so, and the bottom 40 rows don't
  show.
- The colours are Quake's own to 6 bits each, where a TT's are 4.
- Sound is 8-bit mono at 12517 Hz, as on a TT.
