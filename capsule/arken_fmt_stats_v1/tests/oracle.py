"""Independent check of arken_fmt_stats_v1: pyreadstat and pandas write files, read them back,
and the values must equal what the capsule decodes. With further arguments (files), those are
compared instead: this is how the corpus figures in NOTES.md were made.

Usage: oracle.py TEST_EXECUTABLE [FILE...]"""
import datetime, json, math, os, subprocess, sys, tempfile
import numpy as np
import pandas as pd
import pyreadstat

EXE = sys.argv[1]
EPOCH = {"sav": datetime.datetime(1582, 10, 14), "por": datetime.datetime(1582, 10, 14)}
EPOCH60 = datetime.datetime(1960, 1, 1)
READ = {"sav": pyreadstat.read_sav, "por": pyreadstat.read_por, "dta": pyreadstat.read_dta,
        "sas7bdat": pyreadstat.read_sas7bdat, "xpt": pyreadstat.read_xport}


def ours(path, kind, *options):
    run = subprocess.run([EXE, "--dump", kind, path, *options], capture_output=True)
    if run.returncode:
        return run.stdout.decode().strip() or f"exit {run.returncode}: {run.stderr.decode()[-300:]}", None
    lines = run.stdout.decode("utf-8").split("\n")
    return json.loads(lines[0]), [json.loads(line) for line in lines[1:] if line]


def date_of(kind, fmt, raw):
    """ISO text computed here from the raw number, for the common formats."""
    if fmt.startswith("%tC"):
        return None  # counts leap seconds, which the oracle ignores
    fmt = fmt.upper().rstrip("0123456789").rstrip(".").rstrip("0123456789")
    if kind in EPOCH:
        if fmt not in ("DATE", "DATETIME") or raw != int(raw) or not 0 <= raw < 2.6e11:
            return None
        moment = EPOCH[kind] + datetime.timedelta(seconds=raw)
        if fmt == "DATE":
            return moment.date().isoformat() if raw % 86400 == 0 else None
        return moment.isoformat(timespec="seconds")
    if kind == "dta":
        if fmt == "%TD":
            return (EPOCH60 + datetime.timedelta(days=raw)).date().isoformat()
        if fmt == "%TC" and raw == int(raw):
            text = (EPOCH60 + datetime.timedelta(milliseconds=raw)).isoformat()
            return text.rstrip("0") if "." in text else text
        return None
    if fmt in ("DATE", "MMDDYY", "YYMMDD", "DDMMYY", "E8601DA") and raw == int(raw):
        return (EPOCH60 + datetime.timedelta(days=raw)).date().isoformat()
    if fmt == "DATETIME" and raw == int(raw):
        return (EPOCH60 + datetime.timedelta(seconds=raw)).isoformat()
    return None


def same(path, kind, *options, **keywords):
    """Raises when the capsule and pyreadstat disagree; returns the number of cells compared."""
    report, rows = ours(path, kind, *options)
    if rows is None:
        raise AssertionError(f"{path}: rejected as {report}")
    if kind == "sav":
        keywords["user_missing"] = True  # SPSS user-missing values are kept here, and counted
    if report["assumed"]:
        keywords["encoding"] = "WINDOWS-1252"  # transport files declare none
    frame, meta = READ[kind](path, disable_datetime_conversion=True, **keywords)
    if report["datasets"] > 1:
        frame = frame.iloc[:len(rows) - 1]  # pyreadstat reads on into the next member
    assert [c[1] for c in rows[0]] == list(meta.column_names), f"{path}: names {rows[0]} {meta.column_names}"
    assert len(rows) - 1 == len(frame), f"{path}: {len(rows) - 1} rows, expected {len(frame)}"
    cells = 0
    for index, name in enumerate(meta.column_names):
        fmt = meta.original_variable_types.get(name) or ""
        for row, want in zip(rows[1:], frame.iloc[:, index].tolist()):
            shape, value, formatted = row[index]
            cells += 1
            if kind == "por" and report["user_missing"] and shape != "empty" and (want is None or want != want):
                continue  # pyreadstat blanks user-missing values of portable files
            if want is None or (isinstance(want, float) and math.isnan(want)) or want == "":
                assert shape == "empty", f"{path}: {name}: {row[index]} where the oracle has nothing"
            elif isinstance(want, str):
                assert shape == "text" and value.rstrip() == want.rstrip(), f"{path}: {name}: {row[index]} != {want!r}"
            else:
                raw = float(formatted if shape == "date" else value)
                close = raw == float(want) or (kind in ("por", "xpt") and math.isclose(raw, float(want), rel_tol=4e-16))
                assert close, f"{path}: {name}: {row[index]} != {want!r}"
                expected = date_of(kind, fmt, float(want))
                assert expected is None or (shape == "date" and value == expected), f"{path}: {name} {fmt}: {row[index]} != {expected}"
    return cells


def labelled(path, kind):
    report, rows = ours(path, kind, "labels")
    frame, meta = READ[kind](path, disable_datetime_conversion=True, **({"user_missing": True} if kind == "sav" else {}))
    cells = 0
    for index, name in enumerate(meta.column_names):
        for key, label in meta.variable_value_labels.get(name, {}).items():
            for row, want in zip(rows[1:], frame.iloc[:, index].tolist()):
                if want == key and label:
                    assert row[index][1] == label, f"{path}: {name}: {row[index]} is not {label!r}"
                    cells += 1
    return cells


def fixtures(folder):
    rng = np.random.default_rng(7)
    n = 500
    frame = pd.DataFrame({
        "whole": rng.integers(-2**31 + 1, 2**31 - 200, n).astype(float),
        "small": rng.integers(-90, 90, n).astype(float),
        "real": rng.normal(size=n) * 10.0 ** rng.integers(-70, 70, n),
        "tenth": np.round(rng.uniform(-1000, 1000, n), 1),
        "short_text": ["", "a", "bc", "Zoë", "日本", "žluť"] * (n // 6) + ["x"] * (n % 6),
        "long_text": ["é" * int(k) + "z" for k in rng.integers(0, 120, n)],
        "very_long": [("wide text %d " % i) * int(k) for i, k in enumerate(rng.integers(0, 60, n))],
        "day": [datetime.date(1960, 1, 1) + datetime.timedelta(days=int(d)) for d in rng.integers(-90000, 90000, n)],
        "moment": [datetime.datetime(2000, 1, 1) + datetime.timedelta(seconds=int(s)) for s in rng.integers(-10**9, 10**9, n)],
        "code": rng.integers(1, 4, n).astype(float),
    })
    frame.loc[::7, "real"] = np.nan
    frame.loc[::11, "small"] = np.nan
    labels = {"code": {1.0: "one", 2.0: "zwei – 2", 3.0: "три"}}
    plain = frame.drop(columns=["very_long", "real"]).assign(short_text="abc", long_text="plain text")
    plain.columns = [c.upper()[:8] for c in plain.columns]
    made = []

    def make(kind, name, write, *arguments, **keywords):
        path = os.path.join(folder, f"{name}.{kind}")
        write(*arguments[:1], path, *arguments[1:], **keywords)
        made.append((kind, path))
        return path

    make("sav", "plain", pyreadstat.write_sav, frame, variable_value_labels=labels)
    make("sav", "rows", pyreadstat.write_sav, frame, variable_value_labels=labels, row_compress=True)
    make("sav", "missing", pyreadstat.write_sav, frame, missing_ranges={"small": [{"lo": 1, "hi": 9}, 50]})
    make("sav", "empty", pyreadstat.write_sav, frame.iloc[:0])
    make("por", "plain", pyreadstat.write_por, plain)
    make("por", "real", pyreadstat.write_por, frame[["real", "tenth", "whole"]].rename(columns=str.upper))
    stata = frame.assign(code=frame.code.astype("int32"), whole=frame.whole.astype("int32"))
    stata_labels = {"code": {int(k): v for k, v in labels["code"].items()}}
    for version in (8, 10, 12, 13, 14, 15):
        narrow = version < 14
        data = stata.drop(columns=["very_long"]).assign(short_text="abcé" if narrow else stata.short_text) if narrow else stata
        if narrow:
            data = data.assign(long_text=data.long_text.str[:100])
        make("dta", f"v{version}", pyreadstat.write_dta, data, version=version,
             variable_value_labels={"code": {1: "one", 2: "two", 3: "three"}} if narrow else stata_labels)
    for version in (5, 8):
        data = frame.assign(real=np.where(np.abs(frame.real) < 1e70, frame.real, 0.0))
        data.columns = [c[:8] for c in data.columns]
        make("xpt", f"v{version}", pyreadstat.write_xport, data.assign(very_lon=data.very_lon.str[:190]), file_format_version=version)
    # pandas' own Stata writers, an implementation unrelated to ReadStat: 114, 117, 118 and 119, with strL
    typed = pd.DataFrame({
        "i8": np.arange(-50, 50, dtype="int8"), "i16": np.arange(100, dtype="int16") * 300, "i32": np.arange(100, dtype="int32") * 10**7,
        "f32": np.linspace(-1, 1, 100, dtype="float32"), "f64": np.geomspace(1e-300, 1e300, 100),
        "text": ["row %d" % i for i in range(100)], "when": pd.date_range("1999-12-31 23:59:58", periods=100, freq="37h"),
        "cat": pd.Categorical(["low", "high"] * 50)})
    typed.loc[3, "f64"] = np.nan
    pandas_files = []
    for version in (114, 117, 118, 119):
        for order in ("little", "big"):
            path = os.path.join(folder, f"pandas{version}{order}.dta")
            more = {"convert_strl": ["text"]} if version >= 117 else {}
            typed.to_stata(path, version=version, byteorder=order, write_index=False, convert_dates={"when": "tc"}, **more)
            pandas_files.append((path, typed))
    return made, pandas_files


def pandas_same(path, frame):
    report, rows = ours(path, "dta", "labels")
    assert rows is not None, f"{path}: rejected as {report}"
    back = pd.read_stata(path)
    cells = 0
    for index, name in enumerate(frame.columns):
        assert rows[0][index][1] == name
        for row, want in zip(rows[1:], back[name].tolist()):
            shape, value, formatted = row[index]
            cells += 1
            if isinstance(want, str):
                assert (shape, value) == ("text", want), f"{path}: {name}: {row[index]} != {want!r}"
            elif isinstance(want, pd.Timestamp):
                assert (shape, value) == ("date", want.isoformat()), f"{path}: {name}: {row[index]} != {want}"
            elif math.isnan(want):
                assert shape == "empty", f"{path}: {name}: {row[index]}"
            else:
                assert shape == "number" and float(value) == want, f"{path}: {name}: {row[index]} != {want!r}"
    return cells


def main():
    if len(sys.argv) > 2:
        good = bad = 0
        for path in sys.argv[2:]:
            kind = path.rsplit(".", 1)[1].lower().replace("zsav", "sav")
            try:
                cells = same(path, kind) + (labelled(path, kind) if kind in ("sav", "por", "dta") else 0)
                print(f"same      {cells:8d} cells  {path}")
                good += 1
            except Exception as error:
                print(f"DIFFERENT {str(error)[:400]}")
                bad += 1
        print(f"{good} files agree, {bad} do not")
        return bad != 0
    with tempfile.TemporaryDirectory() as folder:
        made, pandas_files = fixtures(folder)
        cells = sum(same(path, kind) for kind, path in made)
        applied = sum(labelled(path, kind) for kind, path in made if kind in ("sav", "dta"))
        crossed = sum(pandas_same(path, frame) for path, frame in pandas_files)
        print(f"oracle: {len(made)} pyreadstat files, {cells} cells and {applied} labels agree; "
              f"{len(pandas_files)} pandas files, {crossed} cells agree")
    return 0


sys.exit(main())
