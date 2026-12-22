"""Independent oracle for the OpenDocument writers.

  python3 -I odfw_oracle.py TEST_EXECUTABLE WORK_DIRECTORY
      [--schema DIR]   OASIS ODF 1.3 RELAX NG files, checked with xmllint
      [--odfpy DIR]    checkout of github.com/eea/odfpy
      [--soffice]      LibreOffice: CSV, text and PDF of the fixtures
      [--files DIR]    more written files to check against package rules, schema and odfpy

Without options only the Python standard library is used.
"""
import csv
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile

NS = {
    "office": "urn:oasis:names:tc:opendocument:xmlns:office:1.0",
    "text": "urn:oasis:names:tc:opendocument:xmlns:text:1.0",
    "table": "urn:oasis:names:tc:opendocument:xmlns:table:1.0",
    "style": "urn:oasis:names:tc:opendocument:xmlns:style:1.0",
    "manifest": "urn:oasis:names:tc:opendocument:xmlns:manifest:1.0",
    "xlink": "http://www.w3.org/1999/xlink",
    "dc": "http://purl.org/dc/elements/1.1/",
}
checks = 0


def check(ok, what):
    global checks
    checks += 1
    if not ok:
        raise SystemExit("FAILED: " + what)


def q(name):
    prefix, local = name.split(":")
    return "{%s}%s" % (NS[prefix], local)


def plain(element):
    """Paragraph text under the ODF rules, for content without collapsible space."""
    out = element.text or ""
    for child in element:
        if child.tag == q("text:s"):
            out += " " * int(child.get(q("text:c"), "1"))
        elif child.tag == q("text:tab"):
            out += "\t"
        elif child.tag == q("text:line-break"):
            out += "\n"
        else:
            out += plain(child)
        out += child.tail or ""
    return out


def package(path):
    media = {".odt": "text", ".ods": "spreadsheet"}[path.suffix]
    media = "application/vnd.oasis.opendocument." + media
    raw = path.read_bytes()
    check(raw[30:38] == b"mimetype" and raw[38:38 + len(media)] == media.encode(), f"{path}: mimetype position")
    with zipfile.ZipFile(path) as archive:
        check(archive.testzip() is None, f"{path}: CRC")
        infos = archive.infolist()
        names = [info.filename for info in infos]
        check(names == ["mimetype", "META-INF/manifest.xml", "content.xml", "styles.xml", "meta.xml"], f"{path}: members {names}")
        check(infos[0].compress_type == zipfile.ZIP_STORED and not infos[0].extra, f"{path}: mimetype storage")
        check(all(info.date_time == (1980, 1, 1, 0, 0, 0) for info in infos), f"{path}: timestamps")
        parts = {name: archive.read(name) for name in names[1:]}
    trees = {name: ET.fromstring(data) for name, data in parts.items()}
    listed = {e.get(q("manifest:full-path")): e.get(q("manifest:media-type")) for e in trees["META-INF/manifest.xml"]}
    check(listed == {"/": media, "content.xml": "text/xml", "styles.xml": "text/xml", "meta.xml": "text/xml"}, f"{path}: manifest {listed}")
    # Every style reference resolves.
    defined = set()
    for name in ("content.xml", "styles.xml"):
        for element in trees[name].iter():
            if element.get(q("style:name")):
                defined.add(element.get(q("style:name")))
    for element in trees["content.xml"].iter():
        for attribute in ("text:style-name", "table:style-name", "style:data-style-name", "style:parent-style-name"):
            used = element.get(q(attribute))
            check(used is None or used in defined, f"{path}: undefined style {used}")
    return parts, trees


def schema(documents, directory, work):
    """Validates every distinct part; compiling the schema dominates, so files go in batches."""
    queues = {"OpenDocument-v1.3-manifest-schema.rng": {}, "OpenDocument-v1.3-schema.rng": {}}
    skipped = 0
    for path, parts in documents:
        for name, data in parts.items():
            # The one extension attribute (LibreOffice's error marker) is foreign to the schema.
            data = re.sub(rb' calcext:value-type="error"| xmlns:calcext="[^"]*"', b"", data)
            if len(data) > 200_000:  # xmllint's RELAX NG engine needs minutes for a long table.
                skipped += 1
                continue
            queue = queues["OpenDocument-v1.3-manifest-schema.rng" if "manifest" in name else "OpenDocument-v1.3-schema.rng"]
            queue.setdefault(data, f"{path} {name}")
    print(f"schema: {sum(map(len, queues.values()))} distinct parts, {skipped} large parts skipped")
    for rng, queue in queues.items():
        targets = {}
        for index, (data, label) in enumerate(queue.items()):
            target = work / f"part-{len(targets)}-{index}.xml"
            target.write_bytes(data)
            targets[str(target)] = label
        names = list(targets)
        for start in range(0, len(names), 200):
            batch = names[start:start + 200]
            done = subprocess.run(["xmllint", "--huge", "--noout", "--nonet", "--relaxng", str(directory / rng), *batch], capture_output=True, text=True)
            valid = {line[:-len(" validates")] for line in done.stderr.splitlines() if line.endswith(" validates")}
            for name in batch:
                check(name in valid, f"{targets[name]}: {done.stderr[-1500:]}")


def rich_odt(trees):
    text = trees["content.xml"].find("office:body/office:text", NS)
    heads = [(h.get(q("text:outline-level")), plain(h)) for h in text.findall("text:h", NS)]
    check(heads == [("1", "Report & <Summary>"), ("2", "Unicode \u00e9\u20ac\U0001F600"), ("6", "Level six")], f"headings {heads}")
    links = [(a.get(q("xlink:href")), plain(a)) for a in text.iter(q("text:a"))]
    check(links == [('https://example.org/?a=1&b="2"', "the site"), ("mailto:a@example.org", "mail")], f"links {links}")
    paragraphs = [plain(p) for p in text.findall("text:p", NS)]
    check("  two  leading, three   inner, trailing   more\ttab \n after break end " in paragraphs, f"spaces {paragraphs}")
    check("int main() {\n    return  0;\n\n\t// done\n}" in paragraphs, "preformatted text")

    def tree(element):
        return [[[plain(c) if c.tag == q("text:p") else (c.get(q("text:style-name"))[0], tree(c)) for c in item] for item in element]][0]
    lists = [(l.get(q("text:style-name"))[0], tree(l)) for l in text.findall("text:list", NS)]
    check(lists[0] == ("N", [["first"], ["second", ("L", [["nested bullet", ("N", [["deep number"]])]]), ("N", [["nested number"]])], ["third"]]), f"list {lists[0]}")
    check(lists[1] == ("L", [["bullet\nwith break"]]) and lists[2] == ("N", [["restarts"]]), "later lists")
    cells = [[" ".join(plain(p) for p in cell) for cell in row] for row in text.iter(q("table:table-row"))]
    check(cells == [["Name", "Qty"], ["a b", ""], ["", "x\ny"]], f"table {cells}")
    check(trees["meta.xml"].findtext("office:meta/dc:title", None, NS) == "Oracle & title", "title")


def rich_ods(trees):
    table = trees["content.xml"].find("office:body/office:spreadsheet/table:table", NS)
    check(table.get(q("table:name")) == "Data & <more>", "sheet name")
    rows = [list(row) for row in table.findall("table:table-row", NS)]
    check(len(rows) == 8 and all(len(row) == 5 for row in rows), "sheet shape")
    kinds = [[cell.get(q("office:value-type"), "") for cell in row] for row in rows]
    check(kinds[1] == ["string", "float", "boolean", "date", "string"] and kinds[4] == [""] * 5 and kinds[5][3] == "time", f"types {kinds}")
    check(float(rows[1][1].get(q("office:value"))) == 1234.5 and float(rows[3][1].get(q("office:value"))) == 0.001, "values")
    check(rows[6][3].get(q("office:time-value")) == "PT125H00M00.500S", "duration")
    check("\n".join(plain(p) for p in rows[3][0]) == "line one\n\n line three\n", "cell lines")


def odfpy(path, trees):
    from odf import teletype
    from odf.opendocument import load
    from odf.table import Table, TableCell
    from odf.text import A, H, P
    document = load(str(path))
    content = trees["content.xml"]
    counts = [(H, "text:h"), (P, "text:p"), (A, "text:a"), (Table, "table:table"), (TableCell, "table:table-cell")]
    body = content.find("office:body", NS)
    for kind, tag in counts:
        check(len(document.body.getElementsByType(kind)) == sum(1 for _ in body.iter(q(tag))), f"{path}: odfpy {tag} count")
    ours = [plain(p) for p in body.iter(q("text:p"))]
    # odfpy drops a text:tab or text:s only in old releases; compare modulo white space.
    theirs = [teletype.extractText(p) for p in document.body.getElementsByType(P)]
    check([re.sub(r"\s+", "", t) for t in ours] == [re.sub(r"\s+", "", t) for t in theirs], f"{path}: odfpy text")


def soffice(emitted, work):
    def convert(source, to, suffix):
        subprocess.run(["soffice", f"-env:UserInstallation=file://{work}/profile", "--headless", "--convert-to", to, "--outdir", str(work), str(source)],
                       check=True, capture_output=True, timeout=300)
        return work / (source.stem + suffix)
    sheet = convert(emitted / "rich.ods", 'csv:Text - txt - csv (StarCalc):44,34,76,1,,0,false,true,false', ".csv")
    rows = list(csv.reader(sheet.open(encoding="utf-8", newline="")))
    check(rows[1] == ['a & <b> "q" \'r\'', "1234.5", "TRUE", "2024-02-29", "#DIV/0!"], f"LibreOffice row {rows[1]}")
    check(rows[2][0] == "  lead  two\ttab " and rows[2][3] == "2024-02-29 23:59:58", f"LibreOffice row {rows[2]}")
    check(rows[3][0] == "line one\n\n line three\n" and rows[3][3] == "1999-12-31 00:00:00.125", f"LibreOffice row {rows[3]}")
    check(rows[5][0] == "=1+1" and rows[5][3] == "07:08:09", f"LibreOffice row {rows[5]}")
    # LibreOffice shows two decimals for elapsed time.
    check(rows[6][3].startswith("125:00:00.50") and rows[7][0] == "007" and rows[7][3] == "1969-07-20", f"LibreOffice rows {rows[6:]}")
    text = convert(emitted / "rich.odt", "txt:Text (encoded):UTF8", ".txt").read_text(encoding="utf-8-sig")
    lines = [line.strip() for line in text.splitlines()]
    for expected in ("1. first", "2. second", "3. third", "1. restarts", "1. deep number", "1. nested number", "\u25e6 nested bullet"):
        check(expected in lines, f"LibreOffice text lacks {expected!r}: {text}")
    if shutil.which("pdfinfo"):
        for name, pages in (("rich", 1), ("options", 2)):
            pdf = convert(emitted / f"{name}.odt", "pdf", ".pdf")
            info = subprocess.run(["pdfinfo", str(pdf)], check=True, capture_output=True, text=True).stdout
            check(int(re.search(r"Pages:\s+(\d+)", info)[1]) == pages, f"{name}.pdf pages: {info}")
            check(("letter" in info) == (name == "options"), f"{name}.pdf page size: {info}")


def main():
    arguments = sys.argv[1:]
    executable, work = arguments[0], pathlib.Path(arguments[1]).resolve()
    options = dict(zip(arguments[2::1], arguments[3::1] + [""]))
    rng = pathlib.Path(options["--schema"]) if "--schema" in options else None
    if "--odfpy" in options:
        sys.path.insert(0, options["--odfpy"])
    if work.exists():
        shutil.rmtree(work)
    emitted = work / "files"
    subprocess.run([executable, "--emit", str(emitted)], check=True)
    files = sorted(emitted.iterdir())
    check(len(files) == 5, "emitted files")
    if "--files" in options:
        files += sorted(p for p in pathlib.Path(options["--files"]).iterdir() if p.suffix in (".odt", ".ods"))
    documents = []
    for path in files:
        parts, trees = package(path)
        if path.parent == emitted and path.stem == "rich":
            (rich_odt if path.suffix == ".odt" else rich_ods)(trees)
        documents.append((path, parts))
        if "--odfpy" in options:
            odfpy(path, trees)
    if rng:
        schema(documents, rng, work)
    if "--soffice" in options:
        with tempfile.TemporaryDirectory(dir=work) as directory:
            soffice(emitted, pathlib.Path(directory))
    print(f"OpenDocument writer oracle passed: {len(files)} files, {checks} checks")


main()
