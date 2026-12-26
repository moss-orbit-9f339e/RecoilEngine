#!/usr/bin/env python3
"""Test only. Usage: compare.py DIR, where DIR holds results-<target>-<side>/ folders (side: master, branch).
Compares what the test game printed: master against branch on each target, and x86-64 against ARM64."""
import hashlib, sys
from pathlib import Path
root = Path(sys.argv[1]); TARGETS = ['amd64-linux', 'arm64-linux']; SIDES = ['master', 'branch']
def load(t, s):
    d = root / ('results-%s-%s' % (t, s)); out = {}
    for f in sorted(d.glob('*.txt')) if d.is_dir() else []:
        if f.name.startswith('warnings'): continue
        sec = {'status': [], 'sim': [], 'state': [], 'sum': [], 'log': []}
        for l in f.read_text().splitlines():
            if l.startswith('SJ sim'): sec['sim'].append(l)
            elif l.startswith('SJ state'): sec['state'].append(l)
            elif l.startswith('SJ sum'): sec['sum'].append(l)
            elif l.startswith(('EXIT', 'SJ END')) or 'could not load model' in l or 'LUA_ERR' in l or 'MoveClass' in l: sec['status'].append(l)
            else: sec['log'].append(l)
        out[f.stem] = sec
    return out
def h(lines): return '%d:%s' % (len(lines), hashlib.md5('\n'.join(lines).encode()).hexdigest()[:10])
data = {(t, s): load(t, s) for t in TARGETS for s in SIDES}
variants = sorted({v for d in data.values() for v in d})
bad = []
print('lines:md5 of each part\n')
for v in variants:
    print('==', v)
    for t in TARGETS:
        for s in SIDES:
            r = data[(t, s)].get(v)
            print('  %-12s %-7s' % (t, s), ' '.join('%s %s' % (k, h(r[k])) for k in ('status', 'sim', 'state', 'sum', 'log')) if r else 'MISSING')
            if r: print('      ', *r['status'], sep=' | ')
            if r and v == 'main' and not any(' n=27 ' in l for l in r['state']): bad.append((t, s, 'main: not all 27 units'))
print('\n== master against branch, per target')
for t in TARGETS:
    for v in variants:
        a, b = data[(t, 'master')].get(v), data[(t, 'branch')].get(v)
        if not a or not b: print(' ', t, v, 'MISSING'); bad.append((t, v, 'missing')); continue
        if v == 'noasset':
            ok = any(l.startswith('SJ END') for l in a['status']) and any('could not load model' in l and 'noasset' in l for l in b['status']) and not b['sim']
            print(' ', t, v, 'as expected: master loads it, branch refuses it' if ok else 'NOT AS EXPECTED')
            if not ok: bad.append((t, v, 'noasset'))
            continue
        diff = [k for k in ('status', 'sim', 'state', 'sum') if a[k] != b[k]]
        done = any(l.startswith('SJ END') for l in a['status'])
        print(' ', t, v, ('equal' if not diff else 'DIFFERENT: ' + ','.join(diff)) + ('' if done else ' (the run did not reach its end on master)') + ('' if a['log'] == b['log'] else ' (other log lines differ)'))
        if diff: bad.append((t, v, diff))
        for k in diff:
            for x, y in zip(a[k], b[k]):
                if x != y: print('     master:', x[:300]); print('     branch:', y[:300]); break
print('\n== x86-64 against ARM64 (reported only)')
for s in SIDES:
    for v in variants:
        a, b = data[('amd64-linux', s)].get(v), data[('arm64-linux', s)].get(v)
        if not a or not b: print(' ', s, v, 'MISSING'); continue
        diff = [k for k in ('status', 'sim', 'state', 'sum') if a[k] != b[k]]
        print(' ', s, v, 'equal' if not diff else 'different: ' + ','.join(diff))
        for k in diff:
            for x, y in zip(a[k], b[k]):
                if x != y: print('     x86-64:', x[:300]); print('     ARM64: ', y[:300]); break
print('\n== compiler warnings in GLTFParser.cpp, fastgltf, simdjson, simdutf (engine-headless)')
for t in TARGETS:
    w = {}
    for s in SIDES:
        f = root / ('results-%s-%s' % (t, s)) / 'warnings-headless.txt'
        w[s] = sorted(set(f.read_text().splitlines())) if f.exists() else None
        print(' ', t, s, 'MISSING' if w[s] is None else '%d different lines' % len(w[s]))
    if w['master'] is not None and w['branch'] is not None:
        new = [l for l in w['branch'] if l not in w['master']]
        print(' ', t, 'new on branch: %d' % len(new)); print(*('     ' + l[:300] for l in new[:40]), sep='\n')
    f = root / ('results-%s-branch' % t) / 'warnings-legacy.txt'
    if f.exists(): print(' ', t, 'engine-legacy on branch: %d different lines' % len(set(f.read_text().splitlines())))
print('\nRESULT', 'FAILED %r' % bad if bad else 'master and branch agree')
sys.exit(1 if bad else 0)
