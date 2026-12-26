#!/usr/bin/env python3
"""Test only. Usage: collect.py RUNDIR RESULTDIR. Takes the lines of the test out of each run's log, without time stamps."""
import re, sys
from pathlib import Path
runs = Path(sys.argv[1]); res = Path(sys.argv[2]); res.mkdir(parents=True, exist_ok=True)
KEEP = re.compile(r'SJ (sim|state|sum|END)|could not load model|Error loading|FATAL|[Cc]rash|Segmentation|GLTF|CREATE FAILED|forced quit|LUA_ERR|MoveClass')
for d in sorted(p for p in runs.iterdir() if p.is_dir()):
    log = d / 'infolog.txt'
    text = log.read_text(errors='replace') if log.exists() else ''
    if not text and (d / 'stdout.txt').exists(): text = (d / 'stdout.txt').read_text(errors='replace')
    lines = ['EXIT ' + ((d / 'exit.txt').read_text().strip() if (d / 'exit.txt').exists() else 'none')]
    for l in text.splitlines():
        l = re.sub(r'^(\[[^\]]*\])+ ?', '', l)          # [t=..][f=..]
        l = re.sub(r'0x[0-9a-fA-F]+', '0x', l)
        if KEEP.search(l): lines.append(l.rstrip())
    (res / (d.name + '.txt')).write_text('\n'.join(lines) + '\n')
    n = lambda k: sum(1 for l in lines if l.startswith('SJ ' + k))
    units = [l.split()[3] for l in lines if l.startswith('SJ state')]
    print(d.name, lines[0], 'units', units[-1] if units else '-', 'sim', n('sim'), 'state', n('state'), 'sum', n('sum'), 'end', n('END'))
    if not n('END'): print('  last lines:', *text.splitlines()[-12:], sep='\n    ')
