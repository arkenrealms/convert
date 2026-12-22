#!/usr/bin/env python3
"""Manual oracle for arken_fmt_dbf_v1 (needs `pip install dbfread dbf pyogrio`; not run by CTest).

  dbf_oracle.py TEST_EXECUTABLE CORPUS_DIR SCRATCH_DIR

1. Every .dbf below CORPUS_DIR: our cells against dbfread's (same encoding), type by type.
2. Every table we could read: our dBASE III output read back by dbfread and by us.
3. Random tables: our output read by dbfread, dbf and GDAL; files written by dbf read by us.
"""
import collections, datetime, decimal, os, random, subprocess, sys
import dbf, dbfread
from dbfread.field_parser import FieldParser

TOOL, CORPUS, SCRATCH = sys.argv[1:4]
os.makedirs(SCRATCH, exist_ok=True)
D = decimal.Decimal


def unescape(s):
    out, i = [], 0
    while i < len(s):
        if s[i] == '\\':
            i += 1
            out.append({'t': '\t', 'n': '\n', 'r': '\r'}.get(s[i], s[i]))
        else:
            out.append(s[i])
        i += 1
    return ''.join(out)


def escape(s):
    return s.replace('\\', '\\\\').replace('\t', '\\t').replace('\n', '\\n').replace('\r', '\\r')


def ours(path, *extra):
    text = subprocess.run([TOOL, '--read', path, *extra], capture_output=True, check=True, timeout=120).stdout.decode()
    lines = text.split('\n')[:-1]
    if lines[0][0] == '!':
        return lines[0], None
    return lines[0], [[(c[0], unescape(c[1:])) for c in line.split('\t')] for line in lines[1:]]


class Parser(FieldParser):
    """dbfread's parser, but a value it cannot read becomes a marker instead of ending the file."""
    def parse(self, field, data):
        if field.type in 'MGPW07':
            return None
        try:
            return super().parse(field, data)
        except Exception:
            return ('unreadable', data)


def same(cell, value, field):
    kind, text = cell
    if isinstance(value, tuple):
        return kind in 'TE'
    if value is None or value == '':
        return kind == 'E'
    if isinstance(value, bool):
        return kind == 'B' and text == ('TRUE' if value else 'FALSE')
    if isinstance(value, (int, D)):
        return kind == 'N' and D(text) == D(value)
    if isinstance(value, float):
        return (kind == 'N' and float(text) == value) or (value != value and kind == 'T')
    if isinstance(value, datetime.datetime):
        return kind == 'D' and abs(datetime.datetime.fromisoformat(text) - value) < datetime.timedelta(milliseconds=1)
    if isinstance(value, datetime.date):
        return kind == 'D' and text == value.isoformat()
    if isinstance(value, str):
        cut = value.split('\0')[0].rstrip(' ')
        return text == cut and kind == ('T' if cut else 'E')
    return False


def compare(path, header, rows, encoding, counts, label):
    try:
        table = dbfread.DBF(path, encoding='ascii' if encoding == 'us-ascii' else encoding,
                            char_decode_errors='replace', ignore_missing_memofile=True, parserclass=Parser, raw=False)
        records = [list(r.values()) if len(r) == len(table.fields) else None for r in table]
    except Exception as e:
        counts['oracle_failed'] += 1
        print('  oracle failed', label, type(e).__name__, str(e)[:80])
        return
    if any(r is None for r in records):
        counts['oracle_duplicate_names'] += 1
        return
    fields = [f for f in table.fields if f.type != '0']
    keep = [i for i, f in enumerate(table.fields) if f.type != '0']
    if len(records) != len(rows) - 1 or len(fields) != len(rows[0]):
        counts['shape_differs'] += 1
        print('  shape differs', label, len(records), len(rows) - 1, len(fields), len(rows[0]), header)
        return
    bad = 0
    for r, (a, b) in enumerate(zip(rows[1:], records)):
        for c, i in enumerate(keep):
            f = fields[c]
            if f.type in 'MGPWQVO7' or (f.type == 'B' and f.length != 8):
                counts['cells_skipped'] += 1
                continue
            counts['cells'] += 1
            if not same(a[c], b[i], f):
                bad += 1
                if bad <= 3:
                    print('  differs', label, 'row', r, f.name, f.type, f.length, a[c], repr(b[i])[:80])
    counts['files_equal' if not bad else 'files_differ'] += 1


def corpus():
    counts, rejected, again = collections.Counter(), collections.Counter(), collections.Counter()
    out = os.path.join(SCRATCH, 'rewritten.dbf')
    for folder, _, names in sorted(os.walk(CORPUS)):
        for name in sorted(names):
            if not name.lower().endswith('.dbf'):
                continue
            path = os.path.join(folder, name)
            label = os.path.relpath(path, CORPUS)
            counts['files'] += 1
            header, rows = ours(path)
            if rows is None:
                rejected[header] += 1
                print('  rejected', label, header)
                continue
            counts['read'] += 1
            encoding = header[1:].split(' ')[0]
            for item in header.split(' ')[2:]:
                key, value = item.split('=')
                if value != '0' and key not in ('end', 'term'):
                    counts['files_with_' + key] += 1
            with open(path, 'rb') as f:
                version = f.read(1)[0]
            if version in (2, 4, 0x8c):
                counts['oracle_not_applicable'] += 1
            else:
                compare(path, header, rows, encoding, counts, label)
            source = os.path.join(SCRATCH, 'cells.txt')
            with open(source, 'w', encoding='utf-8', newline='') as f:
                f.writelines('\t'.join(k + escape(v) for k, v in row) + '\n' for row in rows)
            message = subprocess.run([TOOL, '--write', source, out], capture_output=True, check=True, timeout=120).stdout.decode()
            if message[0] == '!':
                counts['write_' + message.strip()] += 1
                continue
            header2, rows2 = ours(out)
            counts['rewritten'] += 1
            for a, b in zip(rows[1:], rows2[1:]):
                for x, y in zip(a, b):
                    equal = D(x[1]) == D(y[1]) if x[0] == y[0] == 'N' else x[1].rstrip(' ').replace('\0', ' ') == y[1]
                    if not equal and len(x[1].encode()) <= 254:
                        counts['rewritten_cells_differ'] += 1
            compare(out, header2, rows2, header2[1:].split(' ')[0], again, 'rewritten ' + label)
    print('corpus', dict(counts))
    print('rejected', dict(rejected))
    print('rewritten files against dbfread', dict(again))


def random_tables(rounds):
    import pyogrio
    rng = random.Random(7)
    pools = {'cp1252': 'abc XYZ-éüñ€', 'cp1251': 'abc Привет', 'cp437': 'abc éΘ░', 'cp850': 'abc ëÚ', 'cp1250': 'abc žłő', 'utf-8': 'aé日本😀'}
    done = collections.Counter()
    for i in range(rounds):
        page = rng.choice(list(pools))
        kinds = [rng.choice('TNBD') for _ in range(rng.randint(1, 12))]
        rows = [[('T', 'F%d' % c) for c in range(len(kinds))]]
        for _ in range(rng.randint(1, 30)):
            row = []
            for k in kinds:
                if rng.random() < .1:
                    row.append(('E', ''))
                elif k == 'T':
                    s = ''.join(rng.choice(pools[page]) for _ in range(rng.randint(1, 30))).rstrip()
                    row.append(('T', s) if s else ('E', ''))
                elif k == 'N':
                    row.append(('N', str(round(rng.uniform(-1e6, 1e6), rng.randint(0, 6))) if rng.random() < .5 else str(rng.randint(-10**9, 10**9))))
                elif k == 'B':
                    row.append(('B', rng.choice(['TRUE', 'FALSE'])))
                else:
                    row.append(('D', str(datetime.date.fromordinal(rng.randint(700000, 760000)))))
            rows.append(row)
        source, path = os.path.join(SCRATCH, 'random.txt'), os.path.join(SCRATCH, 'random.dbf')
        with open(source, 'w', encoding='utf-8') as f:
            f.writelines('\t'.join(k + escape(v) for k, v in row) + '\n' for row in rows)
        message = subprocess.run([TOOL, '--write', source, path, page], capture_output=True, check=True).stdout.decode()
        assert message[0] == '#', message
        header, back = ours(path)
        assert header.split(' ')[0] == '#' + page, header
        for a, b in zip(rows[1:], back[1:]):
            for x, y in zip(a, b):
                assert (D(x[1]) == D(y[1]) if x[0] == 'N' else x[1] == y[1]), (x, y)
        counts = collections.Counter()
        compare(path, header, back, page, counts, 'random %d' % i)
        assert counts['files_equal'] == 1, counts
        done['read by dbfread'] += 1
        # dbf (Ethan Furman): strict about headers and types; reads the code page from the header.
        with dbf.Table(path) as table:
            for record, row in zip(table, back[1:]):
                for value, (kind, text), k in zip(record, row, kinds):
                    if kind == 'E':
                        assert value is None or str(value).strip() == '' or value == dbf.Unknown or not value, value
                    elif kind == 'N':
                        assert abs(D(str(value)) - D(text)) < D('1e-6'), (value, text)
                    elif kind == 'B':
                        assert bool(value) == (text == 'TRUE')
                    elif kind == 'D':
                        assert str(value) == text, (value, text)
                    else:
                        assert value.rstrip() == text, (value, text)
        done['read by dbf'] += 1
        meta, _, _, columns = pyogrio.raw.read(path, read_geometry=False, encoding=page)
        for c, k in enumerate(kinds):
            for value, row in zip(columns[c], back[1:]):
                kind, text = row[c]
                if kind == 'N':
                    assert float(value) == float(text), (value, text)
                elif kind == 'T':
                    assert (value or '').strip() == text.strip(), (value, text)  # GDAL trims leading blanks too
                elif kind == 'D':
                    assert str(value)[:10] == text, (value, text)
        done['read by GDAL'] += 1
        # The other direction: a file written by dbf.
        if page == 'utf-8':
            continue
        other = os.path.join(SCRATCH, 'other.dbf')
        for version, spec in (('db3', 'c C(120); n N(18,4); f F(14,2); l L; d D'), ('vfp', 'c C(120); n N(18,4); i I; l L; d D; t T; y Y; b B')):
            if os.path.exists(other):
                os.remove(other)
            if version == 'db3':
                spec = spec.replace('f F(14,2)', 'f N(14,2)')
            table = dbf.Table(other, spec, codepage=page, dbf_type=version)
            table.open(dbf.READ_WRITE)
            expected = []
            for _ in range(5):
                text = ''.join(rng.choice(pools[page]) for _ in range(20)).strip()  # dbf strips both ends
                day = datetime.date.fromordinal(rng.randint(700000, 760000))
                when = datetime.datetime(day.year, day.month, day.day, rng.randint(0, 23), rng.randint(0, 59), rng.randint(0, 59))
                record = {'c': text, 'n': round(rng.uniform(-1e6, 1e6), 4), 'l': rng.random() < .5, 'd': day}
                if version == 'db3':
                    record['f'] = round(rng.uniform(-1e6, 1e6), 2)
                else:
                    record.update(i=rng.randint(-2**31, 2**31 - 1), t=when, y=D(rng.randint(-10**9, 10**9)) / 10000, b=rng.uniform(-1, 1))
                table.append(record)
                expected.append(record)
            table.close()
            header, rows = ours(other)
            assert header.split(' ')[0] == '#' + page, header
            names = [t[1].lower() for t in rows[0]]
            for record, row in zip(expected, rows[1:], strict=True):
                for name, (kind, text) in zip(names, row):
                    value = record[name]
                    if name in 'cdl':
                        want = value if name == 'c' else str(value).upper() if name == 'l' else str(value)
                        assert text == want, (name, text, want)
                    elif name == 't':
                        assert text == value.isoformat(), (text, value)
                    else:
                        assert float(text) == float(value), (name, text, value)
            done['written by dbf ' + version] += 1
    print('random', dict(done))


corpus()
random_tables(300)
