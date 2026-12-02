"""Shader audit (2026-11-04): fxc 10.0.26100 miscompiled a constant-buffer read indexed by a register in CSGameBlades.

Usage: python -I tools/shader_index_audit.py <repo> <fxc.exe> <output folder for the listings>

Compile every shader entry (from each file's '// entries:' line) and list dynamically indexed constant-buffer reads whose
index register was last written by something that is not an index computation (a load, math on floats...)."""
import os
import re
import subprocess
import sys

root, fxc, out = sys.argv[1], sys.argv[2], sys.argv[3]
shaders = os.path.join(root, 'shaders')
ok_writers = re.compile(r'^(mov|iadd|imad|imul|ishl|ushr|and|ftou|ftoi|umin|umax|imin|imax|movc|uaddc|bfi|ubfe|ibfe)\b')
for name in sorted(os.listdir(shaders)):
    if not name.endswith('.hlsl'):
        continue
    first = open(os.path.join(shaders, name), encoding='utf-8').readline()
    m = re.match(r'//\s*entries:\s*(.*)', first)
    if not m:
        continue
    for item in m.group(1).split():
        kind, _, rest = item.partition(':')
        entry = rest.split('=')[0]
        profile = {'cs': 'cs_5_0', 'ps': 'ps_5_0', 'vs': 'vs_5_0'}.get(kind)
        if not profile:
            continue
        asm = os.path.join(out, f'{name}_{entry}.asm')
        r = subprocess.run([fxc, '/nologo', '/T', profile, '/E', entry, '/I', shaders, '/Fc', asm, os.path.join(shaders, name)],
                           capture_output=True, text=True)
        if r.returncode != 0:
            print(f'{name}:{entry} compile failed: {r.stderr[:200]}')
            continue
        lines = open(asm, encoding='utf-8').read().splitlines()
        bad = []
        uses = 0
        for i, l in enumerate(lines):
            for cb, reg in re.findall(r'(cb\d+)\[(r\d+\.\w) \+ \d+\]', l):
                uses += 1
                rr, comp = reg.split('.')
                for j in range(i - 1, -1, -1):
                    w = re.match(r'\s*([a-z_0-9]+)(?:\([^)]*\))*\s+(r\d+)\.(\w+),', lines[j])
                    if w and w.group(2) == rr and comp in w.group(3):
                        if not ok_writers.match(w.group(1)):
                            bad.append(f'line {i+1} {cb}[{reg}]: written by "{lines[j].strip()[:90]}"')
                        break
        print(f'{name}:{entry}: {uses} indexed reads' + ('' if not bad else f', SUSPECT {len(bad)}'))
        for b in bad[:6]:
            print('   ', b)
