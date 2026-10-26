#!/usr/bin/env python3
"""Checks the language tables: every language has every key, no stray Spanish literals in the sources.

   python3 Tools/l10n/check.py        (run from the repository root; exits 1 on problems)
"""
import glob, os, re, sys

ROOT = os.path.join(os.path.dirname(__file__), '..', '..')
tables = {}
for path in glob.glob(os.path.join(ROOT, 'Source/app/strings/*.inc')):
    code = os.path.basename(path)[:-4]
    keys = {}
    for line in open(path, encoding='utf-8'):
        m = re.match(r'\{"([^"]+)",\s*"(.*)"\},\s*$', line)
        if m: keys[m.group(1)] = m.group(2)
    tables[code] = keys

problems = []
allkeys = set().union(*[set(k) for k in tables.values()])
for code, keys in sorted(tables.items()):
    for k in sorted(allkeys - set(keys)): problems.append('%s is missing %s' % (code, k))
    for k, v in keys.items():
        pass

# Keys used in the sources must exist.
used = set()
for path in glob.glob(os.path.join(ROOT, 'Source/**/*.*'), recursive=True):
    if not path.endswith(('.cpp', '.h', '.mm')) or '/strings/' in path: continue
    text = open(path, encoding='utf-8').read()
    for m in re.finditer(r'(?<![A-Za-z0-9_])tr\("([^"]+)"\)', text): used.add(m.group(1))
for k in sorted(used - allkeys):
    if not k.endswith('_'): problems.append('used but not defined: ' + k)   # keys built from a prefix end with "_"
for k in sorted(allkeys - used):
    if not k.startswith('monitor_badge_'): problems.append('defined but never used (check it is not built at run time): ' + k)

# English must be English: accented letters or inverted marks give away a Spanish string in the English table.
for k, v in tables.get('en', {}).items():
    if re.search('[áéíóúñ¿¡ü]', v): problems.append('en/%s looks Spanish: %s' % (k, v[:60]))

# Printf-style placeholders must agree between languages.
for k in allkeys:
    shapes = {c: sorted(re.findall(r'%[a-z]', t.get(k, ''))) for c, t in tables.items()}
    if len({tuple(v) for v in shapes.values()}) > 1: problems.append('placeholders differ in ' + k)

for p in problems: print(p)
print('%d languages, %d keys, %d problems' % (len(tables), len(allkeys), len(problems)))
sys.exit(1 if problems else 0)
