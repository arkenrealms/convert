"""Independent check of written EPUB files with Python's zipfile, expat and html.parser.

  epub_oracle.py <test executable> <new or old output directory>   emit books, then check them
  epub_oracle.py --check <directory>                               check every .epub in a directory
"""
import html.parser, os, posixpath, re, shutil, subprocess, sys, urllib.parse, zipfile
import xml.etree.ElementTree as ET

X, O, D, N = ("{http://www.w3.org/1999/xhtml}", "{http://www.idpf.org/2007/opf}",
              "{http://purl.org/dc/elements/1.1/}", "{http://www.daisy.org/z3986/2005/ncx/}")
C = "{urn:oasis:names:tc:opendocument:xmlns:container}"
EPUB_TYPE = "{http://www.idpf.org/2007/ops}type"
VOID = {"br", "hr", "link", "meta"}


class Html(html.parser.HTMLParser):
    """The same file read as HTML must nest the same way: many readers use an HTML parser."""

    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.stack, self.text = [], []

    def handle_starttag(self, tag, attrs):
        if tag not in VOID:
            self.stack.append(tag)

    def handle_startendtag(self, tag, attrs):
        assert tag in VOID, "self-closed " + tag

    def handle_endtag(self, tag):
        assert self.stack and self.stack.pop() == tag, "HTML nesting at " + tag

    def handle_data(self, data):
        self.text.append(data)


def check(path):
    raw = open(path, "rb").read()
    assert raw[:4] == b"PK\x03\x04" and raw[30:58] == b"mimetypeapplication/epub+zip"
    with zipfile.ZipFile(path) as z:
        assert z.testzip() is None
        infos = z.infolist()
        assert infos[0].filename == "mimetype" and infos[0].compress_type == zipfile.ZIP_STORED
        assert infos[0].header_offset == 0 and not infos[0].extra and infos[0].file_size == 20
        names = [i.filename for i in infos]
        assert len(set(names)) == len(names)
        parts = {n: z.read(n) for n in names}
    trees = {n: ET.fromstring(b) for n, b in parts.items() if n != "mimetype" and not n.endswith(".css")}
    ids = {}
    for n, t in trees.items():
        found = [e.get("id") for e in t.iter() if e.get("id") is not None]
        assert len(found) == len(set(found)), "duplicate id in " + n
        assert all(re.fullmatch(r"[A-Za-z][\w.-]*", i) for i in found)
        ids[n] = set(found)

    def resolve(base, href):
        url = urllib.parse.urlsplit(href)
        assert not url.scheme and not url.netloc
        target = posixpath.normpath(posixpath.join(posixpath.dirname(base), urllib.parse.unquote(url.path)))
        assert target in parts, "%s -> %s" % (base, href)
        assert not url.fragment or url.fragment in ids[target], href
        return target

    rootfile = trees["META-INF/container.xml"].find("%srootfiles/%srootfile" % (C, C))
    opf_name = rootfile.get("full-path")
    opf = trees[opf_name]
    assert opf.tag == O + "package" and opf.get("version") == "3.0"
    md = opf.find(O + "metadata")
    identifier = [e.text for e in md.findall(D + "identifier") if e.get("id") == opf.get("unique-identifier")]
    assert len(identifier) == 1 and identifier[0]
    if identifier[0].startswith("urn:uuid:"):
        assert re.fullmatch(r"urn:uuid:[0-9a-f]{8}-[0-9a-f]{4}-8[0-9a-f]{3}-[89ab][0-9a-f]{3}-[0-9a-f]{12}", identifier[0])
    assert md.find(D + "title").text.strip() and md.find(D + "language").text
    modified = [e.text for e in md.findall(O + "meta") if e.get("property") == "dcterms:modified"]
    assert len(modified) == 1 and re.fullmatch(r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ", modified[0])
    for meta in md.findall(O + "meta"):
        refines = meta.get("refines")
        assert refines is None or refines[1:] in ids[opf_name]
    items = {i.get("id"): i for i in opf.findall("%smanifest/%sitem" % (O, O))}
    paths = {k: resolve(opf_name, i.get("href")) for k, i in items.items()}
    assert set(paths.values()) | {"mimetype", "META-INF/container.xml", opf_name} == set(names)
    spine = opf.find(O + "spine")
    order = [paths[r.get("idref")] for r in spine.findall(O + "itemref")]
    assert order and len(order) == len(set(order))
    nav = [paths[k] for k, i in items.items() if "nav" in (i.get("properties") or "").split()]
    assert len(nav) == 1
    for k, i in items.items():
        kind = {".xhtml": "application/xhtml+xml", ".ncx": "application/x-dtbncx+xml", ".css": "text/css"}[os.path.splitext(paths[k])[1]]
        assert i.get("media-type") == kind

    toc = [e for e in trees[nav[0]].iter(X + "nav") if e.get(EPUB_TYPE) == "toc"]
    assert len(toc) == 1 and [e.tag for e in toc[0]] == [X + "h1", X + "ol"]
    for e in toc[0].iter(X + "li"):
        assert [c.tag for c in e] in ([X + "a"], [X + "a", X + "ol"])
    links = [(resolve(nav[0], a.get("href")), a.get("href"), "".join(a.itertext())) for a in toc[0].iter(X + "a")]
    ncx = trees[paths[spine.get("toc")]]
    points = [(p.find(N + "content").get("src"), p.find("%snavLabel/%stext" % (N, N)).text) for p in ncx.iter(N + "navPoint")]
    assert points == [(href, text) for _, href, text in links] and points
    assert [p.get("playOrder") for p in ncx.iter(N + "navPoint")] == [str(i + 1) for i in range(len(points))]
    depth = lambda e: 1 + max((depth(c) for c in e.findall(N + "navPoint")), default=0)
    heads = {m.get("name"): m.get("content") for m in ncx.iter(N + "meta")}
    assert heads["dtb:uid"] == identifier[0] and int(heads["dtb:depth"]) == depth(ncx.find(N + "navMap")) - 1
    positions = [order.index(t) for t, _, _ in links]
    assert positions == sorted(positions)

    for n in order + nav:
        tree = trees[n]
        assert tree.tag == X + "html" and tree.get("lang") == md.find(D + "language").text
        assert all(e.tag.startswith(X) for e in tree.iter())
        assert tree.find("%shead/%stitle" % (X, X)).text
        for link in tree.iter(X + "link"):
            resolve(n, link.get("href"))
        if n not in nav:
            for a in tree.iter(X + "a"):
                url = urllib.parse.urlsplit(a.get("href"))
                assert url.scheme.lower() in ("http", "https", "ftp", "mailto", "tel"), a.get("href")
                assert not re.search(r'[\s<>"\\^`{|}]', a.get("href"))
        reader = Html()
        reader.feed(parts[n].decode("utf-8"))
        reader.close()
        assert not reader.stack
        assert "".join(reader.text).split() == "".join(tree.itertext()).split(), "HTML and XML readings differ in " + n
    return len(order)


def main():
    if sys.argv[1] == "--check":
        directory = sys.argv[2]
    else:
        directory = sys.argv[2]
        shutil.rmtree(directory, ignore_errors=True)
        os.makedirs(directory)
        subprocess.run([sys.argv[1], "--emit", directory], check=True)
    files = sorted(f for f in os.listdir(directory) if f.endswith(".epub"))
    assert files
    chapters = 0
    for name in files:
        try:
            chapters += check(os.path.join(directory, name))
        except Exception as error:
            raise SystemExit("%s: %s: %s" % (name, type(error).__name__, error))
        for tool in (["unzip", "-tqq"], ["7z", "t", "-bso0", "-bsp0"]):
            if shutil.which(tool[0]) and len(files) < 400:
                subprocess.run(tool + [os.path.join(directory, name)], check=True, stdout=subprocess.DEVNULL)
    print("%d books, %d content documents passed" % (len(files), chapters))


main()
