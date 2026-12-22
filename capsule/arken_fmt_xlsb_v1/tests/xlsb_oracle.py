#!/usr/bin/env python3
"""Compares the capsule with two independent XLSB readers on a directory of real files.

  python3 -I xlsb_oracle.py TEST_EXECUTABLE DIRECTORY

Needs `pip install pyxlsb python-calamine` (test tools only). pyxlsb gives the raw
values, calamine the sheet kinds, dates and merged ranges. Not part of CTest.
"""
import collections, datetime, json, math, os, re, subprocess, sys
import pyxlsb
from python_calamine import CalamineWorkbook

EMPTY, TEXT, NUMBER, BOOLEAN, DATE, ERROR = range(6)
ERRORS = {0: "#NULL!", 7: "#DIV/0!", 15: "#VALUE!", 23: "#REF!", 29: "#NAME?", 36: "#NUM!", 42: "#N/A", 43: "#GETTING_DATA"}


def ours(tool, path, index):
    out = subprocess.run([tool, "--dump", path, str(index)], capture_output=True, timeout=120)
    if out.returncode:
        raise SystemExit("%s sheet %d: the tool died (%d)" % (path, index, out.returncode))
    return json.loads(out.stdout.decode("utf-8"))


def iso(value):
    if isinstance(value, datetime.datetime):
        text = value.isoformat(timespec="milliseconds")
        return text[:-4] if text.endswith(".000") else text
    if isinstance(value, datetime.date):
        return value.isoformat()
    if isinstance(value, datetime.time):
        text = value.isoformat(timespec="milliseconds")
        return text[:-4] if text.endswith(".000") else text
    if isinstance(value, datetime.timedelta):
        ms = round(value.total_seconds() * 1000)
        text = "%02d:%02d:%02d" % (ms // 3600000, ms // 60000 % 60, ms // 1000 % 60)
        return text + (".%03d" % (ms % 1000) if ms % 1000 else "")
    return None


def raw_cells(path, index):
    """pyxlsb: {(row, column): value} and the number of cells it saw."""
    with pyxlsb.open_workbook(path) as book:
        with book.get_sheet(index + 1) as sheet:
            return {(c.r, c.c): c.v for row in sheet.rows(sparse=True) for c in row if c.v is not None and c.v != ""}


def main():
    tool, directory = sys.argv[1:]
    count = collections.Counter()
    refused = collections.defaultdict(list)
    problems = []
    for name in sorted(os.listdir(directory)):
        path = os.path.join(directory, name)
        count["files"] += 1
        try:
            other = CalamineWorkbook.from_path(path)
            names = other.sheet_names
            kinds = [str(m.typ).split(".")[-1] for m in other.sheets_metadata]
        except Exception as error:
            other, names = None, None
            why = str(error)
        index, total = 0, 1
        while index < total:
            mine = ours(tool, path, index)
            if "error" in mine:
                if index == 0 and mine["error"] not in ("sheet_unsupported", "string_index", "malformed_worksheet", "duplicate_cell", "cell_limit"):
                    refused[mine["error"]].append(name + ("" if other is None else "  <- calamine reads it"))
                    break
                refused[mine["error"]].append("%s[%d]%s" % (name, index, " " + kinds[index] if other and index < len(kinds) else ""))
                total = len(names) if names else total
                index += 1
                continue
            total = len(mine["sheets"])
            count["sheets"] += 1
            count["formulas"] += mine["formulas"]
            count["merged"] += len(mine["merged"])
            where = "%s[%d]" % (name, index)
            if names is None:
                problems.append(where + ": calamine refuses the file: " + why)
            elif names != mine["sheets"]:
                problems.append(where + ": sheet names differ")
            cells = {(r, c): cell for r, row in enumerate(mine["rows"]) for c, cell in enumerate(row) if cell[0] != EMPTY}
            count["cells"] += len(cells)
            # Values against pyxlsb.
            try:
                raw = raw_cells(path, index)
            except Exception as error:
                count["pyxlsb cannot read"] += 1
                raw = None
            if raw is not None:
                count["sheets against pyxlsb"] += 1
                for at in sorted(set(raw) | set(cells)):
                    kind, value, shown = cells.get(at, (EMPTY, "", ""))
                    theirs = raw.get(at)
                    if kind == TEXT and isinstance(theirs, str):
                        ok = value == theirs or "\ufffd" in value
                    elif kind in (NUMBER, DATE) and isinstance(theirs, (int, float)) and not isinstance(theirs, bool):
                        ok = float(shown or value) == float(theirs)
                    elif kind == BOOLEAN:
                        ok = isinstance(theirs, bool) and value == str(theirs).upper()
                    elif kind == ERROR:
                        ok = value == ERRORS.get(int(theirs, 16) if isinstance(theirs, str) and theirs.startswith("0x") else theirs)
                    else:
                        ok = False
                    count["cells equal to pyxlsb" if ok else "cells different from pyxlsb"] += 1
                    if not ok:
                        problems.append("%s %s: %r, pyxlsb %r" % (where, at, (kind, value, shown), theirs))
            # Dates and types against calamine.
            if other is None:
                index += 1
                continue
            try:
                sheet = other.get_sheet_by_index(index)
                rows = sheet.to_python(skip_empty_area=False)
            except Exception as error:
                problems.append("%s: calamine: %s" % (where, error))
                index += 1
                continue
            count["sheets against calamine"] += 1
            merged = ["%s" % (m,) for m in (sheet.merged_cell_ranges or [])]
            if merged and len(merged) != len(mine["merged"]):
                problems.append("%s: %d merged ranges, calamine %d" % (where, len(mine["merged"]), len(merged)))
            for r in range(max(len(rows), len(mine["rows"]))):
                row = rows[r] if r < len(rows) else []
                for c in range(max(len(row), mine["columns"])):
                    theirs = row[c] if c < len(row) else ""
                    kind, value, shown = cells.get((r, c), (EMPTY, "", ""))
                    date = iso(theirs)
                    if kind == EMPTY and theirs == "":
                        continue
                    if kind == DATE:
                        ok = date is not None and date.replace("T00:00:00", "") == value.replace("T00:00:00", "")
                    elif kind == NUMBER:
                        ok = isinstance(theirs, (int, float)) and float(theirs) == float(value)
                    elif kind == BOOLEAN:
                        ok = theirs is (value == "TRUE")
                    else:
                        ok = theirs == value or "\ufffd" in value
                    group = "dates" if kind == DATE or date is not None else "other cells"
                    count["%s %s calamine" % (group, "equal to" if ok else "different from")] += 1
                    if not ok:
                        # calamine's Python binding gives errors as "" and negative or
                        # day-0 serials as clock times; both readings are counted apart.
                        if kind == ERROR and theirs == "":
                            count["  of these, errors that calamine drops"] += 1
                        elif kind == NUMBER and date is not None and float(value) < 1:
                            count["  of these, serials without a calendar date"] += 1
                        else:
                            problems.append("%s (%d, %d): %r, calamine %r" % (where, r, c, (kind, value, shown), theirs))
            index += 1
    for key, value in count.items():
        print("%8d  %s" % (value, key))
    for code, names in sorted(refused.items()):
        print("refused %s: %d\n    %s" % (code, len(names), "\n    ".join(names)))
    print("differences: %d" % len(problems))
    seen = collections.Counter()
    for problem in problems:
        key = problem.split("[")[0]
        seen[key] += 1
        if seen[key] <= 3:
            print("  " + problem[:300])


main()
