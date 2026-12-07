#!/bin/bash
# Copyright (C) 2026 Neil Rackett
# SPDX-License-Identifier: GPL-3.0-or-later

# test_hatari.sh NAME TESTFILE [SECONDS]
#
# Runs TTQUAKE headless in Hatari as the target TT (hatari_tt.sh),
# fast-forwarded, with the game data (DATA/ID1, linked, not copied) and
# TESTFILE as its command line (ARGS.TXT; lines starting # are comments).
# A test's commands are Quake's own, +timedemo demo1 say: give -condebug to
# have the console logged. The run ends when the log says a timedemo's
# frames a second, that the game quit or failed, or after SECONDS of host
# time (default 600). The run's folder is tmp/runs/NAME: ID1/QCONSOLE.LOG is
# the console, and every SHOT*.RAW a ttshot command took is also a PNG.
#
# Environment: as hatari_tt.sh, and PRG (the program, default
# dist/TTQUAKE.TOS), FAST (default on), UNTIL (a grep pattern in the log
# that ends the run instead), PROF=1 (Hatari's profile of the
# run, in profile.txt for tools/profsum.py, and by address in the log for
# tools/fpucost.py; PROFSTART and PROFEND name functions that start and
# end it, the first time each is reached), BRK (a
# condition for Hatari's debugger, such as 'a6 = $7300a1a8' or
# 'pc = Host_Error': the first time it holds, the registers and the stack
# go to the run's log), MDFW (a SidecarT's firmware, built for EmuMD, such
# as sidecart/build/ttquake-accelerator.mdfw: the run is in EmuMD's Hatari,
# with the firmware on the cartridge port; MDOPT, its options, as
# key=value words, such as view=DIR to save each view it draws).
set -u
NAME=$1; TEST=$2; SECS=${3:-600}
. "$(dirname "$0")/hatari_tt.sh"
R=$HERE/tmp/runs/$NAME
rm -rf "$R"; mkdir -p "$R/hd/ID1"
for f in "$DATA"/ID1/*; do
  case "${f##*/}" in QCONSOLE.LOG|qconsole.log|*.CFG|*.cfg|*.SAV|*.sav) continue;; esac
  ln "$f" "$R/hd/ID1/" 2>/dev/null || cp "$f" "$R/hd/ID1/"
done
# config files a test brings: TESTFILE.cfg beside it becomes AUTOEXEC.CFG
[ -f "${TEST%.txt}.cfg" ] && cp "${TEST%.txt}.cfg" "$R/hd/ID1/AUTOEXEC.CFG"
cp "${PRG:-$HERE/dist/TTQUAKE.TOS}" "$R/hd/TTQUAKE.TOS"
grep -v '^#' "$TEST" | tr '\n' ' ' > "$R/hd/ARGS.TXT"
LOG=$R/hd/ID1/QCONSOLE.LOG
: > "$R/hatari.cfg"
MD=()
if [ -n "${MDFW:-}" ]; then
  # EmuMD's Hatari (sidecart/emu/emumd: mdfw hatari builds it)
  HATARI=${EMUMD_HATARI:-$(ls -d "$HOME"/.cache/emumd/hatari-forks/*/build/src/Hatari.app/Contents/MacOS/Hatari \
    "$HOME"/.cache/emumd/hatari-forks/*/build/src/hatari 2>/dev/null | head -1)}
  [ -x "$HATARI" ] || { echo "No EmuMD Hatari: build it with sidecart/emu/emumd/tools/mdfw hatari" >&2; exit 1; }
  MD=(--md-firmware "$MDFW")
  for o in ${MDOPT:-}; do MD+=(--md-option "$o"); done
fi
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy "$HATARI" --configfile "$R/hatari.cfg" \
  "${HATARI_FLAGS[@]}" ${MD[@]+"${MD[@]}"} --fast-forward "${FAST:-on}" --sound 44100 --statusbar off --alert-level fatal \
  --conout 2 --cmd-fifo "$R/fifo" --harddrive "$R/hd" --auto 'C:\TTQUAKE.TOS' \
  --screenshot-dir "$R" > "$R/log" 2>&1 &
HP=$!
if [ -n "${BRK:-}" ]; then
  printf 'r\nm a7 768\n' > "$R/brk.ini"
  for i in $(seq 1 400); do grep -aqi "execing autoexec\|timedemo\|^Playing" "$LOG" 2>/dev/null && break; sleep 0.5; done
  echo "hatari-debug symbols prg" > "$R/fifo"
  echo "hatari-debug b $BRK :once :file $R/brk.ini" > "$R/fifo"
fi
if [ -n "${PROF:-}" ]; then
  # profile from when the game is up (or PROFSTART, a function) until the
  # timedemo ends (PROFEND, a function), when the per-address profile goes
  # to the log and the whole profile to profile.txt
  printf 'profile addresses\nprofile save %s/profile.txt\n' "$R" > "$R/prof.ini"
  if [ -n "${PROFSTART:-}" ]; then
    printf 'profile on\n' > "$R/start.ini"
    for i in $(seq 1 400); do grep -aq "^execing quake.rc" "$LOG" 2>/dev/null && break; sleep 0.5; done
  else
    for i in $(seq 1 400); do grep -aqi "execing autoexec\|timedemo\|^Playing" "$LOG" 2>/dev/null && break; sleep 0.5; done
  fi
  echo "hatari-debug symbols prg" > "$R/fifo"
  echo "hatari-debug b pc = ${PROFEND:-CL_FinishTimeDemo} :quiet :file $R/prof.ini" > "$R/fifo"
  if [ -n "${PROFSTART:-}" ]; then
    echo "hatari-debug b pc = $PROFSTART :once :quiet :file $R/start.ini" > "$R/fifo"
  else
    echo "hatari-debug profile on" > "$R/fifo"
  fi
fi
for i in $(seq 1 $((SECS * 2))); do
  kill -0 $HP 2>/dev/null || break
  if [ -n "${PROF:-}" ]; then
    # profiled, the emulation is slow: wait for the profile itself, which
    # may come after the frames a second (PROFEND=Host_Quit_f for ttbench)
    [ -s "$R/profile.txt" ] && { sleep 2; break; }
    grep -aq "Sys_Error" "$LOG" 2>/dev/null && { sleep 1; break; }
  else
    grep -aq "${UNTIL:-seconds .* fps\|Sys_Error\|TTQUAKE quit}" "$LOG" 2>/dev/null && { sleep 1; break; }
  fi
  sleep 0.5
done
echo "hatari-debug quit" > "$R/fifo" 2>/dev/null &
for i in $(seq 1 20); do kill -0 $HP 2>/dev/null || break; sleep 0.1; done
kill -9 $HP 2>/dev/null
ls "$R"/hd/SHOT*.RAW >/dev/null 2>&1 && python3 "$HERE/tools/raw2png.py" "$R/hd" "$R"
tr -d '\r' < "$LOG" 2>/dev/null | grep -av "^$" | tail -${TAIL:-40}
