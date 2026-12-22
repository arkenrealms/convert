"""Independent oracle for arken_fmt_avro_v1 (test only): fastavro writes and reads.

oracle.py fixtures OUT       write fixture files plus the dump of what fastavro reads back
oracle.py corpus ROOT OUT    dump what fastavro reads from every *.avro file below ROOT
OUT/manifest holds lines "<status>\t<file>\t<dump file or reason>"; status is ok, error or
rejected:<code> (a file this capsule must refuse with that code). Exit 77: fastavro is missing.
"""
import datetime, decimal, io, math, os, random, struct, sys, uuid, zlib
try:
    import fastavro
except ImportError:
    print("fastavro is not installed (pip install fastavro cramjam)")
    sys.exit(77)

UTC = datetime.timezone.utc


class Stamp(str):
    """Timestamp text for values that Python's datetime cannot hold."""


def nanos(suffix):
    def read(data, writer=None, reader=None):
        base = datetime.datetime(1970, 1, 1) + datetime.timedelta(seconds=data // 10**9)
        fraction = data % 10**9
        return Stamp(base.isoformat() + ((".%09d" % fraction).rstrip("0") if fraction else "") + suffix)
    return read


def duration(data, writer=None, reader=None):
    months, days, millis = struct.unpack("<III", data)
    time = "T%d%sS" % (millis // 1000, ".%03d" % (millis % 1000) if millis % 1000 else "") if millis or not (months or days) else ""
    return "P" + ("%dM" % months if months else "") + ("%dD" % days if days else "") + time


def lenient(read):  # values outside datetime's range stay integers, as in the capsule
    def wrapped(data, writer=None, reader=None):
        try: return read(data, writer, reader)
        except (OverflowError, ValueError): return data
    return wrapped


readers = fastavro.read.LOGICAL_READERS
for key in list(readers):
    if "time" in key or "date" in key: readers[key] = lenient(readers[key])
readers["long-timestamp-nanos"], readers["long-local-timestamp-nanos"] = nanos("Z"), nanos("")
readers["fixed-duration"] = duration


def text(s):
    return "%d:%s" % (len(s.encode("utf-8")), s)


def clock(t):
    s = t.strftime("%H:%M:%S")
    return s + (".%06d" % t.microsecond).rstrip("0") if t.microsecond else s


def dump(v):
    if v is None: return "n;"
    if isinstance(v, bool): return "b1;" if v else "b0;"
    if isinstance(v, int): return "i%d;" % v
    if isinstance(v, float): return "rnan;" if math.isnan(v) else "r%s;" % struct.pack(">d", v).hex()
    if isinstance(v, Stamp): return "t%s;" % v
    if isinstance(v, str): return "s" + text(v)
    if isinstance(v, bytes): return "x%s;" % v.hex()
    if isinstance(v, decimal.Decimal): return "s" + text(format(v, "f"))
    if isinstance(v, uuid.UUID): return "s" + text(str(v))
    if isinstance(v, datetime.datetime):
        return "t%04d-%02d-%02dT%s%s;" % (v.year, v.month, v.day, clock(v), "Z" if v.tzinfo else "")
    if isinstance(v, datetime.date): return "t%04d-%02d-%02d;" % (v.year, v.month, v.day)
    if isinstance(v, datetime.time): return "t%s;" % clock(v)
    if isinstance(v, dict): return "{" + "".join(text(k) + dump(x) for k, x in v.items()) + "}"
    if isinstance(v, (list, tuple)): return "[" + "".join(dump(x) for x in v) + "]"
    raise TypeError(type(v).__name__)


class Out:
    def __init__(self, root):
        self.root, self.lines, self.count = root, [], 0
        os.makedirs(root, exist_ok=True)

    def add(self, status, path, note):
        self.lines.append("\t".join([status, path, note.replace("\t", " ").replace("\n", " ")[:200]]))

    def compare(self, path, status="ok"):
        try:
            with open(path, "rb") as f:
                got = dump(list(fastavro.reader(f)))
        except Exception as e:  # the oracle refuses the file: the capsule is only run on it
            self.add("error", path, type(e).__name__ + ": " + str(e))
            return
        name = os.path.join(self.root, "%d.dump" % self.count)
        self.count += 1
        with open(name, "wb") as f: f.write(got.encode("utf-8"))
        self.add(status, path, name)

    def close(self):
        with open(os.path.join(self.root, "manifest"), "w") as f: f.write("\n".join(self.lines) + "\n")


class Generator:
    """Random schemas with matching data."""

    def __init__(self, seed):
        self.r, self.names = random.Random(seed), 0

    def name(self, prefix):
        self.names += 1
        return "%s%d" % (prefix, self.names)

    def scalar(self):
        r = self.r
        k = r.randrange(17)
        pick = lambda seq: seq[r.randrange(len(seq))]
        if k == 0: return "null", lambda: None
        if k == 1: return "boolean", lambda: r.random() < 0.5
        if k == 2: return "int", lambda: pick([0, -1, 2**31 - 1, -2**31, r.randrange(-1000, 1000)])
        if k == 3: return "long", lambda: pick([0, -1, 2**63 - 1, -2**63, r.randrange(-2**40, 2**40)])
        if k == 4: return "float", lambda: pick([0.0, -0.0, math.inf, math.nan, r.uniform(-9, 9), 1e-40])
        if k == 5: return "double", lambda: pick([0.0, -math.inf, math.nan, r.uniform(-1e300, 1e300), 5e-324])
        if k == 6: return "bytes", lambda: r.randbytes(r.randrange(40))
        if k == 7: return "string", lambda: "".join(pick("ab \u00e9\u4e2d\U0001f600\n\"\\") for _ in range(r.randrange(30)))
        if k == 8:
            symbols = ["S%d" % i for i in range(1 + r.randrange(200))]
            return {"type": "enum", "name": self.name("E"), "symbols": symbols}, lambda: pick(symbols)
        if k == 9:
            size = 1 + r.randrange(20)
            return {"type": "fixed", "name": self.name("F"), "size": size}, lambda: r.randbytes(size)
        if k == 10:
            p = 1 + r.randrange(60); s = r.randrange(p + 1)
            t = {"type": "bytes", "logicalType": "decimal", "precision": p, "scale": s}
            if r.random() < 0.5: t.update(type="fixed", name=self.name("D"), size=26)
            return t, lambda: decimal.Decimal((r.randrange(2), tuple(int(c) for c in str(r.randrange(10 ** r.randrange(1, p + 1)))), -s))
        if k == 11: return {"type": "string", "logicalType": "uuid"}, lambda: uuid.UUID(bytes=r.randbytes(16))
        if k == 12: return {"type": "int", "logicalType": "date"}, lambda: datetime.date.fromordinal(1 + r.randrange(datetime.date.max.toordinal()))
        if k == 13:
            return pick([({"type": "int", "logicalType": "time-millis"}, lambda: datetime.time(r.randrange(24), r.randrange(60), r.randrange(60), 1000 * r.randrange(1000))),
                ({"type": "long", "logicalType": "time-micros"}, lambda: datetime.time(r.randrange(24), r.randrange(60), r.randrange(60), r.randrange(10**6)))])
        local = k == 16
        unit = 1000 if k == 14 else 1
        epoch = datetime.datetime(1970, 1, 1, tzinfo=None if local else UTC)
        kind = ("local-" if local else "") + ("timestamp-millis" if unit == 1000 else "timestamp-micros")
        return {"type": "long", "logicalType": kind}, lambda: epoch + datetime.timedelta(
            days=r.randrange(-700000, 2900000), seconds=r.randrange(86400), microseconds=unit * r.randrange(10**6 // unit))

    def any(self, depth, union=True):
        r = self.r
        k = r.randrange(10) if depth else 0
        if k < 4: return self.scalar()
        if k == 4:
            t, g = self.any(depth - 1)
            return {"type": "array", "items": t}, lambda: [g() for _ in range(r.randrange(5))]
        if k == 5:
            t, g = self.any(depth - 1)
            return {"type": "map", "values": t}, lambda: {"k%d" % r.randrange(1000): g() for _ in range(r.randrange(5))}
        if k < 8 and union:
            t, g = self.any(depth - 1, False)
            if t == "null": return ["null"], g
            order = r.random() < 0.5
            return (["null", t] if order else [t, "null"]), lambda: None if r.random() < 0.4 else g()
        return self.record(depth - 1)

    def record(self, depth):
        name = self.name("R")
        fields = [("f%d" % i,) + self.any(depth) for i in range(1 + self.r.randrange(6))]
        return ({"type": "record", "name": name, "namespace": "n%d" % self.r.randrange(3), "fields": [{"name": n, "type": t} for n, t, _ in fields]},
            lambda: {n: g() for n, _, g in fields})


def fixtures(out):
    codecs = ["null", "deflate", "snappy"]
    def write(name, schema, records, codec, **kw):
        path = os.path.join(out.root, name + "-" + codec + ".avro")
        with open(path, "wb") as f: fastavro.writer(f, schema, records, codec=codec, **kw)
        return path
    for seed in range(120):
        g = Generator(seed)
        schema, make = g.record(3)
        records = [make() for _ in range(g.r.choice([0, 1, 7, 60]))]
        for codec in codecs:
            out.compare(write("random%03d" % seed, schema, records, codec, sync_interval=g.r.choice([1, 200, 16000])))
    # Several branches, recursion, other roots, and blocks far larger than the first buffer.
    union = {"type": "record", "name": "U", "fields": [{"name": "v", "type": ["null", "long", "string", "boolean", {"type": "array", "items": "double"}, {"type": "record", "name": "P", "fields": [{"name": "z", "type": "int"}]}]}]}
    values = [None, 5, "x", True, [1.5, 2.5], {"z": 3}]
    tree = {"type": "record", "name": "Node", "fields": [{"name": "label", "type": "string"}, {"name": "children", "type": {"type": "array", "items": "Node"}}]}
    node = {"label": "leaf", "children": []}
    for i in range(40): node = {"label": "n%d" % i, "children": [node, {"label": "side", "children": []}]}
    rows = {"type": "record", "name": "Row", "fields": [{"name": "id", "type": "long"}, {"name": "text", "type": "string"}, {"name": "x", "type": ["null", "double"]}]}
    r = random.Random(1)
    words = ["alpha", "beta", "gamma", "delta"]
    many = [{"id": i, "text": " ".join(r.choice(words) for _ in range(12)), "x": r.random() if i % 3 else None} for i in range(20000)]
    for codec in codecs:
        out.compare(write("union", union, [{"v": v} for v in values], codec))
        out.compare(write("tree", tree, [node], codec))
        out.compare(write("root-long", "long", [1, -5, 2**62], codec))
        out.compare(write("root-map", {"type": "map", "values": "string"}, [{"a": "1", "b": "2"}, {}], codec))
        out.compare(write("rows", rows, many, codec))
        out.compare(write("rows-one-block", rows, many, codec, sync_interval=1 << 30, metadata={"writer": "oracle"}))
        out.compare(write("run", "string", ["a" * 3000000, "", "ab" * 1000000], codec, sync_interval=1 << 30))
    for level in (1, 6, 9):
        path = os.path.join(out.root, "level%d.avro" % level)
        with open(path, "wb") as f: fastavro.writer(f, rows, many[:3000], codec="deflate", codec_compression_level=level)
        out.compare(path)
    for codec, module in (("bzip2", "bz2"), ("xz", "lzma")):
        __import__(module)
        out.add("rejected:unsupported_codec", write("other", rows, many[:10], codec), codec)
    # A deflate bomb: 600 MiB of zeros in one block, as one string.
    size = 600 << 20
    head = io.BytesIO()
    fastavro.writer(head, "string", [], codec="deflate")
    head = head.getvalue()
    c = zlib.compressobj(9, zlib.DEFLATED, -15)
    def varint(n):
        n <<= 1; b = bytearray()
        while n >= 128: b.append(n & 127 | 128); n >>= 7
        return bytes(b) + bytes([n])
    body = c.compress(varint(size)) + b"".join(c.compress(bytes(1 << 20)) for _ in range(600)) + c.flush()
    path = os.path.join(out.root, "bomb.avro")
    with open(path, "wb") as f: f.write(head + varint(1) + varint(len(body)) + body + head[-16:])
    out.add("rejected:expansion_limit", path, "600 MiB")


def main():
    mode, out = sys.argv[1], Out(sys.argv[-1])
    if mode == "fixtures": fixtures(out)
    else:
        for root, dirs, files in sorted(os.walk(sys.argv[2])):
            dirs.sort()
            for f in sorted(files):
                if ".avro" in f and "META-INF" not in root and not f.endswith(".lst"): out.compare(os.path.join(root, f))
    out.close()


main()
