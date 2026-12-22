#!/usr/bin/env python3
"""Independent check of the FictionBook reader and writer over a directory of .fb2 files.

usage: python3 -I oracle.py <test executable> <corpus directory> <work directory> [FictionBook.xsd]

The expectations come from xml.etree (Expat) alone: book title, authors, headings with
levels, all body text in order, bold and italic characters, external links, tables and image
counts. With the schema of gribuser/fb2 and lxml, every written book is validated too.
Not part of ctest: the corpus is other people's files and is never committed.
"""
import collections, glob, html.entities, json, os, re, subprocess, sys
import xml.etree.ElementTree as ET

FATAL = {"undefined entity", "not well-formed (invalid token)", "mismatched tag", "syntax error", "no element found", "unclosed token",
         "junk after document element", "XML or text declaration not at start of entity"}
local = lambda e: e.tag.rsplit("}", 1)[-1] if isinstance(e.tag, str) else None
squeeze = lambda s: "".join(c for c in s if c not in " \t\r\n")
collapse = lambda s: re.sub("[ \t\r\n]+", " ", s).strip(" ")


def parse(raw, encoding, ignored):
    """Expat over the text; the two documented leniencies are normalised first."""
    text = raw.decode({"utf-8": "utf-8-sig", "ibm866": "cp866"}.get(encoding, encoding))
    text = re.sub(r"^\ufeff?\s*<\?xml[^>]*\?>", "", text)
    text = re.sub(r"&([A-Za-z][A-Za-z0-9]*);", lambda m: m[0] if m[1] in ("amp", "lt", "gt", "quot", "apos") or m[1] not in html.entities.name2codepoint
                  else chr(html.entities.name2codepoint[m[1]]), text)
    for prefix in set(re.findall(r"[<\s]([A-Za-z_][\w.-]*):[A-Za-z]", text)) - {"xml", "xmlns"}:
        if not re.search(r"xmlns:%s\s*=" % re.escape(prefix), text):
            text = re.sub(r"<((?:[\w.-]+:)?FictionBook)", r'<\1 xmlns:%s="urn:x"' % prefix, text, count=1)
    return ET.fromstring(text.encode("utf-8"))


def all_code(e, code=False):
    """True when the element has text and all of it is inside code."""
    pieces = []
    def visit(x, code):
        pieces.append((x.text or "", code))
        for k in x:
            visit(k, code or local(k) == "code")
            pieces.append((k.tail or "", code))
    visit(e, code)
    pieces = [c for t, c in pieces if squeeze(t)]
    return bool(pieces) and all(pieces)


class Expected:
    def __init__(self, root):
        self.headings, self.text, self.bold, self.italic = [], [], 0, 0
        self.links, self.tables, self.images, self.inside = [], [], 0, 0
        info = root.find("{*}description/{*}title-info")
        self.title = ""
        if info is not None:
            for t in info.findall("{*}book-title"):
                self.title = self.title or collapse("".join(t.itertext()))
            self.images += len(info.findall("{*}coverpage"))
            names = []
            for a in info.findall("{*}author"):
                part = lambda n: collapse("".join("".join(x.itertext()) for x in a.findall("{*}" + n)[-1:]))
                full = " ".join(p for p in map(part, ("first-name", "middle-name", "last-name")) if p) or part("nickname")
                if full:
                    names.append(full)
            if self.title:
                self.headings.append((1, squeeze(self.title)))
                self.text.append(self.title)
            self.text.append(", ".join(names))
        bodies = [b for b in root if local(b) == "body"]
        is_notes = lambda i, b: i > 0 and (b.get("name") or "").strip().lower() in ("notes", "comments", "footnotes")
        for i, b in enumerate(bodies):
            if not is_notes(i, b):
                self.walk(b, 1, False, False, None, False, i == 0)
        mark = len(self.text)
        for i, b in enumerate(bodies):
            if is_notes(i, b):
                self.walk(b, 1, False, False, None, True, False)
        if squeeze("".join(self.text[mark:])):
            self.text.insert(mark, "Notes")
            self.headings.append((2, "Notes"))

    def add(self, text, bold, italic, link):
        text = squeeze(text or "")
        if not text:
            return
        self.text.append(text)
        self.bold += len(text) * bold
        self.italic += len(text) * italic
        if link:
            if self.links and self.links[-1][0] is link:
                self.links[-1][2] += text
            else:
                self.links.append([link, collapse(link["href"]), text])

    def walk(self, e, depth, bold, italic, link, notes, first):
        kids = [(local(k), k) for k in e]
        me = local(e)
        self.add(e.text, bold, italic, link)
        for name, k in kids:
            if name is None or name == "binary":
                pass
            elif name == "title" and me in ("section", "body") and not notes:
                mark, b, i, l = len(self.text), self.bold, self.italic, len(self.links)
                self.walk(k, depth, bold, italic, link, notes, False)
                title = "".join(self.text[mark:])
                if me == "body" and first and self.title and title == squeeze(self.title) and \
                        collapse(k.text or "" if not len(k) else " ".join("".join(p.itertext()) for p in k)) == self.title:
                    del self.text[mark:], self.links[l:]
                    self.bold, self.italic = b, i
                elif title:
                    self.headings.append((min(depth, 6), title))
            else:
                target = link
                if name == "a":
                    href = collapse(next((v for n, v in k.attrib.items() if n.rsplit("}", 1)[-1] == "href"), ""))
                    target = {"href": href} if href and href[0] != "#" and len(href.encode()) <= 4096 else None
                self.images += name == "image"
                holder = name in ("cite", "epigraph", "annotation", "title", "stanza", "td", "th")
                if name in ("p", "subtitle", "text-author") and not self.inside and all_code(k):
                    self.text.append(squeeze("".join(k.itertext())))  # a line of a code block has no formatting
                    self.add(k.tail, bold, italic, link)
                    self.images += sum(local(x) == "image" for x in k.iter())
                    continue
                self.inside += holder
                self.walk(k, depth + (name == "section"), bold or name in ("strong", "subtitle") or name == "title", italic or name == "emphasis",
                          target, notes, False)
                self.inside -= holder
                if name == "table":
                    self.tables.append(sum(1 for r in k if local(r) == "tr" and any(local(c) in ("td", "th") for c in r)))
            self.add(k.tail, bold, italic, link)


class Actual:
    def __init__(self, blocks):
        self.headings, self.text, self.bold, self.italic, self.links, self.tables = [], [], 0, 0, [], []
        for kind, level, runs, rows in blocks:
            if kind == 1:
                self.headings.append((level, squeeze("".join(r[0] for r in runs))))
            if kind == 3:
                self.tables.append(len(rows))
                assert len({len(r) for r in rows}) == 1
            for cell in [runs] + [c for r in rows for c in r]:
                for text, link, bold, italic in cell:
                    text = squeeze(text)
                    self.text.append(text)
                    self.bold += len(text) * bold
                    self.italic += len(text) * italic
                    if link and text:
                        self.links.append((link, text))


def main():
    tool, corpus, work = sys.argv[1:4]
    schema = None
    if len(sys.argv) > 4:
        import lxml.etree as LX
        schema = LX.XMLSchema(LX.parse(sys.argv[4]))
    os.makedirs(work, exist_ok=True)
    files = sorted(glob.glob(corpus + "/*.fb2"))
    rows = []
    for i in range(0, len(files), 200):
        rows += subprocess.run([tool, "--extract", work] + files[i:i + 200], check=True, capture_output=True, text=True).stdout.splitlines()
    outcome, bad = collections.Counter(), []
    problem = lambda f, what: bad.append((os.path.basename(f), what))
    for row in rows:
        f, code, *more = row.split("\t")
        if not more:
            problem(f, code)
            continue
        encoding, ignored = more
        raw = open(f, "rb").read()
        outcome[code] += 1
        if code != "none":
            try:
                root = ET.fromstring(raw)
            except ET.ParseError as e:
                outcome["  rejected by Expat too"] += 1
                continue
            except (LookupError, ValueError):
                continue
            outcome["  rejected although well-formed: " + code + " <" + (local(root) or "") + ">"] += 1
            print("rejected", os.path.basename(f), code, local(root))
            continue
        outcome["  read as " + encoding + (" against the declaration" if ignored == "1" else "")] += 1
        try:
            ET.fromstring(raw)
        except Exception as e:
            outcome["  read although Expat says: " + re.sub(":.*", "", str(e))] += 1
        got = json.load(open(os.path.join(work, os.path.basename(f) + ".json")))
        try:
            want = Expected(parse(raw, encoding, ignored))
        except Exception as e:
            problem(f, "oracle cannot parse: %r" % e)
            continue
        have = Actual(got["blocks"])
        a, b = squeeze("".join(want.text)), "".join(have.text)
        if a != b:
            n = next((i for i, (x, y) in enumerate(zip(a, b)) if x != y), min(len(a), len(b)))
            problem(f, "text differs at %d: want %r have %r; %s" % (n, a[n - 20:n + 30], b[n - 20:n + 30], {k: v for k, v in got.items() if k != "blocks"}))
        if want.headings != have.headings:
            d = next(((x, y) for x, y in zip(want.headings, have.headings) if x != y), (len(want.headings), len(have.headings)))
            problem(f, "headings differ: %r" % (d,))
        if (want.bold, want.italic) != (have.bold, have.italic):
            problem(f, "emphasis differs: %r" % ((want.bold, want.italic, have.bold, have.italic),))
        if "".join(l[1] + l[2] for l in want.links) != "".join(l + t for l, t in have.links):
            merged = lambda ls: [x for x in ls]
            w, h = collections.Counter(), collections.Counter()
            for _, l, t in want.links:
                w[l] += len(t)
            for l, t in have.links:
                h[l] += len(t)
            if w != h:
                problem(f, "links differ")
        if want.tables != have.tables:
            problem(f, "tables differ: %r %r" % (want.tables, have.tables))
        if want.images != got["images"]:
            problem(f, "images differ: %r %r" % (want.images, got["images"]))
        outcome["  characters"] += len(b)
        outcome["  headings"] += len(have.headings)
        outcome["  links"] += len(want.links)
        outcome["  tables"] += len(have.tables)
        outcome["  images counted"] += got["images"]
        for k in ("unknown", "misplaced", "stray", "stray_dropped", "skipped", "entities", "merged"):
            outcome["  files with " + k] += got[k] > 0
        # The written book: same text again (list markers cannot occur), and valid against the schema.
        out = os.path.join(work, os.path.basename(f) + ".out.fb2")
        again = Actual(json.load(open(os.path.join(work, os.path.basename(f) + ".again.json")))["blocks"])
        x, y = "".join(have.text), "".join(again.text)
        if x != y and not (have.headings[:1] != again.headings[:1] and y.endswith(x)):
            problem(f, "re-reading the written book changes its text")
        if (have.bold, have.italic, have.tables) != (again.bold, again.italic, again.tables):
            problem(f, "re-reading the written book changes emphasis or tables")
        if schema is not None:
            if not schema.validate(LX.parse(out)):
                problem(f, "schema: %s" % str(schema.error_log[0])[:300])
            outcome["  written books checked against the schema"] += 1
    for k, v in outcome.items():
        print("%7d %s" % (v, k))
    for f, what in bad[:60]:
        print("PROBLEM", f, what)
    print("files:", len(files), "problems:", len(bad))
    return 1 if bad else 0


sys.exit(main())
