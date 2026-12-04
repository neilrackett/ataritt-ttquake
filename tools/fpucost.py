# Copyright (C) 2026 Neil Rackett
# SPDX-License-Identifier: GPL-3.0-or-later

"""fpucost.py LOG [FRAMES] [TOP]

Hatari counts a 68882 instruction's bus cycles but not the time the FPU
takes to do it, a few cycles where a real 68882 takes tens; and it counts
the 68030's 32-bit multiplies and divides (muls.l, divs.l) as about 5
cycles, where the 68030 takes up to 44 and 90. This reads the per-address
profile that tools/test_hatari.sh's PROF=1 leaves in a run's log and, per
function, sums Hatari's cycles, the FPU's instructions priced at the
68882's own times (its manual's register-to-register and memory-operand
figures, in 32 MHz clocks, the CPU's interface included), and what the
long multiplies and divides take beyond Hatari's count, to estimate what
a real TT adds. With FRAMES, it gives each a frame.

Hatari at 16 MHz stands for a real TT at 32 MHz, so its cycles are taken
as 1/16 microsecond and the 68882's and the 68030's own clocks as 1/32.
"""
import re, sys

# 68882 clocks, roughly, by mnemonic (the .x/.s/.d/.l operand forms alike)
CLOCKS = {
    'fmove': 30, 'fmovem': 60, 'fmovecr': 30,
    'fadd': 51, 'fsub': 51, 'fcmp': 33, 'ftst': 33, 'fneg': 35, 'fabs': 35,
    'fmul': 71, 'fsglmul': 59, 'fdiv': 103, 'fsgldiv': 69,
    'fint': 55, 'fintrz': 55, 'fsqrt': 107, 'fscale': 41,
    'fsin': 391, 'fcos': 391, 'fsincos': 451, 'ftan': 473, 'fatan': 403,
    'fetox': 497, 'flogn': 525, 'fmod': 70, 'frem': 100,
}
# extra for an operand converted from or to an integer, or to and from memory
INT_EXTRA = 20
MEM_EXTRA = 10
# the 68030's long multiplies and divides, in its clocks (the manual's
# worst cases, as their operands are rarely small)
MULDIV = {'muls.l': 44, 'mulu.l': 44, 'divs.l': 90, 'divu.l': 78}

line_re = re.compile(r'^([0-9a-f]{8}) ((?:[0-9a-f]{4} )+)\s+(\S+)\s*(.*?)\s+[0-9.]+% \((\d+), (\d+), (\d+), (\d+)\)')
sym_re = re.compile(r'^([A-Za-z_.$][\w.$]*):$')

frames = float(sys.argv[2]) if len(sys.argv) > 2 else 1.0
top = int(sys.argv[3]) if len(sys.argv) > 3 else 25
func = '?'
cyc, fpn, fpc, mdx = {}, {}, {}, {}
total_cyc = total_fp = total_fpc = total_mdx = 0
for line in open(sys.argv[1], errors='replace'):
    m = sym_re.match(line)
    if m:
        func = m.group(1)
        continue
    m = line_re.match(line)
    if not m:
        continue
    op, args, n, c = m.group(3), m.group(4), int(m.group(5)), int(m.group(6))
    cyc[func] = cyc.get(func, 0) + c
    total_cyc += c
    if op in MULDIV:
        # beyond what Hatari counted, in 32 MHz clocks
        extra = max(0, n * MULDIV[op] - 2 * c)
        mdx[func] = mdx.get(func, 0) + extra
        total_mdx += extra
    if not m.group(2).startswith('f2'):	# the 68882's opcodes: F2xx
        continue
    base = op.split('.')[0]
    if base.startswith('fb') or base.startswith('fdb'):
        clocks = 12
    else:
        clocks = CLOCKS.get(base, 50)
        size = op.split('.')[1] if '.' in op else 'x'
        if size in ('l', 'w', 'b'):
            clocks += INT_EXTRA
        elif '(' in args or '$' in args:
            clocks += MEM_EXTRA
    fpn[func] = fpn.get(func, 0) + n
    fpc[func] = fpc.get(func, 0) + n * clocks
    total_fp += n
    total_fpc += n * clocks

print('Hatari cycles %.0f, FPU instructions %.0f, 68882 clocks %.0f, long mul/div extra %.0f (each per %s)'
      % (total_cyc / frames, total_fp / frames, total_fpc / frames, total_mdx / frames,
         'frame' if frames != 1 else 'run'))
hat = total_cyc / frames / 16000.0
fpu = total_fpc / frames / 32000.0
md = total_mdx / frames / 32000.0
print('at 16 MHz in Hatari %.1f ms; the 68882 about %.1f ms more, the multiplies and divides %.1f: %.1f ms'
      % (hat, fpu, md, hat + fpu + md))
def ms(f):
    return (cyc[f] / 16000.0 + (fpc.get(f, 0) + mdx.get(f, 0)) / 32000.0) / frames
print('%-36s %10s %9s %10s %10s %7s' % ('function', 'cycles', 'fpu ins', '68882 clk', 'muldiv+', 'ms'))
for f in sorted(cyc, key=lambda f: -ms(f))[:top]:
    print('%-36s %10.0f %9.0f %10.0f %10.0f %7.2f' % (f, cyc[f] / frames, fpn.get(f, 0) / frames,
          fpc.get(f, 0) / frames, mdx.get(f, 0) / frames, ms(f)))
