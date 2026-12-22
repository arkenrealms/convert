#!/usr/bin/env python3
"""Compares the TNEF and .emlx readers with independent readers over a corpus directory.

usage: oracle.py TEST_EXECUTABLE CORPUS_DIRECTORY   (needs: pip install tnefparse compressed_rtf)
Development aid, not part of the test suite: the corpus is never committed. Run with python3 -I.
"""
import collections, hashlib, io, logging, os, plistlib, re, subprocess, sys

import compressed_rtf
from tnefparse import TNEF
from tnefparse.mapi import IMESSAGE_SIG

logging.disable(logging.CRITICAL)
program, corpus = sys.argv[1:3]


def extract(path, mode):
    run = subprocess.run([program, "--extract", mode, path], capture_output=True, timeout=120)
    report = dict(line.split("=", 1) for line in run.stderr.decode().splitlines() if "=" in line)
    if run.returncode not in (0, 3):
        raise SystemExit(f"{path}: exit {run.returncode}")
    entries, stream = [], io.BytesIO(run.stdout)
    while run.returncode == 0 and (line := stream.readline()):
        name, size = map(int, line.split())
        entries.append((stream.read(name).decode(), stream.read(size)))
    return entries if run.returncode == 0 else None, report


def plain(name):
    name = re.split(r"[/\\]", name.strip("\0 "))[-1]
    return re.sub(r'[<>:"|?*\x00-\x1f]', "_", name)


totals, seen = collections.Counter(), set()
for folder, _, files in sorted(os.walk(corpus)):
    for file in sorted(files):
        path = os.path.join(folder, file)
        if os.path.islink(path):
            continue
        data = open(path, "rb").read()
        digest = hashlib.sha256(data).digest()
        label = os.path.relpath(path, corpus)
        if digest in seen or not (data[:4] == b"\x78\x9f\x3e\x22" or file.endswith(".emlx")):
            continue
        seen.add(digest)
        entries, report = extract(path, "archive")
        if file.endswith(".emlx"):
            if entries is None:
                print(f"emlx   {label}: {report['failure']}")
                totals["emlx rejected"] += 1
                continue
            size, rest = data.split(b"\n", 1)
            size = int(size)
            good = entries[0] == ("message.eml", rest[:size]) and entries[1][1] == rest[size:].lstrip()
            values = plistlib.loads(entries[1][1])
            good = good and report["flags"] == str(values["flags"])
            totals["emlx same" if good else "emlx DIFFERENT"] += 1
            continue
        document = subprocess.run([program, "--extract", "document", path], capture_output=True, timeout=120)
        shown = document.returncode == 0
        totals["document read" if shown else "document rejected"] += 1
        reason = report.get("failure", "read")
        shown = "" if shown else " document " + document.stderr.decode().strip()
        mode = "archive"
        if reason in ("checksum_mismatch", "truncated"):
            mode += "-unchecked"
        if reason in ("unsupported_code_page", "invalid_text"):
            mode += "-lossy"
        if mode != "archive":
            entries, report = extract(path, mode)
        print(f"tnef   {label}: {reason}{shown}" + (f"; {mode}: " + report.get("failure", "read") if mode != "archive" else ""))
        totals[f"tnef {reason}"] += 1
        if entries is None:
            continue
        try:
            oracle = TNEF(data)
            wanted = [(plain(a.long_filename()), bytes(a.data)) for a in oracle.attachments]
        except Exception as error:
            print(f"         tnefparse fails: {type(error).__name__} {error}")
            continue
        got = [e for e in entries if e[0] not in ("body.txt", "body.html", "body.rtf")]
        if len(got) != len(wanted):
            print(f"         {len(got)} attachments, tnefparse has {len(wanted)}")
            totals["attachments DIFFERENT"] += 1
            continue
        for (name, content), (other, expected) in zip(got, wanted):
            # tnefparse strips trailing NULs from property data and keeps the identifier of OLE objects.
            stored = b"\x0b" + bytes(7) + b"\xc0" + bytes(6) + b"\x46"
            if expected.startswith(stored):
                expected = expected[16:]
            same = content == expected or content.rstrip(b"\0") == expected.rstrip(b"\0")
            named = name == other
            totals["attachments same" if same else "attachments DIFFERENT"] += 1
            totals["names same" if named else "names different"] += 1
            if not (same and named):
                print(f"         {name!r} {len(content)} / {other!r} {len(expected)}{'' if same else ' BYTES DIFFER'}")
        bodies = dict(entries)
        if oracle._rtfbody:
            padded = oracle._rtfbody
            size = int.from_bytes(padded[:4], "little") + 4
            expected = compressed_rtf.decompress(padded + bytes(max(0, size - len(padded)))).rstrip(b"\0")
            same = bodies.get("body.rtf", b"") == expected
            totals["rtf same" if same else "rtf DIFFERENT"] += 1
            if not same:
                print(f"         rtf {len(bodies.get('body.rtf', b''))} / {len(expected)}")
        if oracle.htmlbody:
            stored = oracle.htmlbody
            if isinstance(stored, str):
                page = report.get("body_html_code_page", "65001")
                stored = bodies.get("body.html", b"").decode({"20127": "ascii", "28591": "latin-1", "65001": "utf-8"}.get(page, "cp" + page)) == stored
            else:
                stored = bodies.get("body.html", b"").rstrip(b"\0") == stored
            totals["html same" if stored else "html DIFFERENT"] += 1
for name, count in sorted(totals.items()):
    print(f"{count:5} {name}")
