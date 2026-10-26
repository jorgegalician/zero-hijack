#!/usr/bin/env python3
"""One-off conversion of tr("es", "en") pairs to key-based strings.

Reads every tr(<es>, <en>) call in Source/, assigns each distinct pair a key, rewrites the call to tr("key"), and writes the
two language tables Source/app/strings/{es,en}.inc. After this, new text is added by hand to the tables
(Tools/l10n/check.py verifies that every language has every key). Run from the repository root.
"""
import hashlib, os, re, sys

ROOT = os.path.join(os.path.dirname(__file__), '..', '..')
SRC = os.path.join(ROOT, 'Source')

def parse_literal(s, i):
    """Parse one or more adjacent C string literals starting at s[i]; returns (raw_contents, end_index) or None."""
    parts = []
    n = len(s)
    while True:
        while i < n and s[i] in ' \t\r\n': i += 1
        if i < n and s[i] == '"':
            j = i + 1
            while j < n and s[j] != '"':
                j += 2 if s[j] == '\\' else 1
            if j >= n: return None
            parts.append(s[i + 1:j])
            i = j + 1
        else:
            break
    if not parts: return None
    return ''.join(parts), i

def skip_ws(s, i):
    while i < len(s) and s[i] in ' \t\r\n': i += 1
    return i

def unescape(raw):
    out = bytearray()
    i = 0
    b = raw
    while i < len(b):
        c = b[i]
        if c == '\\' and i + 1 < len(b):
            d = b[i + 1]
            if d == 'x':
                j = i + 2
                while j < len(b) and b[j] in '0123456789abcdefABCDEF' and j < i + 4: j += 1
                out.append(int(b[i + 2:j], 16)); i = j; continue
            out += {'n': b'\n', 't': b'\t', '"': b'"', '\\': b'\\', "'": b"'"}.get(d, d.encode()); i += 2; continue
        out += c.encode('utf-8'); i += 1
    return out.decode('utf-8', errors='replace')

def slug(text):
    t = unescape(text).lower()
    t = re.sub(r'[^a-z0-9]+', ' ', t).strip()
    words = t.split()[:5]
    s = '_'.join(words)[:32].strip('_')
    return s or 'text'

pairs = {}      # (es_raw, en_raw) -> key
used = {}
files = []
for dp, _, fns in os.walk(SRC):
    for fn in fns:
        if fn.endswith(('.cpp', '.h', '.mm')): files.append(os.path.join(dp, fn))

failed = []
for path in sorted(files):
    if path.endswith('Text.h') or '/strings/' in path: continue
    s = open(path, encoding='utf-8').read()
    out = []
    pos = 0
    changed = False
    for m in re.finditer(r'(?<![A-Za-z0-9_])tr\(', s):
        if m.start() < pos: continue
        i = m.end()
        a = parse_literal(s, i)
        if not a: failed.append((path, s[m.start():m.start() + 80].replace('\n', ' '))); continue
        j = skip_ws(s, a[1])
        if j >= len(s) or s[j] != ',': failed.append((path, s[m.start():m.start() + 80].replace('\n', ' '))); continue
        b = parse_literal(s, j + 1)
        if not b: failed.append((path, s[m.start():m.start() + 80].replace('\n', ' '))); continue
        k = skip_ws(s, b[1])
        if k >= len(s) or s[k] != ')': failed.append((path, s[m.start():m.start() + 80].replace('\n', ' '))); continue
        es, en = a[0], b[0]
        key = pairs.get((es, en))
        if not key:
            h = hashlib.sha1((es + '\0' + en).encode('utf-8')).hexdigest()[:4]
            key = slug(en) + '_' + h
            assert key not in used, key
            used[key] = (es, en)
            pairs[(es, en)] = key
        out.append(s[pos:m.start()])
        out.append('tr("%s")' % key)
        pos = k + 1
        changed = True
    out.append(s[pos:])
    if changed: open(path, 'w', encoding='utf-8').write(''.join(out))

if failed:
    print('NOT CONVERTED (handle by hand):')
    for f in failed: print('  ', os.path.relpath(f[0], ROOT), '|', f[1])

os.makedirs(os.path.join(SRC, 'app', 'strings'), exist_ok=True)
for lang, idx in (('es', 0), ('en', 1)):
    with open(os.path.join(SRC, 'app', 'strings', lang + '.inc'), 'w', encoding='utf-8') as f:
        f.write('// Generated once by Tools/l10n/convert.py; edited by hand from here on. One {"key", "text"} per line.\n')
        f.write('// Keep the keys identical in every language file (Tools/l10n/check.py).\n')
        for key in sorted(used):
            f.write('{"%s", "%s"},\n' % (key, used[key][idx]))
print('%d strings, %d call sites file(s) changed' % (len(used), len(files)))
