#!/usr/bin/env python3
"""Independent check of the DOCX writer's output; not part of CTest.

  arken-fmt-docxw-docxw_tests --fixtures DIR
  python3 -I docxw_oracle.py DIR [--xsd WML_XSD] [--libreoffice]

For every NAME.docx in DIR:
  * zipfile tests every member; every part parses with xml.etree; every internal relationship resolves
  * with --xsd (needs lxml) document, styles, numbering and settings validate against the
    transitional WordprocessingML schema (wml.xsd of ISO/IEC 29500-4,
    next to the schemas it imports, xml.xsd included)
  * python-docx opens it and yields the styles, runs, emphasis, links and tables of NAME.json
  * with --libreoffice, headless Writer exports text whose list numbers, bullets aside, equal
    those of the plain-text writer in NAME.txt (files named lists-* only)
"""
import argparse, json, pathlib, posixpath, re, subprocess, sys, tempfile, zipfile
import xml.etree.ElementTree as ET
import docx
from docx.table import Table

W = "{http://schemas.openxmlformats.org/wordprocessingml/2006/main}"
R = "{http://schemas.openxmlformats.org/officeDocument/2006/relationships}"
REL = "{http://schemas.openxmlformats.org/package/2006/relationships}"


def package(path):
    with zipfile.ZipFile(path) as z:
        assert z.testzip() is None
        names = z.namelist()
        for info in z.infolist():
            assert info.date_time == (1980, 1, 1, 0, 0, 0)
            root = ET.fromstring(z.read(info))
            if info.filename.endswith(".rels"):
                base = posixpath.dirname(posixpath.dirname(info.filename))
                for r in root.iter(REL + "Relationship"):
                    if r.get("TargetMode") != "External":
                        assert posixpath.join(base, r.get("Target")) in names, r.get("Target")


def runs_of(paragraph):
    """(text, bold, italic, link) of a python-docx paragraph, adjacent equal ones merged."""
    out = []
    def add(run, link):
        item = [run.text, bool(run.bold), bool(run.italic), link]
        if not item[0]:
            return
        if out and out[-1][1:] == item[1:]:
            out[-1][0] += item[0]
        else:
            out.append(item)
    for inner in paragraph.iter_inner_content():
        if isinstance(inner, docx.text.hyperlink.Hyperlink):
            for run in inner.runs:
                add(run, inner.address)
        else:
            add(inner, "")
    return out


def structure(path, expected):
    document = docx.Document(str(path))
    numbering = document.part.numbering_part.element
    formats = {}
    for num in numbering.findall(W + "num"):
        abstract = num.find(W + "abstractNumId").get(W + "val")
        for a in numbering.findall(W + "abstractNum"):
            if a.get(W + "abstractNumId") == abstract:
                formats[num.get(W + "numId")] = [l.find(W + "numFmt").get(W + "val") for l in a.findall(W + "lvl")]
    got = list(document.iter_inner_content())
    want = []
    for block in expected:
        if block["style"] != "table":
            want.append(block)
            continue
        rows = [r for r in block["rows"] if r]
        columns = max(map(len, rows), default=0)
        for first in range(0, columns, 63):
            if want and want[-1]["style"] == "table":
                want.append(None)
            want.append({"style": "table", "rows": [r[first:first + 63] or [[]] for r in rows]})
    if not want or (want[-1] and want[-1]["style"] == "table"):
        want.append(None)  # the paragraph Word needs
    assert len(got) == len(want), (len(got), len(want))
    for g, w in zip(got, want):
        if w is None:
            assert not g.text and g.style.name == "Normal"
        elif w["style"] == "table":
            assert isinstance(g, Table) and g.style.name == "Table Grid" and len(g.rows) == len(w["rows"])
            for row, cells in zip(g.rows, w["rows"]):
                assert [runs_of(c.paragraphs[0]) for c in row.cells] == cells
                assert len(cells) + row.grid_cols_after == len(g.columns)
        else:
            assert g.style.style_id == w["style"], (g.style.style_id, w["style"])
            assert runs_of(g) == w["runs"], (runs_of(g), w["runs"])
            if w["style"] == "ListParagraph":
                n = g._p.pPr.numPr
                assert n.ilvl.val == w["level"]
                assert (formats[str(n.numId.val)][n.ilvl.val] == "decimal") == w["ordered"]
    return len(got)


def validate(path, schema):
    from lxml import etree
    count = 0
    with zipfile.ZipFile(path) as z:
        for name in ("document", "styles", "numbering", "settings"):
            tree = etree.fromstring(z.read(f"word/{name}.xml"), etree.XMLParser(huge_tree=True))
            assert schema.validate(tree), (name, schema.error_log.filter_from_errors()[0])
            count += 1
    return count


def numbers(text):
    """The marker of every 'item N' line, in order; bullets become '-'."""
    found = re.findall(r"^\s*(\S+)\s+(item \d+)\s*$", text, re.M)
    return [(m if m[0].isdigit() else "-", item) for m, item in found]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("directory", type=pathlib.Path)
    parser.add_argument("--xsd")
    parser.add_argument("--libreoffice", action="store_true")
    options = parser.parse_args()
    schema = None
    if options.xsd:
        from lxml import etree
        schema = etree.XMLSchema(etree.parse(options.xsd))
    files = sorted(options.directory.glob("*.docx"))
    blocks = parts = failed = lists = 0
    for path in files:
        try:
            package(path)
            blocks += structure(path, json.loads(path.with_suffix(".json").read_text("utf-8")))
            if schema:
                parts += validate(path, schema)
        except Exception as error:
            failed += 1
            print("FAILED", path.name, type(error).__name__, str(error)[:600])
    if options.libreoffice:
        with tempfile.TemporaryDirectory() as out:
            subprocess.run(["soffice", "--headless", f"-env:UserInstallation=file://{out}/profile", "--convert-to", "txt:Text (encoded):UTF8",
                            "--outdir", out, *map(str, files)], check=True, capture_output=True, timeout=1200)
            for path in files:
                text = pathlib.Path(out, path.stem + ".txt").read_text("utf-8-sig")
                if not path.name.startswith("lists-"):
                    continue
                want = numbers(path.with_suffix(".txt").read_text("utf-8"))
                lists += len(want)
                if not want or numbers(text) != want:
                    failed += 1
                    bad = next((pair for pair in zip(numbers(text), want) if pair[0] != pair[1]), "count")
                    print("FAILED numbering", path.name, bad)
    print(f"{len(files)} files, {blocks} body blocks, {parts} schema-valid parts, {lists} list markers, {failed} failures")
    return failed != 0


sys.exit(main())
