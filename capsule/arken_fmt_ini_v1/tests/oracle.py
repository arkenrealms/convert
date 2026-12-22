"""Independent oracles for arken_fmt_ini_v1, run by hand (not part of CTest):

    python3 -I oracle.py <ini_tests executable> [corpus directory]

configparser, javaproperties and python-dotenv (pip install javaproperties python-dotenv) and,
when a JDK is present, java.util.Properties. Seeded cases in both directions, then every
.ini/.cfg/.properties/.env file below the corpus directory, read as data only.
"""
import collections, configparser, io, json, logging, os, random, re, shutil, subprocess, sys, tempfile
import dotenv.parser, javaproperties

logging.disable(logging.CRITICAL)
EXE = sys.argv[1]
HERE = os.path.dirname(os.path.abspath(__file__))
random.seed(20261222)

def serve(mode, fmt, lines):
    done = subprocess.run([EXE, mode, fmt], input="".join(l + "\n" for l in lines), capture_output=True, text=True, encoding="utf-8", check=True)
    out = done.stdout.split("\n")[:-1]
    assert len(out) == len(lines), (len(out), len(lines))
    return out

def read(fmt, texts):
    return [x if x[0] == "!" else json.loads(x) for x in serve("--read", fmt, [t.encode("utf-8").hex() for t in texts])]

def hexed(s): return s.encode("utf-8").hex()

def write(fmt, models):  # {section or "": {key: value}}
    lines = [" ".join("/".join(map(hexed, (s, k, v))) for s, o in m.items() for k, v in o.items()) for m in models]
    return [None if x[0] == "!" else json.loads(x) for x in serve("--write", fmt, lines)]

def java(mode, lines):
    if not shutil.which("javac"): return None
    with tempfile.TemporaryDirectory() as d:
        subprocess.run(["javac", "-d", d, os.path.join(HERE, "Oracle.java")], check=True, capture_output=True)
        done = subprocess.run(["java", "-cp", d, "Oracle", mode], input="".join(l + "\n" for l in lines), capture_output=True, text=True, check=True)
    return done.stdout.split("\n")[:-1]

def parser():
    p = configparser.RawConfigParser(strict=False, allow_no_value=True, allow_unnamed_section=True, default_section="\0")
    p.optionxform = str
    return p

def by_configparser(text):
    p = parser()
    try: p.read_file(io.StringIO(text, newline=None))
    except (configparser.Error, AttributeError): return "!"
    out = dict(p[configparser.UNNAMED_SECTION]) if p.has_section(configparser.UNNAMED_SECTION) else {}
    for s in p.sections():
        if s is not configparser.UNNAMED_SECTION: out[s] = dict(p[s])
    return out

def by_dotenv(text):
    out = {}
    for b in dotenv.parser.parse_stream(io.StringIO(text, newline=None)):
        if b.error: return "!"
        if b.key is not None: out[b.key] = b.value
    return out

def by_javaproperties(text):
    try: return dict(javaproperties.loads(text))
    except javaproperties.InvalidUEscapeError: return "!"

def by_java(texts):
    found = java("load", [t.encode("utf-8").hex() for t in texts])
    if found is None: return None
    def pairs(x):
        if x == "!": return "!"
        return {k: v for k, v in (tuple(bytes.fromhex(h).decode("utf-16-be", "surrogatepass") for h in e.split("/")) for e in x.split(" ") if e)}
    return [pairs(x) for x in found]

def same(ours, theirs): return (isinstance(ours, str) and theirs == "!") or ours == theirs

def lone(text):  # java.lang.String and Python admit unpaired surrogates, which UTF-8 cannot carry
    try:
        for e in javaproperties.parse(text):
            if isinstance(e, javaproperties.KeyValue) and any("\ud800" <= c <= "\udfff" for c in e.key + e.value): return True
    except javaproperties.InvalidUEscapeError: pass
    return False

failed = 0
def report(title, results):
    global failed
    results = list(results)
    tally = collections.Counter(r[0] for r in results)
    print(f"{title}: {dict(tally)}")
    shown = 0
    for r in results:
        if r[0] == "DIFFERENT":
            failed += 1
            if shown < 5: print("   ", *map(repr, r[1:])); shown += 1

def judge(texts, ours, theirs):
    for t, a, b in zip(texts, ours, theirs):
        if same(a, b): yield ("rejected by both" if b == "!" else "equal",)
        elif isinstance(a, str) and "invalid_unicode" in a and (lone(t) or "\ufffd" in str(b)): yield ("unpaired surrogate",)
        # The JDK makes an empty key of a file that ends in a line holding only a backslash.
        elif re.search(r"(^|[\r\n])[ \t\f]*\\([\r\n][ \t\f\r\n]*)?$", t) and b != "!" and {**a, "": ""} == b: yield ("lone backslash at the end",)
        else: yield ("DIFFERENT", t, a, b)

def soup(pieces, most): return "".join(random.choice(pieces) for _ in range(random.randint(0, most)))

# ---- Seeded text read by both sides ----
N = 20000
word = ["a", "b", "key", "x.y", "1", "é", "😀", "-", "_"]
def ini_case():
    out = []
    for _ in range(random.randint(1, 8)):
        kind = random.randrange(9)
        indent = random.choice(["", "", "", " ", "\t", "  "])
        value = soup(word + [" ", " ", "=", ":", ";", "#", "[", "]", "\\", "'"], 6)
        out.append(["", "  ", indent + "; " + value, "# " + value, "[" + random.choice("stu") + "]", indent + random.choice("abc"),
                    indent + random.choice("abc") + random.choice(["=", " = ", ":", " : "]) + value,
                    "\t" + value, indent + random.choice("abc") + " =" + value][kind])
    return random.choice(["\n", "\n", "\r\n", "\r"]).join(out)
def prop_case(): return soup(word + [" ", "\t", "\f", "=", ":", "#", "!", "\\", "\\", "\\\n", "\n", "\n", "\r\n", "\r", "\\u00e9", "\\uD83D\\uDE00", "\\n", "\\t", "\\u"], 16)
def env_case(): return soup(word + [" ", "=", "=", "=", "#", " #", "'", "'", '"', '"', "\\", "\\n", "\n", "\n", "\r\n", "\r", "export ", "${A}", "\t"], 16)

cases = [ini_case() for _ in range(N)]
def ini_ok(t, a, b):
    # Outside configparser's rules by design: quotes, text after a header, a name used as key and section.
    if same(a, b): return ("rejected by both" if b == "!" else "equal",)
    if any(re.match(r"[^=:]*[=:]\s*'[^']*'\s*([;#].*)?$", l) for l in t.splitlines()): return ("single quotes removed",)
    if isinstance(a, str) and re.match(r"!(invalid_section|name_conflict)", a): return (a[1:].split()[0] + " by design",)
    return ("DIFFERENT", t, a, b)
report("ini read, configparser", [ini_ok(*x) for x in zip(cases, read("ini", cases), map(by_configparser, cases))])

cases = [prop_case() for _ in range(N)]
ours, theirs = read("properties", cases), by_java(cases)
if theirs: report("properties read, java.util.Properties", judge(cases, ours, theirs))
def jp_ok(t, a, b, j):
    if same(a, b): return ("rejected by both" if b == "!" else "equal",)
    if isinstance(a, str) and "invalid_unicode" in a and lone(t): return ("unpaired surrogate",)
    if j is not None and (same(a, j) or (a != j != "!" and {**a, "": ""} == j)): return ("javaproperties differs from Java",)
    return ("DIFFERENT", t, a, b)
report("properties read, javaproperties", [jp_ok(*x) for x in zip(cases, ours, map(by_javaproperties, cases), theirs or [None] * N)])

cases = [env_case() for _ in range(N)]
def env_ok(t, a, b):
    if same(a, b): return ("rejected by both" if b == "!" else "equal",)
    if re.search(r"=[ \t]+#", t): return ("comment after an empty value (fixed after python-dotenv 1.2)",)
    if re.search(r"(^|[\r\n])[ \t]*export[ \t]+([\r\n=#]|$)", t): return ("a variable named export",)
    return ("DIFFERENT", t, a, b)
report("env read, python-dotenv", [env_ok(*x) for x in zip(cases, read("env", cases), map(by_dotenv, cases))])

# ---- Seeded data written here, read by the oracle ----
def value(): return soup(word + [" ", " ", "=", ":", ";", "#", "\\", "'", '"', "\n", "\t", "$", "[", "]", "%"], 7)
models = [{s: {f"k{i}{soup(word, 2)}": value() for i in range(3)} for s in ("", "one", "two words")} for _ in range(N // 4)]
def expect_ini(m, text):
    if text is None: return ("DIFFERENT", m, text)
    p, quoted = by_configparser(text), False
    if p == "!": return ("DIFFERENT", m, text)
    for s, o in m.items():
        for k, v in o.items():
            got = (p.get(s, {}) if s else p).get(k)
            if got == v: continue
            if got is None or got[:1] != '"' or got[-1:] != '"': return ("DIFFERENT", v, got, text)
            quoted = True
    return ("equal but for values that need quotes",) if quoted else ("equal",)
report("ini write, configparser", [expect_ini(*x) for x in zip(models, write("ini", models))])
flat = [{"": {f"k{i}{soup(word + [' ', ':', '=', '!'], 3)}": value() for i in range(4)}} for _ in range(N // 4)]
texts = write("properties", flat)
report("properties write, javaproperties", [("equal",) if by_javaproperties(t) == m[""] else ("DIFFERENT", m, t) for m, t in zip(flat, texts)])
back = by_java(texts)
if back: report("properties write, java.util.Properties.load", [("equal",) if b == m[""] else ("DIFFERENT", m, t, b) for m, t, b in zip(flat, texts, back)])
single = [{"": {k: v}} for m in flat for k, v in list(m[""].items())[:1]]
stored = java("store", ["/".join(map(hexed, next(iter(m[""].items())))) for m in single])
if stored: report("properties write, bytes of Properties.store", [("equal",) if bytes.fromhex(j).decode("latin-1") == t else ("DIFFERENT", m, t, bytes.fromhex(j)) for m, t, j in zip(single, write("properties", single), stored)])
flat = [{"": {f"K{i}{soup(word, 2)}": value() for i in range(4)}} for _ in range(N // 4)]
report("env write, python-dotenv", [("equal",) if by_dotenv(t) == m[""] else ("DIFFERENT", m, t, by_dotenv(t)) for m, t in zip(flat, write("env", flat))])
if shutil.which("bash"):
    shell, plain = [], [{"": {f"K{i}": value().replace("$", "") for i in range(4)}} for _ in range(300)]
    for m, t in zip(plain, write("env", plain)):
        if re.search(r'"', t) and "\\" in t: shell.append(("skipped: escapes the shell reads differently",)); continue
        done = subprocess.run(["bash", "--norc", "-c", 'eval "$1"; printf "%s\\0" "$K0" "$K1" "$K2" "$K3"', "x", t], capture_output=True)
        shell.append(("equal",) if done.stdout.decode().split("\0")[:4] == list(m[""].values()) else ("DIFFERENT", m, t, done.stdout))
    report("env write, bash", shell)

# ---- Real files ----
if len(sys.argv) > 2:
    found = collections.defaultdict(list)
    for root, dirs, names in os.walk(sys.argv[2]):
        dirs[:] = sorted(d for d in dirs if d != ".git")
        for name in sorted(names):
            path = os.path.join(root, name)
            fmt = {"ini": "ini", "cfg": "ini", "properties": "properties", "env": "env"}.get(name.rsplit(".", 1)[-1].lower())
            if name.startswith(".env"): fmt = "env"
            if fmt and os.path.isfile(path) and not os.path.islink(path) and 0 < os.path.getsize(path) < 1 << 20: found[fmt].append(path)
    for fmt, paths in sorted(found.items()):
        data = [open(p, "rb").read() for p in paths]
        ours = [x if x[0] == "!" else json.loads(x) for x in serve("--read", fmt, [d.hex() for d in data])]
        texts = []
        for d in data:
            try: texts.append(d.decode("utf-16" if d[:2] in (b"\xff\xfe", b"\xfe\xff") else "utf-8-sig"))
            except UnicodeDecodeError: texts.append(d.decode("latin-1") if fmt == "properties" else None)
        if fmt == "properties": theirs = by_java([t or "" for t in texts]) or [by_javaproperties(t) for t in texts]
        else: theirs = ["!" if t is None else (by_configparser if fmt == "ini" else by_dotenv)(t) for t in texts]
        tally = collections.Counter("rejected by both" if a_b[1] == "!" and same(*a_b) else "equal" if same(*a_b) else "only the oracle reads it" if isinstance(a_b[0], str) else "only this capsule reads it" if a_b[1] == "!" else "values differ" for a_b in zip(ours, theirs))
        print(f"corpus {fmt}: {len(paths)} files, {dict(tally)}")
        for p, a, b in zip(paths, ours, theirs):
            if same(a, b): continue
            if isinstance(a, str) or b == "!": print("   ", os.path.relpath(p, sys.argv[2]), a if isinstance(a, str) else "oracle rejects")
            else:
                diff = [(k, a.get(k), b.get(k)) if not isinstance(a.get(k), dict) or not isinstance(b.get(k), dict)
                        else (k, *[(q, a[k].get(q), b[k].get(q)) for q in {**a[k], **b[k]} if a[k].get(q) != b[k].get(q)][:2]) for k in {**a, **b} if a.get(k) != b.get(k)]
                print("   ", os.path.relpath(p, sys.argv[2]), "differs:", str(diff[:2])[:260])
print("UNEXPLAINED DIFFERENCES:", failed)
sys.exit(1 if failed else 0)
