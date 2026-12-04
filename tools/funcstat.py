# Copyright (C) 2026 Neil Rackett
# SPDX-License-Identifier: GPL-3.0-or-later

"""funcstat.py LOG FRAMES FUNC...

From the per-address profile in a PROF=1 run's log: for each function, its
cycles and instructions a frame, cycles an instruction, and its i-cache
misses (Hatari's third count) a frame.
"""
import re, sys

line_re = re.compile(r'^([0-9a-f]{8}) .*\((\d+), (\d+), (\d+), (\d+)\)')
sym_re = re.compile(r'^([A-Za-z_.$][\w.$]*):$')
frames = float(sys.argv[2])
want = set(sys.argv[3:])
stats = {}
func = None
for line in open(sys.argv[1], errors='replace'):
    m = sym_re.match(line)
    if m:
        func = m.group(1)
        continue
    m = line_re.match(line)
    if not m or (want and func not in want):
        continue
    s = stats.setdefault(func, [0, 0, 0, 0])
    for i in range(4):
        s[i] += int(m.group(2 + i))
print('%-34s %10s %9s %7s %9s %9s' % ('function', 'cycles', 'instrs', 'cyc/in', 'i-miss', 'd-miss?'))
for f, s in sorted(stats.items(), key=lambda kv: -kv[1][1])[:40]:
    print('%-34s %10.0f %9.0f %7.1f %9.0f %9.0f' % (f, s[1] / frames, s[0] / frames, s[1] / max(s[0], 1), s[2] / frames, s[3] / frames))
