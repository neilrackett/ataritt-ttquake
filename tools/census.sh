#!/bin/bash
# Copyright (C) 2026 Neil Rackett
# SPDX-License-Identifier: GPL-3.0-or-later

# census.sh [MAP...]
#
# What each level would ask of a SidecarT's flash (tools/sccensus.py):
# loads each map (default: start and E1M1 to E1M8) in a run of its own in
# Hatari, as tools/test_hatari.sh runs a test, and lists the models it
# loaded (mcache), then sums them against PAK0.PAK. The runs are
# tmp/runs/census_MAP, their scripts tmp/census. Environment: as
# test_hatari.sh (PRG, DATA and the rest).
set -u
HERE=$(cd "$(dirname "$0")/.." && pwd)
MAPS=${*:-start e1m1 e1m2 e1m3 e1m4 e1m5 e1m6 e1m7 e1m8}
mkdir -p "$HERE/tmp/census"
LOGS=()
for m in $MAPS; do
  S=$HERE/tmp/census/$m
  printf -- '-condebug\n' > "$S.txt"
  cat > "$S.cfg" <<EOF
host_framerate 0.1
alias w10 "wait;wait;wait;wait;wait;wait;wait;wait;wait;wait"
map $m
w10;w10;w10
echo census $m
mcache
toggleconsole
quit
EOF
  "$HERE/tools/test_hatari.sh" "census_$m" "$S.txt" 300 > /dev/null 2>&1
  LOGS+=("$HERE/tmp/runs/census_$m/hd/ID1/QCONSOLE.LOG")
done
. "$HERE/tools/hatari_tt.sh"
python3 "$HERE/tools/sccensus.py" "$DATA/ID1/PAK0.PAK" "${LOGS[@]}"
