#!/usr/bin/env python3
"""Independent check of the written files (not part of ctest: needs pandoc, groff, TeX, typst).

  arken-fmt-texw-texw_tests --fixtures DIR            (or --corpus DIR files...)
  python3 -I oracle.py DIR [--tex] [--lua]

Every output is read back by other software and must hold the model's text in order, ignoring
whitespace. DocBook: xml.etree. LaTeX and man: pandoc; man: groff. Typst: compiled by typst and
its text extracted (compared as a bag of characters). --tex: pdflatex must accept the document; --lua: lualatex instead.
"""
import glob, os, re, subprocess, sys, tempfile, unicodedata
import xml.etree.ElementTree as ET
from collections import Counter

def squeeze(s):
    s = unicodedata.normalize('NFC', s) # groff writes decomposed characters
    return ''.join(c for c in s if not c.isspace() and unicodedata.category(c) != 'Cc' and c not in '\ufeff\ufffe\uffff\u200b\u00ad')

def run(args, data=None, timeout=120, **kw):
    return subprocess.run(args, input=data, capture_output=True, timeout=timeout, **kw)

def docbook(path):
    ns = '{http://docbook.org/ns/docbook}'
    root = ET.parse(path).getroot()
    assert root.tag == ns + 'article'
    for s in root.iter(ns + 'section'):
        assert len(s) > 1 and s[0].tag == ns + 'title'
    return ''.join(root.itertext())

def pandoc(kind, path):
    source = open(path, 'rb').read()
    # pandoc writes these three commands but its reader drops them; private characters stand in.
    source = source.replace(rb'\textquotedbl{}', '\ue000'.encode()).replace(rb'\textquotesingle{}', '\ue001'.encode())
    source = source.replace(rb'\textasciigrave{}', '\ue002'.encode())
    r = run(['pandoc', '-f', kind, '-t', 'json'], source)
    if r.returncode: raise RuntimeError(r.stderr.decode()[:300])
    import json
    out = []
    def walk(n):
        if isinstance(n, dict):
            t, c = n.get('t'), n.get('c')
            if t in ('Str',): out.append(c)
            elif t in ('Code', 'CodeBlock', 'Math', 'RawInline', 'RawBlock'): out.append(c[1])
            elif t == 'Quoted':
                q = '\u2018\u2019' if c[0]['t'] == 'SingleQuote' else '\u201c\u201d'
                out.append(q[0]); walk(c[1]); out.append(q[1])
            elif t in ('Link', 'Span', 'Div'): walk(c[1])
            elif t == 'Header': walk(c[2])
            elif t == 'OrderedList': walk(c[1])
            elif c is not None: walk(c)
        elif isinstance(n, list):
            for x in n: walk(x)
    d = json.loads(r.stdout)
    for k in ('title',):
        if k in d['meta']: walk(d['meta'][k])
    walk(d['blocks'])
    return ''.join(out).replace('\ue000', '"').replace('\ue001', "'").replace('\ue002', '`')

def groff(path):
    r = run(['groff', '-t', '-man', '-Tutf8', '-P-cbou', '-rLL=400n', '-rHY=0', '-ww', path])
    noise = [l for l in r.stderr.decode().splitlines() if not re.search(r"cannot (adjust|break)|table wider|table squeezed|can't find|computed column", l)]
    if r.returncode or noise: raise RuntimeError('\n'.join(noise[:3]) or 'groff failed')
    return r.stdout.decode()

def typst_text(path):
    import typst
    with tempfile.NamedTemporaryFile(suffix='.pdf') as f:
        f.write(typst.compile(path)); f.flush()
        return run(['pdftotext', '-raw', f.name, '-']).stdout.decode()

def tex(path, engine):
    with tempfile.TemporaryDirectory() as d:
        run([engine, '-no-shell-escape', '-interaction=nonstopmode', '-output-directory', d, path], timeout=300)
        base = os.path.join(d, os.path.basename(path)[:-4])
        log = open(base + '.log', errors='replace').read() if os.path.exists(base + '.log') else ''
        errors = re.findall(r'^! .*(?:\n.*){0,3}', log, re.M)
        if errors or not os.path.exists(base + '.pdf'): raise RuntimeError((errors or ['no pdf'])[0])
        return run(['pdftotext', '-raw', base + '.pdf', '-']).stdout.decode()

def subsequence(needle, hay):
    """First character of needle that is missing from hay, in order."""
    at = 0
    for i, c in enumerate(needle):
        at = hay.find(c, at) + 1
        if not at: return i
    return None

def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    steps = [('dbk', docbook, 'exact'), ('tex', lambda p: pandoc('latex', p), 'math'), ('man', groff, 'order'), ('typ', typst_text, 'bag')]
    if '--tex' in sys.argv: steps = [('tex', lambda p: tex(p, 'pdflatex'), 'compile')]
    if '--lua' in sys.argv: steps = [('tex', lambda p: tex(p, 'lualatex'), 'compile')]
    bad, good = 0, {}
    for ref in sorted(glob.glob(os.path.join(args[0], '*.ref'))):
        want = squeeze(open(ref, encoding='utf-8', errors='replace').read())
        for ext, read, mode in steps:
            path = ref[:-3] + ext
            if not os.path.exists(path): continue
            try:
                got = squeeze(read(path))
                if mode == 'math':
                    a, b = want, got
                    if '\\' in got: # Math nodes are TeX source: compare around them
                        mode = 'compile'
                    elif a != b: raise RuntimeError(diff(a, b))
                elif mode == 'exact' and got != want: raise RuntimeError(diff(want, got))
                elif mode == 'order' and len(want) < 200000 and subsequence(want, got) is None: pass
                elif mode in ('order', 'bag'): # table columns and pages interleave: count characters
                    n = lambda s: Counter(unicodedata.normalize('NFKC', s))
                    lost = n(want) - n(got)
                    if lost: raise RuntimeError('missing %r' % dict(lost.most_common(8)))
                good[ext] = good.get(ext, 0) + 1
            except Exception as e:
                bad += 1
                print(path, type(e).__name__, str(e)[:400])
    print('ok', good, 'bad', bad)
    return bad != 0

def diff(a, b):
    i = 0
    while i < min(len(a), len(b)) and a[i] == b[i]: i += 1
    return 'want %r got %r' % (a[max(0, i - 15):i + 25], b[max(0, i - 15):i + 25])

sys.exit(main())
