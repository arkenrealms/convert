"""Compares the reader with the Python "mobi" package (KindleUnpack) on real files.

    pip install mobi
    python3 -I oracle_compare.py <arken-fmt-mobi-mobi_tests> <file.mobi|.azw3|.prc>...

The oracle unpacks a book to book.html (MOBI 6) or an EPUB (KF8). Both sides are reduced
to their characters without white space; the reader's own leading title heading is allowed.
Manual tool, not part of CTest: the oracle and the corpus are never dependencies.
"""
import contextlib, difflib, html.parser, io, os, re, shutil, subprocess, sys, zipfile
sys.path = [p for p in sys.path if p not in ("", os.getcwd())]
import mobi

SKIP = {"head", "script", "style", "svg", "math", "title", "guide", "metadata"}
VOID = {"br", "img", "hr", "meta", "link", "input", "col", "base", "param", "image"}

class Text(html.parser.HTMLParser):
    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.out, self.skip = [], []
    def handle_starttag(self, tag, attrs):
        if tag == "body": self.skip = []
        elif tag in SKIP: self.skip.append(tag)
    def handle_startendtag(self, tag, attrs): pass
    def handle_endtag(self, tag):
        if tag in self.skip: del self.skip[self.skip.index(tag):]
    def handle_data(self, data):
        if not self.skip: self.out.append(data)

def squeeze(text): return re.sub(r"[\s\u00a0\x00-\x1f\x7f]+", "", text)
def characters(data, encoding):
    parser = Text()
    parser.feed(data.decode(encoding, "replace"))
    parser.close()
    return squeeze("".join(parser.out))

def oracle(path):
    with contextlib.redirect_stdout(io.StringIO()):
        directory, result = mobi.extract(path)
    try:
        if result.endswith(".epub"):
            with zipfile.ZipFile(result) as z:
                names = sorted(n for n in z.namelist() if re.search(r"part\d+\.xhtml$", n))
                return "".join(characters(z.read(n), "utf-8") for n in names)
        data = open(result, "rb").read()
        encoding = "utf-8" if re.search(rb"charset=utf-8", data[:2000], re.I) else "cp1252"
        return characters(data, encoding)
    finally:
        shutil.rmtree(directory, ignore_errors=True)

def main():
    same = different = failed = 0
    for path in sys.argv[2:]:
        name = os.path.basename(path)[-60:]
        run = subprocess.run([sys.argv[1], "--text", path], capture_output=True)
        try: expected = oracle(path)
        except Exception as error: expected = None; reason = type(error).__name__ + " " + str(error)[:60]
        if run.returncode:
            failed += 1
            print("REJECT", name, run.stdout.decode().strip(), "| oracle:", reason if expected is None else f"{len(expected)} characters")
            continue
        if expected is None:
            failed += 1
            print("ORACLE", name, reason)
            continue
        text = run.stdout.decode("utf-8")
        got, body = squeeze(text), squeeze(text.split("\n", 1)[1])
        if expected in (got, body):
            same += 1
            print("same  ", name, len(expected))
            continue
        different += 1
        print("DIFF  ", name, "ours", len(got), "oracle", len(expected))
        at = next((i for i, (a, b) in enumerate(zip(body, expected)) if a != b), min(len(body), len(expected)))
        print("   at", at, repr(body[max(0, at - 20):at + 40]), "|", repr(expected[max(0, at - 20):at + 40]))
    print(f"same {same}, different {different}, rejected or no oracle {failed}")
main()
