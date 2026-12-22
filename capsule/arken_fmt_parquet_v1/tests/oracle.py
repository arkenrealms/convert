#!/usr/bin/env python3
"""Independent oracle for arken_fmt_parquet_v1 (pyarrow and numpy; test tool only).

  oracle.py generate DIR        write fixtures with pyarrow, plus the values pyarrow reads back
  oracle.py corpus SOURCE DIR   link every Parquet file below SOURCE into DIR with pyarrow's values
"""
import datetime, decimal, os, random, struct, sys, uuid
import numpy as np
import pyarrow as pa
import pyarrow.parquet as pq

DAY = 86400


def printable(raw):
    try:
        raw.decode("utf-8")
    except UnicodeDecodeError:
        return False
    return not any((b < 32 and b not in (9, 10, 13)) or b == 127 for b in raw)


def date_text(days):
    year, month, day = str(np.datetime64(int(days), "D")).rsplit("-", 2)
    value = int(year)  # numpy pads negative years to four characters including the sign
    sign = "-" if value < 0 else "+" if value > 9999 else ""
    return "%s%04d-%s-%s" % (sign, abs(value), month, day)


def fraction(value, digits):
    return "." + str(value).zfill(digits) if value else ""


def time_text(value, digits):
    if not 0 <= value <= DAY * 10 ** digits:
        value %= DAY * 10 ** digits
    seconds, rest = divmod(value, 10 ** digits)
    return "%02d:%02d:%02d" % (seconds // 3600, seconds // 60 % 60, seconds % 60) + fraction(rest, digits)


def stamp_text(value, digits, zone):
    days, rest = divmod(value, DAY * 10 ** digits)
    return date_text(days) + "T" + time_text(rest, digits) + ("Z" if zone else "")


UNITS = {"s": 0, "ms": 3, "us": 6, "ns": 9}


def number(value, code):
    if value != value:
        return "tNaN"
    if value in (float("inf"), float("-inf")):
        return "t-Infinity" if value < 0 else "tInfinity"
    kind, whole = ("f", "<I") if code == "<f" else ("F", "<Q")
    return "%s%x" % (kind, struct.unpack(whole, struct.pack(code, value))[0])


def column_cells(column, physical, plain):
    """Expected cells. `plain` marks an unannotated BYTE_ARRAY."""
    kind = column.type
    if pa.types.is_dictionary(kind):
        column = column.cast(kind.value_type)
        kind = column.type
    if isinstance(kind, pa.BaseExtensionType):
        column = pa.chunked_array([c.storage for c in column.chunks], kind.storage_type)
        if "uuid" in str(kind):
            return ["e" if v is None else "t" + str(uuid.UUID(bytes=v)) for v in column.to_pylist()]
        kind = column.type
    t = pa.types
    if t.is_null(kind):
        return ["e"] * len(column)
    if t.is_boolean(kind):
        show = lambda v: "btrue" if v else "bfalse"
    elif t.is_integer(kind):
        show = lambda v: "n%d" % v
    elif t.is_float64(kind):
        show = lambda v: number(v, "<d")
    elif t.is_floating(kind):
        show = lambda v: number(float(v), "<f")
    elif t.is_decimal(kind):
        show = lambda v: "n" + format(v, "f")
    elif t.is_date32(kind):
        column = column.cast(pa.int32())
        show = lambda v: "d" + date_text(v)
    elif t.is_time(kind):
        column = column.cast(pa.int32() if kind.unit in ("s", "ms") else pa.int64())
        show = lambda v: "d" + time_text(v, UNITS[kind.unit])
    elif t.is_timestamp(kind):
        column = column.cast(pa.int64())
        # INT96 is shown without a zone.
        show = lambda v: "d" + stamp_text(v, UNITS[kind.unit], kind.tz and physical != "INT96")
    elif t.is_string(kind) or t.is_large_string(kind):
        show = lambda v: "t" + v
    elif t.is_binary(kind) or t.is_large_binary(kind) or t.is_fixed_size_binary(kind):
        values = column.to_pylist()
        text = plain and all(v is None or printable(v) for v in values)
        show = lambda v: "t" + (v.decode("utf-8") if text else v.hex())
    else:
        raise ValueError("no expectation for " + str(kind))
    return ["e" if v is None else show(v) for v in column.to_pylist()]


def escape(text):
    return text.replace("\\", "\\\\").replace("\n", "\\n").replace("\r", "\\r")


def expect(path, out, **options):
    file = pq.ParquetFile(path, **options)
    columns = []
    if any(file.schema.column(i).max_repetition_level or file.schema.column(i).path != file.schema.column(i).name for i in range(len(file.schema))):
        raise ValueError("nested")
    table = file.read()
    for i in range(len(file.schema)):
        leaf = file.schema.column(i)
        plain = leaf.physical_type == "BYTE_ARRAY" and leaf.logical_type.type == "NONE"
        columns.append(["t" + leaf.name] + column_cells(table.column(i), leaf.physical_type, plain))
    with open(out, "w", encoding="utf-8", newline="") as f:
        f.write("%d %d\n" % (len(columns), table.num_rows))
        for row in zip(*columns):
            for cell in row:
                f.write(escape(cell) + "\n")


def generate(root):
    rng = random.Random(20240229)
    written = 0

    def save(name, table, error=None, read=None, **options):
        nonlocal written
        path = os.path.join(root, name + ".parquet")
        pq.write_table(table, path, **options)
        if error:
            with open(path + ".error", "w") as f:
                f.write(error)
        else:
            expect(path, path + ".expected", **(read or {}))
        written += 1

    def nulls(values, share):
        return [None if rng.random() < share else v for v in values]

    def ints(bits, signed, n):
        low, high = (-(1 << bits - 1), (1 << bits - 1) - 1) if signed else (0, (1 << bits) - 1)
        edge = [low, high, 0, 1, high - 1, low + 1]
        return (edge + [rng.randint(low, high) if rng.random() < .5 else max(low, min(high, rng.randint(-50, 50))) for _ in range(n)])[:n]

    def words(n):
        pool = ["", "a", "plain", "comma, quote \" and\nnewline", "\u00e9t\u00e9", "\u65e5\u672c\u8a9e", "\U0001f600", "x" * 300, "back\\slash"]
        return [rng.choice(pool) if rng.random() < .5 else "row-%06d" % rng.randint(0, 10 ** 6) for _ in range(n)]

    def everything(n, share):
        dec = lambda p, s: [decimal.Decimal(rng.randint(-10 ** p + 1, 10 ** p - 1)).scaleb(-s, decimal.Context(prec=80)) for _ in range(n)]
        data = {}
        for bits in (8, 16, 32, 64):
            data["i%d" % bits] = pa.array(nulls(ints(bits, True, n), share), getattr(pa, "int%d" % bits)())
            data["u%d" % bits] = pa.array(nulls(ints(bits, False, n), share), getattr(pa, "uint%d" % bits)())
        doubles = ([0.0, -0.0, 5e-324, 1.7976931348623157e308, float("nan"), float("inf"), float("-inf"), 0.1, 1e16, 1e-5, 123456789012345680.0]
                   + [struct.unpack("<d", rng.randbytes(8))[0] if rng.random() < .5 else rng.randint(-10 ** 6, 10 ** 6) / 100 for _ in range(n)])[:n]
        floats = ([0.0, -0.0, 1e-45, 3.4028234663852886e38, float("nan"), float("inf"), 0.1, 1e9, 16777216.0]
                  + [struct.unpack("<f", rng.randbytes(4))[0] if rng.random() < .5 else rng.randint(-1000, 1000) / 8 for _ in range(n)])[:n]
        halves = np.array([rng.randrange(65536) for _ in range(n)], np.uint16).view(np.float16)
        data["f64"] = pa.array(nulls(doubles, share), pa.float64())
        data["f32"] = pa.array(nulls(floats, share), pa.float32())
        data["f16"] = pa.array(halves, pa.float16())
        data["flag"] = pa.array(nulls([rng.random() < .5 for _ in range(n)], share), pa.bool_())
        data["text"] = pa.array(nulls(words(n), share), pa.string())
        data["raw"] = pa.array(nulls([rng.randbytes(rng.randint(0, 20)) for _ in range(n)], share), pa.binary())
        data["latin"] = pa.array(nulls([b"ascii %d" % i for i in range(n)], share), pa.binary())
        data["fixed"] = pa.array(nulls([rng.randbytes(5) for _ in range(n)], share), pa.binary(5))
        data["uuid"] = pa.array(nulls([rng.randbytes(16) for _ in range(n)], share), pa.uuid())
        data["day"] = pa.array(nulls(([0, -1, -719528, 2932896, 2932897, 11016] + [rng.randint(-800000, 3000000) for _ in range(n)])[:n], share), pa.int32()).cast(pa.date32())
        data["t_ms"] = pa.array(nulls([rng.randrange(DAY * 10 ** 3) for _ in range(n)], share), pa.int32()).cast(pa.time32("ms"))
        data["t_us"] = pa.array(nulls([rng.randrange(DAY * 10 ** 6) for _ in range(n)], share), pa.int64()).cast(pa.time64("us"))
        data["t_ns"] = pa.array(nulls([rng.randrange(DAY * 10 ** 9) for _ in range(n)], share), pa.int64()).cast(pa.time64("ns"))
        for unit in ("ms", "us", "ns"):
            top = min(2 ** 62, 253402300800 * 10 ** UNITS[unit])
            stamps = ([0, -1, 1, 10 ** UNITS[unit]] + [rng.randint(-top // 5, top) for _ in range(n)])[:n]
            data["at_" + unit] = pa.array(nulls(stamps, share), pa.int64()).cast(pa.timestamp(unit))
            data["utc_" + unit] = pa.array(nulls(stamps, share), pa.int64()).cast(pa.timestamp(unit, "UTC"))
        for p, s in ((5, 2), (9, 9), (18, 4), (38, 10), (76, 38)):
            data["d%d_%d" % (p, s)] = pa.array(nulls(dec(p, s), share), pa.decimal256(p, s) if p > 38 else pa.decimal128(p, s))
        data["nothing"] = pa.nulls(n)
        return pa.table(data)

    codecs = ("none", "snappy", "gzip")
    for n in (0, 1, 7, 8, 9, 200, 1500):
        for share in (0, .3):
            table = everything(n, share)
            for codec in codecs:
                for page in ("1.0", "2.0"):
                    for dictionary in (True, False):
                        if n in (7, 9) and (codec == "none") == dictionary:
                            continue
                        save("all-%d-%d-%s-v%s-%s" % (n, share * 10, codec, page[0], "dict" if dictionary else "plain"), table,
                             compression=codec, data_page_version=page, use_dictionary=dictionary, data_page_size=2000 if n > 200 else None,
                             row_group_size=700 if n > 700 else None, write_page_checksum=n in (8, 1500))
    # Every explicit encoding for each type that admits it.
    fixed_types = ["i8", "u8", "i16", "u16", "i32", "u32", "i64", "u64", "day", "t_ms", "t_us", "at_us", "utc_ns"]
    for n in (1, 32, 33, 128, 129, 1000):
        for share in (0, .4, 1):
            table = everything(n, share)
            encodings = {name: "DELTA_BINARY_PACKED" for name in fixed_types}
            encodings |= {"text": "DELTA_LENGTH_BYTE_ARRAY", "raw": "DELTA_BYTE_ARRAY", "latin": "DELTA_BYTE_ARRAY", "fixed": "DELTA_BYTE_ARRAY",
                          "uuid": "BYTE_STREAM_SPLIT", "f64": "BYTE_STREAM_SPLIT", "f32": "BYTE_STREAM_SPLIT", "f16": "BYTE_STREAM_SPLIT",
                          "flag": "RLE", "d38_10": "DELTA_BYTE_ARRAY"}
            split = {name: "BYTE_STREAM_SPLIT" for name in ("i32", "i64", "f64", "f32", "fixed", "d76_38")} | {"raw": "DELTA_LENGTH_BYTE_ARRAY", "text": "DELTA_BYTE_ARRAY"}
            for label, chosen in (("delta", encodings), ("split", split)):
                for page in ("1.0", "2.0"):
                    save("enc-%d-%d-%s-v%s" % (n, share * 10, label, page[0]), table.select(list(chosen)), compression=rng.choice(codecs),
                         data_page_version=page, use_dictionary=False, column_encoding=chosen, data_page_size=900)
    # Required columns, INT96, decimals stored as integers, legacy converted types, large pages.
    base = everything(300, 0)
    required = pa.table(base.columns, schema=pa.schema([f.with_nullable(f.name == "nothing") for f in base.schema]))
    for codec in codecs:
        save("required-" + codec, required, compression=codec)
        save("version1-" + codec, base.drop_columns(["utc_ns", "at_ns", "t_ns"]), compression=codec, version="1.0", store_schema=False)
        save("integer-decimals-" + codec, base.select(["d5_2", "d9_9", "d18_4"]), compression=codec, store_decimal_as_integer=True)
        # INT96 is written from any unit; pyarrow reads it as nanoseconds, so stay in their range.
        near = [0, -1, 1, 999] + [rng.randint(-9 * 10 ** 15, 9 * 10 ** 15) for _ in range(296)]
        save("int96-" + codec, pa.table({
            "at_ns": pa.array(nulls([v * 1000 + rng.randrange(1000) for v in near], .2), pa.int64()).cast(pa.timestamp("ns")),
            "at_us": pa.array(nulls(near, .2), pa.int64()).cast(pa.timestamp("us")),
            "utc_ms": pa.array([v // 1000 for v in near], pa.int64()).cast(pa.timestamp("ms", "UTC"))}),
            compression=codec, use_deprecated_int96_timestamps=True, store_schema=False)
    long = pa.table({"n": pa.array([rng.randint(0, 9) for _ in range(200000)], pa.int32()), "s": ["v%d" % (i // 1000) for i in range(200000)],
                     "r": pa.array([None if i % 5000 < 2500 else i for i in range(200000)], pa.int64())})
    for codec in codecs:
        save("long-" + codec, long, compression=codec, row_group_size=70000)
        save("long-plain-" + codec, long, compression=codec, use_dictionary=False, data_page_version="2.0")
    save("wide", pa.table({"c%d" % i: pa.array([i, None, -i], pa.int16()) for i in range(1500)}))
    save("json-names", pa.table([pa.array([1, 2]), pa.array(["a", "b"]), pa.array([1.5, 2.5])], names=["same", "same", "d\u00e9j\u00e0 \"vu\""]))
    save("dictionary-type", pa.table({"c": pa.array(["x", None, "y", "x"]).dictionary_encode()}))
    # Typed failures.
    numbers = pa.table({"v": pa.array(range(1000))})
    for codec in ("zstd", "lz4", "brotli"):
        save("codec-" + codec, numbers, error="unsupported_compression", compression=codec)
    save("nested-list", pa.table({"id": [1], "items": [[1, 2]]}), error="nested_schema")
    save("nested-struct", pa.table({"id": [1], "point": [{"x": 1, "y": 2}]}), error="nested_schema")
    save("nested-map", pa.table({"m": pa.array([[("a", 1)]], pa.map_(pa.string(), pa.int32()))}), error="nested_schema")
    save("no-columns", pa.table({}), error="no_columns")
    print("oracle fixtures:", written)


def corpus(source, root):
    os.makedirs(root, exist_ok=True)
    for folder, _, names in os.walk(source):
        for name in sorted(names):
            if ".parq" not in name:
                continue
            path = os.path.join(folder, name)
            target = os.path.join(root, os.path.relpath(path, source).replace(os.sep, "__"))
            if not target.endswith(".parquet"):
                target += ".parquet"
            if not os.path.lexists(target):
                os.symlink(os.path.abspath(path), target)
            try:
                expect(path, target + ".expected")
            except BaseException as error:
                if os.path.exists(target + ".expected"):
                    os.remove(target + ".expected")
                print("oracle cannot read %s: %s" % (name, str(error).splitlines()[0][:150] if str(error) else type(error)))


if __name__ == "__main__":
    if len(sys.argv) == 3 and sys.argv[1] == "generate":
        generate(sys.argv[2])
    elif len(sys.argv) == 4 and sys.argv[1] == "corpus":
        corpus(sys.argv[2], sys.argv[3])
    else:
        sys.exit(__doc__)
