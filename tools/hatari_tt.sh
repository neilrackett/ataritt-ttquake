# Copyright (C) 2026 Neil Rackett
# SPDX-License-Identifier: GPL-3.0-or-later

# hatari_tt.sh: sourced by test_hatari.sh and play_hatari.sh.
#
# Sets HERE (the project's folder), DATA (the folder holding ID1, the game
# data), TOS, HATARI and HATARI_FLAGS, Hatari's options for the target TT:
# TOS 3.06, 2 MB ST-RAM, 16 MB TT-RAM, VGA monitor, the 68030's caches and
# its 68882, the CPU at 16 MHz. Hatari's 68030 is faster than a real TT's
# at the same clock (it doesn't count every wait the TT's memory makes), so
# 16 MHz under Hatari is closer to a real TT than 32 is.
#
# With MACHINE=falcon, a Falcon instead: TOS 4.04, 14 MB of ST-RAM, a 68882
# (FPU=none for a Falcon without one) and MONITOR (vga, the default, rgb or
# tv), the CPU at 16 MHz, as a Falcon's is.
#
# Environment: TOS (default: "tmp/tos/TOS 3.06 - UK.img", or a Falcon's
# "tmp/tos/TOS 4.04 - UK.img"), HATARI (default: hatari on the PATH, else
# the Mac app), CLOCK (the CPU's MHz; default 16), TTRAM (MB of TT-RAM;
# default 16), STRAM (MB of ST-RAM; default 2, a Falcon's 14), DATA
# (default: tmp, where tmp/ID1 holds the game data), MDFW (a SidecarT's
# firmware built for EmuMD, such as sidecart/build/ttquake-accelerator.mdfw:
# HATARI is then EmuMD's, or EMUMD_HATARI, and MD_FLAGS put the firmware on
# the cartridge port), MDOPT (its options, as key=value words, such as
# view=DIR to save each view it draws) and MDSD (the folder standing in for
# its SD card; default tmp/sd).
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
DATA=${DATA:-$HERE/tmp}
HATARI=${HATARI:-$(command -v hatari || echo /Applications/Hatari.app/Contents/MacOS/hatari)}
if [ "${MACHINE:-tt}" = falcon ]; then
  TOS=${TOS:-$HERE/tmp/tos/TOS 4.04 - UK.img}
  # --fpu after --machine, which takes the FPU away, as a stock Falcon has
  # none
  MACHINE_FLAGS=(--machine falcon --memsize "${STRAM:-14}" --ttram 0 --fpu "${FPU:-68882}"
    --monitor "${MONITOR:-vga}")
else
  TOS=${TOS:-$HERE/tmp/tos/TOS 3.06 - UK.img}
  MACHINE_FLAGS=(--machine tt --memsize "${STRAM:-2}" --ttram "${TTRAM:-16}" --addr24 off
    --fpu 68882 --monitor vga)
fi
[ -f "$TOS" ] || { echo "No TOS image at $TOS: set TOS to one (docs/building.md)." >&2; exit 1; }
MD_FLAGS=()
if [ -n "${MDFW:-}" ]; then
  [ -f "$MDFW" ] || { echo "No firmware at $MDFW: make -C sidecart emu builds it." >&2; exit 1; }
  # EmuMD's Hatari (sidecart/emu/emumd: mdfw hatari builds it)
  HATARI=${EMUMD_HATARI:-$(ls -d "$HOME"/.cache/emumd/hatari-forks/*/build/src/Hatari.app/Contents/MacOS/Hatari \
    "$HOME"/.cache/emumd/hatari-forks/*/build/src/hatari 2>/dev/null | head -1)}
  [ -x "$HATARI" ] || { echo "No EmuMD Hatari: build it with sidecart/emu/emumd/tools/mdfw hatari" >&2; exit 1; }
  MDSD=${MDSD:-$HERE/tmp/sd}
  mkdir -p "$MDSD"
  MD_FLAGS=(--md-firmware "$MDFW" --md-sd "$MDSD")
  for o in ${MDOPT:-}; do MD_FLAGS+=(--md-option "$o"); done
fi
HATARI_FLAGS=(--tos "$TOS" "${MACHINE_FLAGS[@]}" --mmu off --cpu-exact on --data-cache on
  --fast-boot on --confirm-quit false --cpuclock "${CLOCK:-16}")
