#!/usr/bin/env python3
"""Independent reference extraction for corpus comparison (not run by CTest).

  oracle.py EXECUTABLE PYTHON CORPUS_DIRECTORY

EXECUTABLE is arken-fmt-hwp-hwp_tests (its --dump mode), PYTHON an interpreter that has pyhwp.
.hwp files are compared with the XML that pyhwp (hwp5proc xml) writes, .hwpx files with a reference reader
built on the Python standard library (zipfile, ElementTree). Compared: every block in order with
its kind, level, text, bold and italic, and every table cell at its position.
"""
import collections, json, os, re, subprocess, sys, zipfile
import xml.etree.ElementTree as ET


# hwp5proc xml, without the summary information that some writers omit.
PYHWP = """
import sys, hwp5.xmlmodel
class Empty:
    def events(self, **context):
        return iter(())
hwp5.xmlmodel.Hwp5File.summaryinfo = Empty()
from hwp5.hwp5proc import main
main()
"""


def blank(runs):
    return not "".join(r[0] for r in runs).strip(" \t\n")


class Para:
    def __init__(self, sink, kind, level):
        self.sink, self.kind, self.level = sink, kind, level
        self.runs, self.after = [], []

    def text(self, text, style):
        if not text:
            return
        if self.runs and self.runs[-1][1:] == list(style):
            self.runs[-1][0] += text
        else:
            self.runs.append([text, *style])

    def flush(self):
        if not blank(self.runs):
            self.sink.append({"k": self.kind, "l": self.level, "r": self.runs})
        self.runs = []

    def end(self):
        self.flush()
        self.sink.extend(self.after)

    def table(self, rows, cols, cells, caption, first):
        self.flush()
        if first:
            self.sink.extend(caption)
        if cells:
            grid = [["" for _ in range(cols)] for _ in range(rows)]
            for r, c, blocks in cells:
                grid[r][c] = flat(blocks)
            self.sink.append({"k": "t", "rows": grid})
        if not first:
            self.sink.extend(caption)


def flat(blocks):
    return "\n".join("\n".join("\t".join(row) for row in b["rows"]) if b["k"] == "t"
                     else "".join(r[0] for r in b["r"]) for b in blocks)


def outline(names):
    for name in names:
        m = re.fullmatch(r"(?:개요|Outline) *(\d{1,2})", name or "")
        if m and int(m[1]) <= 10:
            return int(m[1])
    return 0


def classify(head, level, style):
    if head == "none" and style:
        head, level = "outline", style - 1
    if head == "outline":
        return "h", min(level, 5) + 1
    if head in ("number", "bullet"):
        return ("o" if head == "number" else "b"), min(level, 8)
    return "p", 0


def hwp(tool, path):
    xml = subprocess.run([tool, "-I", "-c", PYHWP, "xml", path], capture_output=True, timeout=600).stdout
    # hwp5proc writes characters XML cannot hold for reserved codes
    root = ET.fromstring(re.sub(rb"&#(?:[0-8]|1[1245-9]|2\d|3[01]|14);", b"", xml))
    shapes = [(s.get("head-shape"), int(s.get("level"))) for s in root.iter("ParaShape")]
    chars = [(s.get("bold") == "1", s.get("italic") == "1") for s in root.iter("CharShape")]
    styles = [outline((s.get("local-name"), s.get("name"))) for s in root.iter("Style")]
    out = []

    def lists(node, name):
        return [e for e in node if e.tag == name]

    def paragraph(p, sink):
        head, level = shapes[int(p.get("parashape-id"))]
        para = Para(sink, *classify(head, level, styles[int(p.get("style-id"))]))
        style = (False, False)

        def walk(node):
            nonlocal style
            for e in node:
                if e.get("charshape-id") is not None:
                    style = chars[int(e.get("charshape-id"))]
                if e.tag == "Text":
                    para.text(e.text, style)
                elif e.tag == "ControlChar":
                    para.text({9: "\t", 10: "\n", 24: "-", 30: "\u00a0", 31: " "}.get(int(e.get("code")), ""), style)
                elif e.tag == "AutoNumbering":
                    if e.get("kind") != "page":
                        fix = [e.get(k) or "" for k in ("prefix", "suffix")]
                        para.text(fix[0].strip("\0") + e.get("number") + fix[1].strip("\0"), style)
                elif e.tag == "TableControl":
                    caption, first, cells = [], False, []
                    for c in lists(e, "TableCaption"):
                        first = c.get("position") in ("top", "left")
                        for q in c.iter("Paragraph"):
                            paragraph(q, caption)
                    body = e.find("TableBody")
                    for cell in (c for row in lists(body, "TableRow") for c in row):
                        blocks = []
                        for q in lists(cell, "Paragraph") + [q for s in lists(cell, "ColumnSet") for q in s]:
                            paragraph(q, blocks)
                        cells.append((int(cell.get("row")), int(cell.get("col")), blocks))
                    para.table(int(body.get("rows")), int(body.get("cols")), cells, caption, first)
                elif e.tag == "GShapeObjectControl":
                    objects(e)
                elif e.tag in ("FootNote", "EndNote", "Header", "Footer", "SectionDef", "HiddenComment", "MemoList"):
                    pass
                elif e.tag in ("LineSeg", "FieldStart", "FieldHyperLink", "FieldClickHere", "FieldUnknown") or e.tag.startswith("Field"):
                    walk(e)

        def objects(node):
            for e in node:
                if e.tag == "Paragraph":
                    paragraph(e, para.after)
                else:
                    objects(e)

        walk(p)
        para.end()

    def top(node):
        for e in node:
            paragraph(e, out) if e.tag == "Paragraph" else top(e)

    for section in root.iter("SectionDef"):
        top(section)
    return out


def local(e):
    return e.tag.rsplit("}", 1)[-1]


def hwpx(path):
    z = zipfile.ZipFile(path)
    names = z.namelist()
    head = ET.fromstring(z.read("Contents/header.xml"))
    chars, shapes, styles, out = {}, {}, {}, []
    for e in head.iter():
        kids = {local(c): c for c in e}
        if local(e) == "charPr":
            chars[e.get("id")] = ("bold" in kids, "italic" in kids)
        elif local(e) == "paraPr":
            h = kids.get("heading")
            shapes[e.get("id")] = (h.get("type").lower(), int(h.get("level"))) if h is not None else ("none", 0)
        elif local(e) == "style":
            styles[e.get("id")] = outline((e.get("name"), e.get("engName")))

    def paragraph(p, sink):
        para = Para(sink, *classify(*shapes.get(p.get("paraPrIDRef"), ("none", 0)), styles.get(p.get("styleIDRef"), 0)))
        deleted = False
        for run in (r for r in p if local(r) == "run"):
            style = chars.get(run.get("charPrIDRef"), (False, False))
            for e in run:
                if local(e) == "switch":
                    e = next(c for c in e if local(c) == "default")[0]
                t = local(e)
                if t == "t":
                    pieces = [("", e.text)] + [x for c in e for x in ((local(c), None), ("", c.tail))]
                    for tag, text in pieces:
                        if tag.startswith("delete"):
                            deleted = tag == "deleteBegin"
                        text = text or {"lineBreak": "\n", "tab": "\t", "nbSpace": "\u00a0", "fwSpace": " ", "hyphen": "-"}.get(tag)
                        if text and not deleted:
                            para.text(text, style)
                elif t == "compose":
                    para.text(e.get("composeText"), style)
                elif t == "dutmal":
                    a, b = ("".join(c.itertext()) for c in e)
                    para.text(a + "(" + b + ")" if b else a, style)
                elif t == "equation":
                    para.text("".join(c.text or "" for c in e if local(c) == "script"), style)
                elif t == "tbl":
                    caption, first, cells = [], False, []
                    for c in e:
                        if local(c) == "caption":
                            first = c.get("side") in ("TOP", "LEFT")
                            for q in (q for s in c for q in s if local(q) == "p"):
                                paragraph(q, caption)
                        for cell in c if local(c) == "tr" else ():
                            kids, blocks = {local(k): k for k in cell}, []
                            for q in kids["subList"]:
                                if local(q) == "p":
                                    paragraph(q, blocks)
                            cells.append((int(kids["cellAddr"].get("rowAddr")), int(kids["cellAddr"].get("colAddr")), blocks))
                    para.table(int(e.get("rowCnt")), int(e.get("colCnt")), cells, caption, first)
                elif t == "ctrl":
                    for n in (n for n in e if local(n) == "autoNum" and n.get("numType") not in ("PAGE", "TOTAL_PAGE")):
                        f = {local(k): k for k in n}.get("autoNumFormat")
                        fix = (f.get("prefixChar") or "", f.get("suffixChar") or "") if f is not None else ("", "")
                        para.text(fix[0] + n.get("num") + fix[1], style)
                elif t != "secPr":
                    objects(e, para)
        para.end()

    def objects(e, para):
        if local(e) == "textart":
            art = Para(para.after, "p", 0)
            art.text(e.get("text").replace("\u240d", "").replace("\u240a", "\n"), (False, False))
            art.end()
        for c in e:
            paragraph(c, para.after) if local(c) == "p" else objects(c, para)

    sections = [n for n in names if re.fullmatch(r"Contents/section\d+\.xml", n)]
    for name in sorted(sections, key=lambda n: int(re.search(r"\d+", n)[0])):
        for p in ET.fromstring(z.read(name)):
            if local(p) == "p":
                paragraph(p, out)
    return out


def main():
    executable, tool, corpus = sys.argv[1:4]
    counts, blocks = collections.Counter(), collections.Counter()
    for directory, _, files in os.walk(corpus):
        for name in sorted(files):
            kind = name.lower().rsplit(".", 1)[-1]
            if kind not in ("hwp", "hwpx"):
                continue
            path = os.path.join(directory, name)
            run = subprocess.run([executable, "--dump", kind, path], capture_output=True, timeout=600)
            lines = run.stdout.decode("utf-8").split("\n")
            status = json.loads(lines[0]) if run.returncode == 0 else {"error": "CRASH"}
            try:
                want = hwp(tool, path) if kind == "hwp" else hwpx(path)
            except Exception as error:
                want = None
                reason = type(error).__name__ + " " + str(error)[:80]
            if status["error"] != "none":
                key = "failed " + status["error"]
                print(kind, key, "| reference:", "reads" if want is not None else reason, "|", path)
            elif want is None:
                key = "reference failed"
                print(kind, key, reason, path)
            else:
                got = [json.loads(line) for line in lines[1:] if line]
                key = "same" if got == want else "DIFFERENT"
                blocks[kind] += len(got)
                if got != want:
                    at = next((i for i, (a, b) in enumerate(zip(got, want)) if a != b), min(len(got), len(want)))
                    print(kind, key, path, "block", at, len(got), len(want))
                    print("   got ", json.dumps(got[at:at + 1], ensure_ascii=False)[:600])
                    print("   want", json.dumps(want[at:at + 1], ensure_ascii=False)[:600])
            counts[kind + " " + key] += 1
    print(dict(counts), dict(blocks))


if __name__ == "__main__":
    main()
