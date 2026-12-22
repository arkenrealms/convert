#!/usr/bin/env python3
"""Compares the capsule with Python's email and mailbox packages over a corpus of real messages.

usage: python3 -I compare.py TEST_EXECUTABLE eml|mbox [--lossy] FILE...

For every message both readers accept, the MIME leaves must agree in number, order and decoded
bytes, and body text and attachment names must agree after line-end normalisation.
"""
import collections, email, email.header, email.policy, mailbox, re, subprocess, sys

exe, mode, *files = sys.argv[1:]
lossy = "--lossy" in files
files = [f for f in files if f != "--lossy"]


def dump(kind):
    out = subprocess.run([exe, "--dump", kind] + (["--lossy"] if lossy else []), input="\n".join(files).encode() + b"\n", capture_output=True, check=True).stdout
    results, current = {}, None
    for line in out.decode("utf-8", "replace").splitlines():
        kind_, *rest = line.split("\t")
        if kind_ == "FILE":
            current = results[rest[0]] = {"fail": None, "report": {}, "entries": [], "blocks": []}
        elif kind_ == "FAIL":
            current["fail"] = rest
        elif kind_ == "REPORT":
            current["report"][rest[0]] = rest[1]
        elif kind_ == "ENTRY":
            current["entries"].append((bytes.fromhex(rest[0]).decode(), int(rest[1]), bytes.fromhex(rest[2])))
        elif kind_ == "BLOCK":
            current["blocks"].append((int(rest[0]), bytes.fromhex(rest[1]).decode()))
    return results


def leaves(message):
    if message.get_content_maintype() == "multipart" and message.is_multipart():
        for part in message.get_payload():
            yield from leaves(part)
    else:
        yield message


def lines(data):
    return [l.rstrip(b" \t") for l in data.replace(b"\r\n", b"\n").replace(b"\r", b"\n").strip().split(b"\n")]


tally = collections.Counter()
if mode == "mbox":
    for path, result in dump("mbox").items():
        if result["fail"]:
            tally["rejected:" + result["fail"][0]] += 1
            print("REJECT", path, result["fail"])
            continue
        theirs = [mailbox.mbox.get_bytes(box, key) for box in [mailbox.mbox(path, create=False)] for key in box.iterkeys()]
        ours = [re.sub(rb"(?m)^(>*From )", rb">\1", d) for _, _, d in result["entries"]]
        theirs = [re.sub(rb"(?m)^From ", b">From ", d) for d in theirs]
        same = len(ours) == len(theirs) and all(lines(a) == lines(b) for a, b in zip(ours, theirs))
        tally["agree" if same else "DIFFER"] += 1
        tally["messages"] += len(ours)
        print("ok" if same else "DIFFER", path, len(ours), len(theirs), result["report"])
    print(dict(tally))
    sys.exit(0)

archives, documents = dump("archive"), dump("document")
for path, result in archives.items():
    document = documents[path]
    for kind, r in (("archive", result), ("document", document)):
        if r["fail"]:
            tally[kind + " rejected:" + r["fail"][0]] += 1
    if result["fail"]:
        print("REJECT", path, result["fail"], "" if document["fail"] == result["fail"] else ("document:", document["fail"]))
        continue
    with open(path, "rb") as stream:
        raw = stream.read()
    raw = re.sub(rb"\A(\xef\xbb\xbf)?(From [^\n]*\n)?[\r\n]*", b"", raw)
    message = email.message_from_bytes(raw)
    theirs = list(leaves(message))
    ours = result["entries"][1:]
    problems = []
    if len(ours) != len(theirs):
        problems.append(f"leaves {len(ours)} != {len(theirs)}")
    else:
        for (name, _, data), part in zip(ours, theirs):
            kind = part.get_content_type()
            if part.is_multipart():
                continue  # attached message: Python re-serialises it, so bytes are not comparable
            expected = part.get_payload(decode=True) or b""
            if name.startswith("body.") or kind in ("text/plain", "text/html") and name.startswith("part-"):
                charset = part.get_content_charset() or "utf-8"
                try:
                    expected = expected.decode({"us-ascii": "utf-8", "iso-8859-1": "cp1252"}.get(charset, charset)).encode()
                except (UnicodeError, LookupError):
                    tally["charset not comparable"] += 1
                    continue
                expected = expected.removeprefix(b"\xef\xbb\xbf")
                data = data.removeprefix(b"\xef\xbb\xbf")
                compare = lines(data) == lines(expected)
            else:
                compare = data == expected or lines(data) == lines(expected)
                if data == expected:
                    tally["attachments byte-identical"] += 1
            if not compare:
                problems.append(f"content of {name}: {len(data)} != {len(expected)}")
            filename = part.get_filename()
            if filename and not name.startswith("body."):
                filename = str(email.header.make_header(email.header.decode_header(filename))) if "=?" in filename else filename
                clean = lambda s: re.sub(r"(?:[^\w.]|_)+", "", re.sub(r" \(\d+\)", "", s))
                if "\ufffd" not in filename and clean(filename) != clean(name):
                    problems.append(f"name {name!r} != {filename!r}")
    if not document["fail"]:
        try:
            subject = " ".join(str(email.header.make_header(email.header.decode_header(message.get("Subject", "(no subject)")))).split())
        except (LookupError, UnicodeError, email.errors.HeaderParseError):
            subject = None
        if subject and "\ufffd" not in subject and "".join(document["blocks"][0][1].split()) != "".join(subject.split()):
            problems.append(f"subject {document['blocks'][0][1]!r} != {subject!r}")
    tally["DIFFER" if problems else "agree"] += 1
    notes = {k: v for k, v in result["report"].items() if k not in ("parts", "attachments", "content_ids_dropped")}
    if problems:
        print("DIFFER", path, problems, notes)
print(dict(tally))
