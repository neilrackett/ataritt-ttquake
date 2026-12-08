#!/bin/bash
# Copyright (C) 2026 Neil Rackett
# SPDX-License-Identifier: GPL-3.0-or-later

# play_hatari.sh [ARGS...]
#
# Plays the build in a Hatari window as the target TT (hatari_tt.sh), with
# a copy of dist/TTQUAKE.TOS beside the game data (DATA/ID1) as drive C:,
# and ARGS, if any, as its command line. With MDFW (hatari_tt.sh) it is
# EmuMD's Hatari, with a SidecarT's firmware on the cartridge port.
#
# Environment: as hatari_tt.sh.
set -eu
. "$(dirname "$0")/hatari_tt.sh"
[ -f "$HERE/dist/TTQUAKE.TOS" ] || { echo "No build: run make first." >&2; exit 1; }
[ -d "$DATA/ID1" ] || { echo "No game data in $DATA/ID1 (docs/building.md)." >&2; exit 1; }
cp "$HERE/dist/TTQUAKE.TOS" "$DATA/TTQUAKE.TOS"
if [ $# -gt 0 ]; then echo "$*" > "$DATA/ARGS.TXT"; else rm -f "$DATA/ARGS.TXT"; fi
CFG=$HERE/tmp/hatari-play.cfg
: > "$CFG"
exec "$HATARI" --configfile "$CFG" "${HATARI_FLAGS[@]}" ${MD_FLAGS[@]+"${MD_FLAGS[@]}"} --harddrive "$DATA" --auto 'C:\TTQUAKE.TOS'
