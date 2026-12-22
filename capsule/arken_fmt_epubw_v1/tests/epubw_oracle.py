"""Independent structural oracle for the EPUB writer: Python standard library only.

usage: epubw_oracle.py TEST_EXECUTABLE     writes the fixtures and checks each with its expected text
       epubw_oracle.py --check FILE...     checks the structure of any written book
"""
import posixpath
import re
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path
from urllib.parse import unquote
from xml.etree import ElementTree as ET

X = "{http://www.w3.org/1999/xhtml}"
OPF = "{http://www.idpf.org/2007/opf}"
DC = "{http://purl.org/dc/elements/1.1/}"
NCX = "{http://www.daisy.org/z3986/2005/ncx/}"
OPS = "{http://www.idpf.org/2007/ops}"
CONTAINER = "{urn:oasis:names:tc:opendocument:xmlns:container}"
FLOW = {"p", "h1", "h2", "h3", "h4", "h5", "h6", "ul", "ol", "table", "blockquote", "pre", "hr"}
INLINE = {"a", "strong", "em", "br", "span"}
CONTENT = {"body": FLOW, "blockquote": {"p"}, "ul": {"li"}, "ol": {"li"}, "li": INLINE | {"ul", "ol"}, "table": {"thead", "tbody"}, "thead": {"tr"}, "tbody": {"tr"},
           "tr": {"td", "th"}, "pre": {"code"}, "code": {"span"}, "br": set(), "hr": set()}


def need(ok, what):
    if not ok:
        raise AssertionError(what)


def local(element):
    need(element.tag.startswith(X), f"foreign element {element.tag}")
    return element.tag[len(X):]


def model(element):
    """Content model of the XHTML subset, iteratively (nested lists are shallow, documents are not)."""
    pending = [element]
    while pending:
        e = pending.pop()
        allowed = CONTENT.get(local(e), INLINE)
        for child in e:
            need(local(child) in allowed, f"{local(child)} inside {local(e)}")
            pending.append(child)
        if local(e) in {"body", "ul", "ol", "table", "tbody", "thead", "tr", "blockquote"}:
            need(not (e.text or "").strip() and all(not (c.tail or "").strip() for c in e), f"stray text in {local(e)}")
        if local(e) in {"ul", "ol", "tr", "tbody", "table", "blockquote"}:
            need(len(e) > 0, f"empty {local(e)}")


def texts(body):
    out = []

    def inline(e, parts):
        parts.append(e.text or "")
        for c in e:
            if local(c) in ("ul", "ol"):
                continue
            if local(c) == "br":
                parts.append("\n")
            else:
                inline(c, parts)
            parts.append(c.tail or "")

    def walk(e):
        for c in e:
            name = local(c)
            if c.get("hidden"):
                continue
            if name in ("p", "td", "th", "pre", "li") or re.fullmatch("h[1-6]", name):
                if not (name == "li" and c.get("class") == "gap"):
                    parts = []
                    inline(c, parts)
                    out.append("".join(parts))
                if name == "li":
                    walk(c)
            else:
                walk(c)
    walk(body)
    return out


def outline_nav(ol):
    out = []
    for li in ol:
        need(local(li) == "li" and local(li[0]) == "a" and len(li) <= 2, "nav item")
        need("".join(li[0].itertext()).strip(), "empty nav label")
        out.append(("".join(li[0].itertext()), li[0].get("href"), outline_nav(li[1]) if len(li) == 2 else []))
        need(len(li) == 1 or (local(li[1]) == "ol" and len(li[1])), "nested nav list")
    return out


def outline_ncx(parent):
    return [(p.findtext(f"{NCX}navLabel/{NCX}text"), p.find(f"{NCX}content").get("src"), outline_ncx(p)) for p in parent.findall(f"{NCX}navPoint")]


def depth(outline):
    return 1 + max((depth(o[2]) for o in outline), default=0) if outline else 0


def check(path, expected=None):
    raw = Path(path).read_bytes()
    need(raw[:4] == b"PK\x03\x04" and raw[30:58] == b"mimetypeapplication/epub+zip" and raw[8:10] == b"\0\0" and raw[28:30] == b"\0\0", "mimetype position or storage")
    with zipfile.ZipFile(path) as z:
        need(z.testzip() is None, "CRC")
        infos = z.infolist()
        names = [i.filename for i in infos]
        need(names[0] == "mimetype" and infos[0].compress_type == zipfile.ZIP_STORED and infos[0].header_offset == 0, "mimetype member")
        need(len(set(names)) == len(names), "duplicate members")
        need(all(i.date_time == (1980, 1, 1, 0, 0, 0) for i in infos), "a clock leaked into the archive")
        parts = {n: z.read(n) for n in names}
    xml = {n: ET.fromstring(b) for n, b in parts.items() if n.endswith((".xml", ".opf", ".ncx", ".xhtml"))}
    root = xml["META-INF/container.xml"].find(f"{CONTAINER}rootfiles/{CONTAINER}rootfile")
    need(root.get("media-type") == "application/oebps-package+xml", "rootfile type")
    opf_path = root.get("full-path")
    base = posixpath.dirname(opf_path)
    package = xml[opf_path]
    need(package.tag == OPF + "package" and package.get("version") == "3.0", "package")
    metadata = package.find(OPF + "metadata")
    uid = [e.text for e in metadata.findall(DC + "identifier") if e.get("id") == package.get("unique-identifier")]
    need(len(uid) == 1 and re.fullmatch(r"urn:uuid:[0-9a-f]{8}-[0-9a-f]{4}-8[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}", uid[0]), "identifier")
    need(metadata.findtext(DC + "title").strip() and metadata.findtext(DC + "language"), "title or language")
    modified = [e.text for e in metadata.findall(OPF + "meta") if e.get("property") == "dcterms:modified"]
    need(len(modified) == 1 and re.fullmatch(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ", modified[0]), "dcterms:modified")
    items = {i.get("id"): i for i in package.find(OPF + "manifest")}
    listed = {posixpath.join(base, unquote(i.get("href"))) for i in items.values()}
    need(len(items) == len(package.find(OPF + "manifest")) == len(listed), "manifest ids or hrefs repeat")
    need(listed == set(names) - {"mimetype", "META-INF/container.xml", opf_path}, "manifest and archive differ")
    spine = package.find(OPF + "spine")
    order = [items[r.get("idref")].get("href") for r in spine]
    need(len(order) == len(set(order)) and order, "spine")
    need(set(order) == {i.get("href") for i in items.values() if i.get("media-type") == "application/xhtml+xml" and i.get("properties") != "nav"}, "spine and manifest differ")
    ncx = xml[posixpath.join(base, items[spine.get("toc")].get("href"))]
    nav_item, = [i for i in items.values() if i.get("properties") == "nav"]
    nav = xml[posixpath.join(base, nav_item.get("href"))]

    ids = {}
    for name, tree in xml.items():
        found = [e.get("id") for e in tree.iter() if e.get("id")]
        need(len(found) == len(set(found)), "duplicate ids in " + name)
        ids[name] = set(found)

    def resolves(source, href):
        target, _, fragment = href.partition("#")
        part = posixpath.normpath(posixpath.join(posixpath.dirname(source), unquote(target))) if target else source
        need(part in parts and (not fragment or fragment in ids[part]), f"{source}: {href} does not resolve")

    for name, tree in xml.items():
        for e in tree.iter():
            for key in ("href", "src"):
                href = e.get(key)
                if href is not None and not re.match(r"(https?|ftp)://.|mailto:.|tel:.", href, re.I):
                    resolves(name, href)
    toc, = [n for n in nav.iter(X + "nav") if n.get(OPS + "type") == "toc"]
    outline = outline_nav(toc.find(X + "ol"))
    need(outline and outline == outline_ncx(ncx.find(NCX + "navMap")), "nav.xhtml and toc.ncx differ")
    heads = {m.get("name"): m.get("content") for m in ncx.iter(NCX + "meta")}
    need(heads["dtb:uid"] == uid[0] and int(heads["dtb:depth"]) == depth(outline), "NCX head")
    points = [int(p.get("playOrder")) for p in ncx.iter(NCX + "navPoint")]
    need(points == list(range(1, len(points) + 1)), "playOrder")

    flat = []
    stack = outline[::-1]
    while stack:
        entry = stack.pop()
        flat.append(entry[1])
        stack.extend(entry[2][::-1])
    positions = [order.index(h.partition("#")[0]) for h in flat] if len(order) < 500 else [0]
    need(positions == sorted(positions), "contents are not in reading order")
    actual = []
    for href in order:
        tree = xml[posixpath.join(base, href)]
        need(tree.tag == X + "html" and tree.find(X + "head/" + X + "title").text.strip(), "html or title")
        need(b"\x00" not in parts[posixpath.join(base, href)], "NUL")
        body = tree.find(X + "body")
        model(body)
        actual += texts(body)
    if expected is not None:
        need(actual == expected, "text differs: " + next((repr((a[:80], b[:80])) for a, b in zip(actual, expected) if a != b), f"{len(actual)} != {len(expected)}"))
    return len(order), len(flat)


def main():
    if sys.argv[1] == "--check":
        bad = 0
        for path in sys.argv[2:]:
            try:
                check(path)
            except (AssertionError, ET.ParseError, KeyError, ValueError) as error:
                bad += 1
                print(f"{path}: {error!r}")
        print(f"{len(sys.argv) - 2 - bad} books valid, {bad} not")
        return bad != 0
    with tempfile.TemporaryDirectory() as directory:
        subprocess.run([sys.argv[1], "--write", directory], check=True)
        books = sorted(Path(directory).glob("*.epub"))
        need(len(books) >= 10, "fixtures missing")
        for book in books:
            expected = book.with_suffix(".txt").read_bytes().decode("utf-8").split("\x1e")[:-1]
            chapters, entries = check(book, expected)
            print(f"{book.name}: {chapters} chapters, {entries} contents entries, {len(expected)} texts")
    return 0


if __name__ == "__main__":
    sys.exit(main())
