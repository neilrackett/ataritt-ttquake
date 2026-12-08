# Copyright (C) 2026 Neil Rackett
# SPDX-License-Identifier: GPL-3.0-or-later

"""fpcc.py [OBJ...]

Lists each branch on the 68882's condition codes (fbcc) that follows a call
with no FPU instruction between: in the objects given, or build/*.o.

GCC 13 compares a float that a function returned in d0, and has stored with
move.l, by branching on whatever the 68882 last tested, without testing the
float (Mod_LoadPlanes, model.c). Test such a float's bits (Q_FORDER,
mathlib.h) instead. Runs objdump through stcmd.
"""
import glob, os, re, subprocess, sys

func_re = re.compile(r'^[0-9a-f]+ <(.*)>:')
insn_re = re.compile(r'^\s+([0-9a-f]+):\s+(\S+)\s*(.*)$')


def scan(obj):
    env = dict(os.environ, STCMD_NO_TTY='1')
    dis = subprocess.run(['stcmd', 'm68k-atari-mintelf-objdump', '-d',
                          '--no-show-raw-insn', obj], env=env,
                         capture_output=True, text=True).stdout
    func, insns = None, []
    for line in dis.splitlines() + ['0 <>:']:
        m = func_re.match(line)
        if m:
            for i, (addr, op, _) in enumerate(insns):
                if not op.startswith('fb'):
                    continue
                for _, op2, args in reversed(insns[max(0, i - 12):i]):
                    if op2.startswith('fmovel') and '%fpcr' in args:
                        continue
                    if op2.startswith('f'):
                        break
                    if op2 == 'jsr' or op2.startswith('bsr'):
                        print('%s %s %s: %s' % (os.path.basename(obj), func,
                                                addr, op))
                        break
            func, insns = m.group(1), []
            continue
        m = insn_re.match(line)
        if m:
            insns.append(m.groups())


for obj in sys.argv[1:] or sorted(glob.glob('build/*.o')):
    scan(obj)
