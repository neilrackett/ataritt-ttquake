#!/bin/bash
# Copyright (C) 2026 Neil Rackett
# SPDX-License-Identifier: GPL-3.0-or-later

# build.sh [ZIP]
#
# Builds TTQuake into dist, the folder to copy to the TT: TTQUAKE.TOS and,
# in its ID1 folder, the shareware episode's PAK0.PAK.
#
#   1. Checks out the Xpad submodule (lib/xpad), for gamepads, if it isn't
#      there yet.
#   2. Fetches quake106.zip, id Software's shareware Quake 1.06 for DOS,
#      into tmp/dl-quake, unless ZIP names a copy or one is there already.
#      Its SHA-256 is checked first; nothing in it runs.
#   3. Unpacks PAK0.PAK from it (resource.1, an LHA archive) into tmp/ID1,
#      where the test scripts find it, if that is not done yet, and copies
#      it into dist/ID1.
#   4. Compiles TTQUAKE.TOS with the gcc 13 mintelf cross compiler: make
#      runs it through stcmd (atarist-toolkit-docker), or straight from the
#      PATH when m68k-atari-mintelf-gcc is on it.
#
# Stops at the first step that fails. Needs curl, unzip and lha.
set -euo pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
DL=$HERE/tmp/dl-quake
ZIP=${1:-$DL/quake106.zip}
ZIP_SHA=ec6c9d34b1ae0252ac0066045b6611a7919c2a0d78a3a66d9387a8f597553239
PAK_SHA=35a9c55e5e5a284a159ad2a62e0e8def23d829561fe2f54eb402dbc0a9a946af
MIRRORS=(
  https://ftp.gwdg.de/pub/misc/ftp.idsoftware.com/idstuff/quake/quake106.zip
  https://www.mirrorservice.org/sites/ftp.idsoftware.com/idstuff/quake/quake106.zip
)

[ -f "$HERE/lib/xpad/src/xpad.c" ] || (cd "$HERE" && git submodule update --init lib/xpad)

sha() { shasum -a 256 "$1" 2>/dev/null | cut -d' ' -f1 || sha256sum "$1" | cut -d' ' -f1; }

PAK=$HERE/tmp/ID1/PAK0.PAK
if [ ! -f "$PAK" ] || [ "$(sha "$PAK")" != "$PAK_SHA" ]; then
  mkdir -p "$DL"
  if [ ! -f "$ZIP" ]; then
    for url in "${MIRRORS[@]}"; do
      echo "Fetching $url"
      curl -fL --retry 2 -o "$ZIP.part" "$url" && mv "$ZIP.part" "$ZIP" && break
    done
  fi
  [ -f "$ZIP" ] || { echo "No quake106.zip: download it into $DL." >&2; exit 1; }
  [ "$(sha "$ZIP")" = "$ZIP_SHA" ] || { echo "$ZIP is not shareware Quake 1.06." >&2; exit 1; }
  command -v lha >/dev/null || { echo "lha is needed to unpack resource.1 (brew install lha)." >&2; exit 1; }
  X=$(mktemp -d "$DL/x.XXXXXX")
  unzip -q -o "$ZIP" resource.1 -d "$X"
  (cd "$X" && lha xqf resource.1 id1/pak0.pak)
  mkdir -p "$HERE/tmp/ID1"
  mv "$X/id1/pak0.pak" "$PAK"
  rm -rf "$X"
  [ "$(sha "$PAK")" = "$PAK_SHA" ] || { echo "PAK0.PAK unpacked wrong." >&2; exit 1; }
fi
mkdir -p "$HERE/dist/ID1"
cmp -s "$PAK" "$HERE/dist/ID1/PAK0.PAK" || cp "$PAK" "$HERE/dist/ID1/PAK0.PAK"

cd "$HERE"
make
echo "Done: copy dist/TTQUAKE.TOS and dist/ID1 to your TT."
