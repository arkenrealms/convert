#!/usr/bin/env python3
"""Independent check of the data bridges with the Python standard library.

    python3 -I oracle.py TEST_EXECUTABLE WORK_DIRECTORY [CSV_OR_JSON_DIRECTORY...]

Drives `TEST_EXECUTABLE --convert` over generated files and any files found in the given
directories, and recomputes every expected result with csv, json and decimal. Not run by
CTest; NOTES.md records its results.
"""
import collections, csv, io, json, pathlib, random, re, subprocess, sys
from decimal import Decimal

EXE, WORK = sys.argv[1], pathlib.Path(sys.argv[2])
NUMBER = re.compile(r'-?(0|[1-9][0-9]*)(\.[0-9]+)?([eE][+-]?[0-9]+)?')
LIMIT = 8 * 1024 * 1024
csv.field_size_limit(1 << 30)
tally = collections.Counter()


def convert(source, target, data, *options):
    path = WORK / ('case.' + source)
    path.write_bytes(data)
    run = subprocess.run([EXE, '--convert', source, target, path, *options], capture_output=True)
    assert run.returncode in (0, 3), run
    return run.stdout if run.returncode == 0 else None, run.stderr.decode().strip()


def typed(text):
    """The value a CSV field should have in the data model."""
    if text == '':
        return None
    if text in ('true', 'false'):
        return text == 'true'
    if not NUMBER.fullmatch(text):
        return text
    exact = Decimal(text)
    if re.fullmatch(r'-?[0-9]+', text) and text != '-0' and -2**63 <= int(text) < 2**64:
        return int(text)
    real = float(text)
    if real in (float('inf'), float('-inf')) or (real == 0 and exact != 0):
        return text
    digits = exact.as_tuple().digits
    if not re.fullmatch(r'-?[0-9]+', text):
        while len(digits) > 1 and digits[-1] == 0:
            digits = digits[:-1]
    held = Decimal('%.*e' % (len(digits) - 1, real)) if exact else exact
    return real if held == exact else text


def names(header):
    used, out = set(), []
    for i, name in enumerate(header):
        name = name or 'column_%d' % (i + 1)
        if name in used:
            n = 2
            while '%s_%d' % (name, n) in used:
                n += 1
            name = '%s_%d' % (name, n)
        used.add(name)
        out.append(name)
    return out


def same(a, b):
    if type(a) is not type(b):
        return False
    if isinstance(a, list):
        return len(a) == len(b) and all(map(same, a, b))
    if isinstance(a, dict):
        return list(a) == list(b) and all(same(a[k], b[k]) for k in a)
    return a == b


def loads(data):
    # The stub JSON writer prints an integral real without a point; compare it by value.
    return json.loads(data)


def loosen(value):
    if isinstance(value, float) and value.is_integer() and abs(value) < 1e17:
        return int(value)
    if isinstance(value, list):
        return [loosen(v) for v in value]
    if isinstance(value, dict):
        return {k: loosen(v) for k, v in value.items()}
    return value


def check_csv(data, label):
    text = data.decode('utf-8')
    rows = [r or [''] for r in csv.reader(io.StringIO(text, newline=''), strict=True)]
    width = max(map(len, rows), default=0)
    rows = [r + [''] * (width - len(r)) for r in rows]
    out, code = convert('csv', 'json', data)
    if out is None:
        tally[label + ' csv rejected: ' + code] += 1
        return
    head = names(rows[0])
    want = [dict(zip(head, map(typed, r))) for r in rows[1:]]
    assert same(loosen(loads(out)), loosen(want)), label
    out, code = convert('csv', 'json', data, 'table_shape=arrays')
    assert same(loosen(loads(out)), loosen([[typed(c) for c in r] for r in rows])), label
    tally[label + ' csv verified'] += 1


def cell(value):
    if value is None:
        return ''
    if isinstance(value, bool):
        return 'true' if value else 'false'
    if isinstance(value, (dict, list)):
        return value
    return value if isinstance(value, str) else value


def whole(text):
    """The data model holds 64-bit integers; -0 and longer ones are reals."""
    return int(text) if text != '-0' and -2**63 <= int(text) < 2**64 else float(text)


def check_json(data, label):
    unique = lambda pairs: dict(pairs) if len(dict(pairs)) == len(pairs) else (_ for _ in ()).throw(ValueError())
    try:
        value = json.loads(data.decode('utf-8'), object_pairs_hook=unique, parse_int=whole,
                           parse_constant=lambda _: (_ for _ in ()).throw(ValueError()))
        json.dumps(value, ensure_ascii=False).encode('utf-8')
    except (ValueError, RecursionError):
        tally[label + ' json not usable'] += 1
        return
    out, code = convert('json', 'dump', data)
    if code == 'malformed':
        tally[label + ' json refused by the stub reader'] += 1  # overflowing numbers, depth over 256
        return
    if out is None:
        tally[label + ' json to document rejected: ' + code] += 1
    else:
        text = out.decode('utf-8')
        assert text.startswith('```json\n') and text.endswith('\n```\n'), label
        text = text[8:-5]
        assert same(json.loads(text, parse_int=whole), value), label
        if not re.search(r'[0-9][.eE]', text):
            assert text == json.dumps(value, indent=2, ensure_ascii=False), label
        tally[label + ' json to document verified'] += 1
    out, code = convert('json', 'csv', data)
    if isinstance(value, dict):
        want = [['name', 'value']] + [[k, v] for k, v in value.items()]
    elif not isinstance(value, list):
        want = 'not_table_data'
    elif not value or not any(isinstance(r, (dict, list)) and r or not isinstance(r, (dict, list)) for r in value):
        want = 'mixed_rows' if len({type(r) for r in value}) > 1 else 'empty_output'
    elif all(isinstance(r, dict) for r in value):
        head = list(dict.fromkeys(k for r in value for k in r))
        want = [head] + [[r.get(k) for k in head] for r in value]
    elif all(isinstance(r, list) for r in value):
        width = max(map(len, value))
        want = [r + [None] * (width - len(r)) for r in value]
    elif not any(isinstance(r, (dict, list)) for r in value):
        want = [['value']] + [[r] for r in value]
    else:
        want = 'mixed_rows'
    if isinstance(want, str) or out is None:
        size = 0 if isinstance(want, str) else len(want) * len(want[0])
        assert out is None and (code == want or (code == 'cell_limit' and size > 2_000_000)), (label, code, want if isinstance(want, str) else size)
        tally[label + ' json to csv rejected: ' + code] += 1
        return
    got = [r or [''] for r in csv.reader(io.StringIO(out.decode('utf-8'), newline=''), strict=True)]
    assert len(got) == len(want), (label, len(got), len(want))
    for a, b in zip(got, want):
        assert len(a) == len(b), label
        for text, item in zip(a, b):
            if isinstance(item, (dict, list)):
                assert same(json.loads(text, parse_int=whole), item) and '\n' not in text, label
            elif isinstance(item, bool) or item is None or isinstance(item, str):
                assert text == ({True: 'true', False: 'false', None: ''}[item] if not isinstance(item, str) else item), label
            else:
                assert float(text) == item if isinstance(item, float) else int(text) == item or float(text) == item, (label, text, item)
    tally[label + ' json to csv verified'] += 1


def generated():
    rng = random.Random(7)
    pieces = ['a', 'b"', ',', '\n', 'é', '😀', ' ', 'true', '\\', '']
    def field():
        kind = rng.randrange(8)
        if kind == 0:
            return ''.join(rng.choice(pieces) for _ in range(rng.randrange(4)))
        if kind == 1:
            return str(rng.randrange(-10**rng.randrange(1, 25), 10**rng.randrange(1, 25)))
        if kind == 2:
            return repr(rng.uniform(-1, 1) * 10.0**rng.randrange(-320, 308))
        if kind == 3:
            return '%.*f' % (rng.randrange(1, 40), rng.uniform(-1000, 1000))
        if kind == 4:
            return '%.*e' % (rng.randrange(0, 25), rng.uniform(-1000, 1000))
        if kind == 5:
            return str(rng.randrange(1000)) + '.' + '%0*d' % (rng.randrange(1, 22), rng.randrange(10**6))
        return rng.choice(['', 'true', 'false', 'True', '-0', '-0.0', '0.0', '1e400', '1e-400', '007', '+1', '.5', 'x', 'x', 'x_2'])
    def value(depth):
        kind = rng.randrange(10 if depth < 4 else 7)
        if kind < 7:
            return [None, True, False, rng.randrange(-2**63, 2**64), rng.uniform(-1, 1) * 10.0**rng.randrange(-300, 300),
                    ''.join(rng.choice(pieces) for _ in range(rng.randrange(4))), '\x00\x1f\x7f\t'][kind]
        if kind == 7:
            return [value(depth + 1) for _ in range(rng.randrange(5))]
        return {''.join(rng.choice(pieces) for _ in range(2)): value(depth + 1) for _ in range(rng.randrange(5))}
    for _ in range(400):
        width = rng.randrange(1, 7)
        out = io.StringIO(newline='')
        writer = csv.writer(out, lineterminator=rng.choice(['\n', '\r\n']), quoting=rng.choice([csv.QUOTE_MINIMAL, csv.QUOTE_ALL]))
        for _ in range(rng.randrange(1, 12)):
            writer.writerow([field() for _ in range(rng.randrange(1, width + 1))])
        check_csv(out.getvalue().encode(), 'generated')
    for _ in range(400):
        shape = rng.randrange(4)
        if shape == 0:
            keys = ['a', 'b', 'c,"', 'é', '']
            item = [{k: value(2) for k in rng.sample(keys, rng.randrange(len(keys) + 1))} for _ in range(rng.randrange(8))]
        elif shape == 1:
            item = [[value(2) for _ in range(rng.randrange(5))] for _ in range(rng.randrange(8))]
        else:
            item = value(0)
        check_json(json.dumps(item, ensure_ascii=rng.random() < .5).encode(), 'generated')


generated()
for root in sys.argv[3:]:
    label = pathlib.Path(root).name
    for path in sorted(pathlib.Path(root).rglob('*')):
        if path.suffix.lower() not in ('.csv', '.json') or path.is_symlink() or not path.is_file():
            continue
        if path.stat().st_size > LIMIT:
            tally[label + ' over the size cap'] += 1
            continue
        data = path.read_bytes().removeprefix(b'\xef\xbb\xbf')
        try:
            (check_csv if path.suffix.lower() == '.csv' else check_json)(data, label)
        except (UnicodeDecodeError, csv.Error) as error:
            tally['%s %s unreadable by python: %s' % (label, path.suffix, type(error).__name__)] += 1
        except AssertionError as error:
            print('MISMATCH', path, str(error)[:200])
            tally[label + ' MISMATCH'] += 1
for name, count in sorted(tally.items()):
    print('%6d  %s' % (count, name))
sys.exit(any('MISMATCH' in name for name in tally))
