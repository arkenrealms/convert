"""Independent check of the pages written by WriteHtml.

usage: python3 -I html_oracle.py DIRECTORY

For every N.page / N.json pair in DIRECTORY, parses the page with Python's html.parser,
requires strictly balanced markup with only the expected elements, attributes and link
schemes, rebuilds the document from the page and compares it with the model dump.
"""
import html.parser
import json
import os
import sys
import urllib.parse

VOID = {"meta", "br", "hr"}
ATTRIBUTES = {"a": {"href"}, "code": {"class"}, "meta": {"charset"}}
PARENTS = {
    "html": {None}, "head": {"html"}, "body": {"html"}, "meta": {"head"}, "title": {"head"},
    "ul": {"body", "li"}, "ol": {"body", "li"}, "li": {"ul", "ol"}, "table": {"body"}, "thead": {"table"},
    "tbody": {"table"}, "tr": {"thead", "tbody"}, "td": {"tr"}, "th": {"tr"}, "blockquote": {"body"}, "hr": {"body"},
    "pre": {"body"}, "code": {"pre"}, "p": {"body", "blockquote"}, **{f"h{i}": {"body"} for i in range(1, 7)},
}
INLINE = {"a", "strong", "em", "br"}
PARAGRAPH, HEADING, ITEM, TABLE, QUOTE, RULE, CODE = range(7)


class Page(html.parser.HTMLParser):
    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.stack, self.blocks, self.doctype, self.after_break = [], [], 0, False

    def handle_decl(self, decl):
        assert decl == "DOCTYPE html" and not self.stack, decl
        self.doctype += 1

    def handle_comment(self, data):
        raise AssertionError("comment")

    handle_pi = unknown_decl = handle_comment

    def handle_starttag(self, tag, attrs):
        parent = self.stack[-1] if self.stack else None
        assert {name for name, _ in attrs} <= ATTRIBUTES.get(tag, set()), (tag, attrs)
        if tag in INLINE:
            assert parent in {"p", "li", "td", "th", "a", "strong", "em"} or parent in PARENTS and parent[0] == "h" and parent[1:].isdigit(), (tag, parent)
        else:
            assert parent in PARENTS[tag], (tag, parent)
        attrs = dict(attrs)
        if tag == "br":
            self.text("\n")
            self.after_break = True
        if tag == "a":
            self.link = attrs["href"]
            assert self.link.lower().startswith(("http://", "https://", "mailto:")), self.link
        if tag == "li":
            depth = sum(t in ("ul", "ol") for t in self.stack) - 1
            self.blocks.append([ITEM, depth, int(parent == "ol"), "", [], []])
        elif tag == "p":
            self.blocks.append([QUOTE if parent == "blockquote" else PARAGRAPH, 0, 0, "", [], []])
        elif tag[0] == "h" and tag[1:].isdigit():
            self.blocks.append([HEADING, int(tag[1]), 0, "", [], []])
        elif tag == "hr":
            self.blocks.append([RULE, 0, 0, "", [], []])
        elif tag == "code":
            self.blocks.append([CODE, 0, 0, attrs.get("class", "language-")[9:], [], []])
        elif tag == "table":
            self.blocks.append([TABLE, 0, 0, "", [], []])
        elif tag == "tr":
            self.blocks[-1][5].append([])
        elif tag in ("td", "th"):
            self.blocks[-1][5][-1].append([])
        if tag not in VOID:
            self.stack.append(tag)

    def handle_endtag(self, tag):
        assert tag not in VOID and self.stack and self.stack.pop() == tag, tag

    def handle_startendtag(self, tag, attrs):
        raise AssertionError("self-closing " + tag)

    def handle_data(self, data):
        inline = {"p", "li", "td", "th", "a", "strong", "em", "code"}
        parent = self.stack[-1] if self.stack else None
        if parent == "title":
            return
        if parent in inline or parent and parent[0] == "h" and parent[1:].isdigit():
            if self.after_break:
                assert data.startswith("\n")
                data = data[1:]
            if parent != "code":  # Every line break of the text is a <br>; a bare line feed is layout.
                data = data.replace("\n", "")
            self.text(data)
        else:
            assert not data.strip(), (parent, data)
        self.after_break = False

    def text(self, data):
        if not data:
            return
        self.after_break = False
        block = self.blocks[-1]
        runs = block[5][-1][-1] if block[0] == TABLE else block[4]
        run = [data, self.link if "a" in self.stack else "", int("strong" in self.stack), int("em" in self.stack)]
        if runs and runs[-1][1:] == run[1:]:
            runs[-1][0] += data
        else:
            runs.append(run)


def allowed(link):
    lower = link.lower()
    return lower.startswith(("http://", "https://", "mailto:"))


def canonical(runs, strip=False):
    out = []
    for text, link, bold, italic in runs:
        text = text.replace("\r\n", "\n").replace("\r", "\n")
        run = [text, urllib.parse.unquote(link) if allowed(link) else "", bold, italic]
        if out and out[-1][1:] == run[1:]:
            out[-1][0] += text
        else:
            out.append(run)
    return out


def visible(runs):
    return any(run[0].replace("\xa0", " ").strip(" \t\n\r\f") for run in runs)


def expected_runs(runs):
    """The model's runs as they should be shown: a link around white space only is plain space."""
    groups = []
    for run in runs:
        if groups and groups[-1][0][1] == run[1]:
            groups[-1].append(run)
        else:
            groups.append([run])
    return canonical([run if visible(group) else [run[0], "", run[2], run[3]] for group in groups for run in group])


def check(page_path, model_path):
    with open(page_path, encoding="utf-8", newline="") as f:
        source = f.read()
    page = Page()
    page.feed(source)
    page.close()
    assert not page.stack and page.doctype == 1, "unbalanced"
    expected, depth = [], 0
    with open(model_path, encoding="utf-8", newline="") as f:
        for line in f.read().split("\n"):
            if not line:
                continue
            kind, level, ordered, language, runs, rows = json.loads(line)
            if kind == CODE:
                runs = [["".join(r[0] for r in runs), "", 0, 0]]
            if kind == ITEM:
                level = min(level, depth)
                depth = level + 1
            else:
                depth = 0
            expected.append([kind, level, ordered, language, expected_runs(runs),
                             [[expected_runs(cell) for cell in row] for row in rows]])
    actual = [[k, l, o, g, canonical(r), [[canonical(c) for c in row] for row in t]] for k, l, o, g, r, t in page.blocks]
    assert len(actual) == len(expected), ("block count", len(actual), len(expected))
    for a, e in zip(actual, expected):
        assert a == e, (a, e)


def main():
    directory = sys.argv[1]
    count = failures = 0
    for name in sorted(os.listdir(directory)):
        if not name.endswith(".page"):
            continue
        count += 1
        try:
            check(os.path.join(directory, name), os.path.join(directory, name[:-5] + ".json"))
        except Exception as error:  # Report every page, then fail.
            failures += 1
            print(f"{name}: {type(error).__name__}: {str(error)[:600]}", file=sys.stderr)
    print(f"html.parser oracle: {count} pages, {failures} failures")
    sys.exit(1 if failures or not count else 0)


main()
