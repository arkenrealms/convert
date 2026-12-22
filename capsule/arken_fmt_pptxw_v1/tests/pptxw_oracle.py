"""Independent oracle for the PPTX writer.

  pptxw_oracle.py <test executable>                     the built-in fixtures (CTest)
  pptxw_oracle.py <test executable> --corpus DIR...     every docx/rtf/pptx/odt/odp/epub below DIR
  options: --xsd DIR (ECMA-376 transitional schemas, needs lxml)  --office N (render every N-th deck with LibreOffice)

Each presentation is checked against the JSON dump of the document model it was made from:
package structure with zipfile/ElementTree, content with python-pptx.
"""
import collections, json, os, posixpath, re, subprocess, sys, tempfile, zipfile
import xml.etree.ElementTree as ET
try:
    import pptx
    from pptx.enum.shapes import PP_PLACEHOLDER
except ImportError:
    print("python-pptx is not installed")
    sys.exit(77)

A = "{http://schemas.openxmlformats.org/drawingml/2006/main}"
R = "{http://schemas.openxmlformats.org/officeDocument/2006/relationships}"
RELS = "{http://schemas.openxmlformats.org/package/2006/relationships}Relationship"


def need(ok, what):
    if not ok:
        raise AssertionError(what)


def package(path):
    with zipfile.ZipFile(path) as z:
        need(z.testzip() is None, "CRC")
        names = z.namelist()
        need(len(names) == len(set(n.lower() for n in names)), "duplicate names")
        need(all(i.date_time == (1980, 1, 1, 0, 0, 0) for i in z.infolist()), "timestamps")
        parts = {n: ET.fromstring(z.read(n)) for n in names}
    types = parts["[Content_Types].xml"]
    ns = "{http://schemas.openxmlformats.org/package/2006/content-types}"
    overrides = {e.get("PartName")[1:] for e in types.iter(ns + "Override")}
    need(overrides == {n for n in names if not n.endswith(".rels") and n != "[Content_Types].xml"}, "content types")
    for name, root in parts.items():
        used = {v for e in root.iter() for k, v in e.attrib.items() if k.startswith(R)}
        rels = posixpath.join(posixpath.dirname(name), "_rels", posixpath.basename(name) + ".rels")
        known = {e.get("Id") for e in parts[rels].iter(RELS)} if rels in parts else set()
        need(used <= known, "dangling relationship in " + name)
        if re.match(r"ppt/slides/slide\d+\.xml$", name):
            need(known - used == {"rId1"}, "unused relationship in " + name)
            ids = [e.get("id") for e in root.iter() if e.tag.endswith("}cNvPr")]
            need(len(ids) == len(set(ids)), "shape ids in " + name)
        if name.endswith(".rels"):
            base = posixpath.dirname(posixpath.dirname(name))
            for e in root.iter(RELS):
                if e.get("TargetMode") != "External":
                    need(posixpath.normpath(posixpath.join(base, e.get("Target"))) in parts, "target of " + name)
    return parts


# U+FFFD and white space are ignored: positions of both are the writer's business.
IGNORED = re.compile("[\\s\ufffd\ufffe\uffff\x00-\x20\x0b]+|_x[0-9A-F]{4}_")
def dense(text):
    return IGNORED.sub("", text)


def deck_chunks(path):
    """(kind, text) in reading order; kind: title, para, table (list of rows)."""
    out = []
    for slide in pptx.Presentation(path).slides:
        for shape in slide.shapes:
            if shape.has_text_frame:
                title = shape.is_placeholder and shape.placeholder_format.type in (PP_PLACEHOLDER.TITLE, PP_PLACEHOLDER.CENTER_TITLE)
                for p in shape.text_frame.paragraphs:
                    out.append(("title" if title else "para", p.text, p))
            else:
                need(shape.has_table, "unexpected shape")
                rows = [[c.text_frame.text for c in r.cells] for r in shape.table.rows]
                need(len({len(r) for r in rows}) == 1 and len(rows[0]) == len(shape.table.columns), "table grid")
                out.append(("table", rows, shape))
    return out


def shown(runs):
    text = ""
    for i, (t, link, b, it) in enumerate(runs):
        alone = not any(r[0] for r in runs if r[1] == link)
        first = i == 0 or runs[i - 1][1] != link
        if not t and link and alone and first and re.match("(?i)(https?|mailto):", link):
            text += "\0LINK\0"
        text += t
    return text


def content(model, chunks, rows_split):
    """All source text is in the deck, in order, plus only the documented repetitions."""
    source, tables = "", []
    for b in model["blocks"]:
        if b["kind"] == "table":
            tables.append(b)
        else:
            source += dense(shown(b["runs"]) if b["kind"] != "code_block" else "".join(r[0] for r in b["runs"]))
    need("LINK" not in source or "\0" not in source, "marker")
    at, titles = 0, [dense(model["title"])] if model["title"] else []
    for kind, text, _ in chunks:
        if kind == "table":
            continue
        d = dense(text)
        if source.startswith(d, at):  # A source title may itself end in "(continued)".
            at += len(d)
        elif kind == "title" and (text.endswith("(continued)") or text.endswith("\u2026") or d in titles):
            pass
        else:
            raise AssertionError("text differs at %d: %r, expected %r" % (at, d[:80], source[at:at + 80]))
        if kind == "title":
            titles.append(d)
    need(at == len(source), "missing text: %r" % source[at:at + 80])
    # Tables: every non-empty cell, in order when nothing had to be cut.
    cells = [dense(shown(c)) for t in tables for r in t["rows"] for c in r]
    found = [dense(c) for kind, rows, _ in chunks if kind == "table" for r in rows for c in r]
    if rows_split:
        want, have = collections.Counter("".join(cells)), collections.Counter("".join(found))
        need(all(have[k] >= v for k, v in want.items()), "table characters missing")
    else:
        want, have = collections.Counter(c for c in cells if c), collections.Counter(c for c in found if c)
        need(all(have[k] >= v for k, v in want.items()), "table cells missing: %r" % list((want - have).items())[:3])
        need(set(have) <= set(want), "unexpected table cells")


def fixtures(directory):
    p = pptx.Presentation(os.path.join(directory, "rich.pptx"))
    need((p.slide_width, p.slide_height) == (12192000, 6858000), "16:9")
    need([l.name for l in p.slide_layouts] == ["Title Slide", "Title and Content"], "layouts")
    slides = list(p.slides)
    need([s.shapes.title.text if s.shapes.title else None for s in slides]
         == ["Quarterly report", "Overview", "Code & <markup>", "Numbers", None, "\u05e9\u05dc\u05d5\u05dd"], "titles")
    need(slides[0].slide_layout.name == "Title Slide" and slides[0].placeholders[1].text == "Prepared for the board", "title slide")
    need(p.core_properties.title == "Quarterly report" and p.core_properties.created is None, "core properties")
    body = slides[1].placeholders[1].text_frame.paragraphs
    need([(q.text, q.level) for q in body] == [("Plain, bold and italic and both.", 0), ("First", 0), ("Nested", 1), ("Deeper", 2), ("Second", 0),
        ("One", 0), ("Sub one", 1), ("Sub two", 1), ("Two", 0), ("Detail", 0), ("Quoted text", 0)], "levels")
    need([(r.text, bool(r.font.bold), bool(r.font.italic)) for r in body[0].runs] == [("Plain, ", False, False), ("bold", True, False),
        (" and ", False, False), ("italic", False, True), (" and ", False, False), ("both", True, True), (".", False, False)], "runs")
    bullets = [("none" if q._p.pPr.find(A + "buNone") is not None else "number" if q._p.pPr.find(A + "buAutoNum") is not None else "bullet") for q in body]
    need(bullets == ["none"] + ["bullet"] * 4 + ["number"] * 4 + ["none"] * 2, "bullets")
    need(body[9].runs[0].font.bold and body[10].runs[0].font.italic, "heading and quote")
    code, links = slides[2].placeholders[1].text_frame.paragraphs
    need(code.text == 'int main() {\v    return 0; // "a" < b && c\v\v\tx();\v}', "code %r" % code.text)
    need(all(r.font.name == "Courier New" for r in code.runs), "code font")
    need([(r.text, r.hyperlink.address) for r in links.runs if r.hyperlink.address]
         == [("the site", "https://example.com/a%20b?q=1&r=2#top"), ("mail", "mailto:a@example.com")], "links")
    shapes = list(slides[3].shapes)
    need([s.has_table for s in shapes if not s.is_placeholder] == [True, False] and shapes[2].table.first_row, "table shapes")
    need([[c.text for c in r.cells] for r in shapes[2].table.rows] == [["Name", "Value", "Note"], ["Alpha", "1", ""], ["Beta\vline two", "2", ""]], "cells")
    need([q.text for q in shapes[3].text_frame.paragraphs] == ["After the table", "Bullet after"], "text box")
    tops = [(s.top, s.top + s.height) for s in shapes[1:]]
    need(all(a[1] <= b[0] for a, b in zip(tops, tops[1:])), "overlapping shapes")
    p = pptx.Presentation(os.path.join(directory, "rich-4x3.pptx"))
    need((p.slide_width, p.slide_height) == (9144000, 6858000), "4:3")
    # Numbering of the 70 item list, recomputed with PowerPoint's rules, against the model's.
    p = pptx.Presentation(os.path.join(directory, "long.pptx"))
    got = []
    for s in p.slides:
        if s.shapes.title is None or not s.shapes.title.text.startswith("Long list"):
            continue
        counts = {}
        for q in s.placeholders[1].text_frame.paragraphs:
            n = q._p.pPr.find(A + "buAutoNum")
            for level in [l for l in counts if l > q.level]:
                del counts[level]
            counts[q.level] = counts.get(q.level, int(n.get("startAt", "1")) - 1) + 1
            got.append((q.text, q.level, counts[q.level]))
    want, top = [], 0
    for i in range(70):
        if i % 10 == 3:
            want.append(("Item %d" % i, 1, 1))
        else:
            top += 1
            want.append(("Item %d" % i, 0, top))
    need(got == want, "continued numbering")
    # Everything stays on the slide.
    for name in os.listdir(directory):
        if name.endswith(".pptx"):
            p = pptx.Presentation(os.path.join(directory, name))
            for s in p.slides:
                for x in s.shapes:
                    need(x.left >= 0 and x.left + x.width <= p.slide_width and x.top + x.height <= p.slide_height, "shape off the slide in " + name)


class Schemas:
    def __init__(self, directory):
        from lxml import etree
        self.etree = etree
        self.pml = etree.XMLSchema(etree.parse(os.path.join(directory, "pml.xsd")))
        self.dml = etree.XMLSchema(etree.parse(os.path.join(directory, "dml-main.xsd")))

    def check(self, path):
        with zipfile.ZipFile(path) as z:
            for n in z.namelist():
                if n.startswith("ppt/") and n.endswith(".xml"):
                    schema = self.dml if "/theme" in n or "tableStyles" in n else self.pml
                    root = self.etree.fromstring(z.read(n))
                    need(schema.validate(root), "%s: %s" % (n, schema.error_log.last_error))


def office(path, slides, directory):
    subprocess.run(["soffice", "-env:UserInstallation=file://" + directory + "/profile", "--headless", "--convert-to", "pdf", "--outdir", directory, path],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, timeout=300)
    pdf = os.path.join(directory, os.path.splitext(os.path.basename(path))[0] + ".pdf")
    info = subprocess.run(["pdfinfo", pdf], check=True, capture_output=True, text=True).stdout
    need(int(re.search(r"Pages:\s+(\d+)", info).group(1)) == slides, "LibreOffice page count")


def check(base, schemas):
    with open(base + ".json", encoding="utf-8", errors="replace") as f:
        model = json.load(f)
    package(base + ".pptx")
    chunks = deck_chunks(base + ".pptx")
    content(model, chunks, model["rows_split"])
    if schemas:
        schemas.check(base + ".pptx")
    return model


def main():
    arguments, corpus, xsd, every, mode = sys.argv[1:], [], None, 0, None
    executable = arguments.pop(0)
    for a in arguments:
        if a.startswith("--"):
            mode = a
        elif mode == "--corpus":
            corpus.append(a)
        elif mode == "--xsd":
            xsd = a
        elif mode == "--office":
            every = int(a)
    schemas = Schemas(xsd) if xsd else None
    with tempfile.TemporaryDirectory() as directory:
        if not corpus:
            subprocess.run([executable, "--fixtures", directory], check=True)
            bases = sorted({os.path.splitext(n)[0] for n in os.listdir(directory)})
            need(len(bases) == 7, "fixtures")
            for b in bases:
                model = check(os.path.join(directory, b), schemas)
                if every:
                    office(os.path.join(directory, b + ".pptx"), model["slides"], directory)
            fixtures(directory)
            print("PPTX oracle: %d presentations agree with python-pptx %s" % (len(bases), pptx.__version__))
            return 0
        counts, failures, slides = collections.Counter(), 0, 0
        files = [os.path.join(d, n) for c in corpus for d, _, ns in sorted(os.walk(c)) for n in sorted(ns) if re.search(r"\.(docx|rtf|pptx|odt|odp|epub)$", n)]
        for i, f in enumerate(files):
            kind, base = f.rsplit(".", 1)[1], os.path.join(directory, "x%d" % i)
            done = subprocess.run([executable, "--convert", f, base], capture_output=True, text=True)
            if done.returncode == 2:
                counts[kind + " refused by the reader"] += 1
                continue
            try:
                need(done.returncode == 0, done.stderr)
                model = check(base, schemas)
                if every and i % every == 0:
                    office(base + ".pptx", model["slides"], directory)
                    counts["rendered"] += 1
                counts[kind] += 1
                slides += model["slides"]
            except Exception as error:
                failures += 1
                print("FAILED", f, type(error).__name__, str(error)[:300])
            for n in os.listdir(directory):
                if n.startswith("x%d." % i):
                    os.remove(os.path.join(directory, n))
        print(dict(counts), "slides:", slides, "failures:", failures)
        return 1 if failures else 0


sys.exit(main())
