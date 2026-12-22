"""Independent check of the XLSX writer with openpyxl.

xlsxw_oracle.py TEST_EXECUTABLE            values, types, styles and layout of the writer's own table
xlsxw_oracle.py TEST_EXECUTABLE DIRECTORY  every .xlsx below DIRECTORY: rewritten by the capsule,
                                           then the first visible sheet compared by openpyxl
"""
import datetime as dt
import math
import pathlib
import resource
import subprocess
import sys
import tempfile
import warnings
import zipfile

try:
    import openpyxl
except ImportError:
    print("openpyxl is not installed")
    sys.exit(77)
warnings.simplefilter("ignore")


def expected(label):
    kind, text = label.split(":", 1)
    if kind == "n":
        return float(text) if any(c in text for c in ".e") else int(text)
    if kind == "b":
        return text == "1"
    if kind in "te":
        return text
    if "-" in text:
        return dt.datetime.fromisoformat(text)
    hours, minutes, seconds = text.split(":")
    if int(hours) >= 24:
        return dt.timedelta(hours=int(hours), minutes=int(minutes), seconds=float(seconds))
    return dt.time.fromisoformat(text)


def own(executable, folder):
    path = folder / "oracle.xlsx"
    subprocess.run([executable, "--write", str(path)], check=True)
    with zipfile.ZipFile(path) as archive:
        assert archive.testzip() is None
        assert archive.namelist()[0] == "[Content_Types].xml"
        assert all(info.date_time == (1980, 1, 1, 0, 0, 0) for info in archive.infolist())
    book = openpyxl.load_workbook(path)
    assert book.sheetnames == ["R&D <1>"], book.sheetnames
    sheet = book.active
    assert sheet.freeze_panes == "A2" and sheet["A1"].font.b and not sheet["A2"].font.b
    assert sheet.column_dimensions["A"].width > 9
    count = 0
    for row in sheet.iter_rows(min_row=2):
        label, cell = row[0].value, row[1]
        want, got = expected(label), cell.value
        assert type(got) is type(want) and got == want, (label, want, got)
        assert cell.data_type == {"n": "n", "d": "d", "b": "b", "e": "e", "t": "s"}[label[0]], (label, cell.data_type)
        count += 1
    assert count == 32, count
    print(f"openpyxl read {count} typed values as written")


def values(path):
    book = openpyxl.load_workbook(path, data_only=True)
    sheets = [s for s in book.worksheets if s.sheet_state == "visible"] or book.worksheets
    # The stored cells: iter_rows would create every blank up to a far corner such as XFD1048576.
    return {at: c.value for at, c in sheets[0]._cells.items() if c.value not in (None, "")}


def same(a, b):
    if type(a) is type(b) and a == b:
        return True
    if isinstance(a, (int, float)) and isinstance(b, (int, float)) and not isinstance(a, bool) and not isinstance(b, bool):
        return math.isclose(a, b, rel_tol=1e-15)
    return False


def corpus(executable, folder, directory):
    resource.setrlimit(resource.RLIMIT_AS, (3 << 30, 3 << 30))
    tally, cells = {}, 0
    for path in sorted(pathlib.Path(directory).rglob("*.xlsx")):
        out = folder / "out.xlsx"
        run = subprocess.run([executable, "--rewrite", str(path), str(out)], capture_output=True, text=True, timeout=120)
        verdict = run.stdout.split("\t")[0].strip() or f"exit {run.returncode}"
        if run.returncode:
            print(path.name, run.stdout.strip(), run.stderr.strip())
        if run.returncode in (0, 5):
            after = values(out)
            try:
                before = values(path)
            except Exception:
                verdict += ", openpyxl cannot read the original"
            else:
                wrong = [(k, before.get(k), after.get(k)) for k in sorted(before.keys() | after.keys()) if not same(before.get(k), after.get(k))]
                cells += len(before)
                verdict += ", openpyxl differs" if wrong else ", openpyxl agrees"
                if wrong:
                    print(path.name, len(wrong), "of", len(before), wrong[:3], run.stdout.strip()[:160])
        tally[verdict] = tally.get(verdict, 0) + 1
    print(cells, "cells", tally)


with tempfile.TemporaryDirectory() as name:
    if len(sys.argv) > 2:
        corpus(sys.argv[1], pathlib.Path(name), sys.argv[2])
    else:
        own(sys.argv[1], pathlib.Path(name))
