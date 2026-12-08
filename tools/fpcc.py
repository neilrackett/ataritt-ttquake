# Copyright (C) 2026 Neil Rackett
# SPDX-License-Identifier: GPL-3.0-or-later

"""fpcc.py [OBJ...]

Lists each branch on the 68882's condition codes (fbcc) that no FPU
instruction comes before: after a call, or at the start of its function
or of the 12 instructions looked back over. In the objects given, or
build/*.o.

GCC 13 compares a float it has in d0, and has stored with move.l, by
branching on whatever the 68882 last tested, without testing the float:
one that a function returned (Mod_LoadPlanes, model.c), or that it put
together in d0 itself, as a byte swap does. Test such a float's bits
(Q_FORDER, mathlib.h) instead. A branch or jump between stops the look
back, as the fbcc may be reached from elsewhere. Runs objdump through
stcmd.
"""
import glob, os, re, subprocess, sys

func_re = re.compile(r'^[0-9a-f]+ <(.*)>:')
insn_re = re.compile(r'^\s+([0-9a-f]+):\s+(\S+)\s*(.*)$')


def untested(insns, i):
    """Why the fbcc at insns[i] is untested, or None."""
    for _, op, args in reversed(insns[max(0, i - 12):i]):
        if op.startswith('fmovel') and '%fpcr' in args:
            continue
        if op.startswith('f'):
            return None
        if op == 'jsr' or op.startswith('bsr'):
            return 'after a call'
        if op[0] in 'bj' or op.startswith('rt') or op.startswith('db'):
            return None
    return 'no test before it'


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
                why = op.startswith('fb') and untested(insns, i)
                if why:
                    print('%s %s %s: %s, %s' % (os.path.basename(obj), func,
                                                addr, op, why))
            func, insns = m.group(1), []
            continue
        m = insn_re.match(line)
        if m:
            insns.append(m.groups())


for obj in sys.argv[1:] or sorted(glob.glob('build/*.o')):
    scan(obj)
