"""PyYAML oracle, both directions: python3 -I oracle.py TEST_EXECUTABLE WORK_DIRECTORY [YAML_DIRECTORY...]
Reading: PyYAML's composer with the YAML 1.2 core schema written from the specification must give
the same data as the capsule. Writing: the capsule's output must load as the same data in stock
(YAML 1.1) PyYAML. Inputs: the given corpora, plus seeded random data dumped by PyYAML in several
styles. Writes only inside WORK_DIRECTORY."""
import base64, datetime, json, math, os, random, re, subprocess, sys
import yaml

class Core(yaml.SafeLoader):
    yaml_implicit_resolvers = {}
C = "tag:yaml.org,2002:"
for tag, pattern in (("null", r"(null|Null|NULL|~|)$"), ("bool", r"(true|True|TRUE|false|False|FALSE)$"),
                     ("int", r"([-+]?[0-9]+|0o[0-7]+|0x[0-9a-fA-F]+)$"),
                     ("float", r"([-+]?(\.[0-9]+|[0-9]+(\.[0-9]*)?)([eE][-+]?[0-9]+)?|[-+]?(\.inf|\.Inf|\.INF)|\.nan|\.NaN|\.NAN)$"),
                     ("merge", r"<<$")):
    Core.add_implicit_resolver(C + tag, re.compile(pattern), None)
def number(node):
    s = node.value
    if s.startswith("0o"): v = int(s[2:], 8)
    elif s.startswith("0x"): v = int(s[2:], 16)
    else: v = int(s)
    return v if -2**63 <= v < 2**64 else float(v)
Core.add_constructor(C + "int", lambda l, n: number(n))
Core.add_constructor(C + "float", lambda l, n: float(n.value.lower().replace(".inf", "inf").replace(".nan", "nan")))
def generic(loader, node):
    if isinstance(node, yaml.MappingNode): return mapping(loader, node)
    if isinstance(node, yaml.SequenceNode): return [loader.construct_object(n, deep=True) for n in node.value]
    return node.value
def mapping(loader, node):
    own = [k.value for k, _ in node.value if k.tag != C + "merge"]
    if len(own) != len(set(own)): raise ValueError("duplicate_key")
    loader.flatten_mapping(node)
    out = {}
    for k, v in node.value:
        if not isinstance(k, yaml.ScalarNode): raise ValueError("complex_key")
        out["null" if k.tag == C + "null" else k.value] = loader.construct_object(v, deep=True)
    return out
Core.add_constructor(C + "map", mapping)
Core.add_constructor(C + "seq", generic)
Core.add_constructor(None, generic)

class Stock(yaml.SafeLoader): pass
Stock.add_constructor(None, generic)

def view(v):  # a Python value in the test executable's typed JSON
    if v is None or isinstance(v, (bool, int, str)): return v
    if isinstance(v, float): return {"$real": repr(v) if v == v else "nan"}
    if isinstance(v, bytes): return {"$bytes": v.hex()}
    if isinstance(v, (datetime.date, datetime.datetime)): return {"$timestamp": v.isoformat()}
    if isinstance(v, dict): return {k if isinstance(k, str) else str(k): view(x) for k, x in v.items()}
    return [view(x) for x in v]
def tidy(v):  # canonical numbers and instants on both sides
    if isinstance(v, dict):
        if list(v) == ["$real"]: return ("real", repr(float(v["$real"])))
        if list(v) == ["$timestamp"]:
            t = v["$timestamp"].replace("Z", "+00:00")
            t = re.sub(r"\.(\d+)", lambda m: "." + (m[1] + "000000")[:6], t)
            return ("time", str(datetime.datetime.fromisoformat(t)))
        return {k: tidy(x) for k, x in v.items()}
    if isinstance(v, list): return [tidy(x) for x in v]
    return (type(v).__name__, v)

def tool(exe, mode, flags, files):
    out = subprocess.run([exe, "--tool", mode, flags], input="".join(f + "\n" for f in files), capture_output=True, text=True, check=True).stdout
    return out.split("\n")[:len(files)]

def nasty(r):
    pool = ["", " ", "yes", "No", "on", "y", "null", "~", "true", "1", "-1", "+1", "0x1F", "0o7", "017", "1_000", "1e3", "1.", ".5", "-.inf", ".nan", "12:30:45",
            "2001-12-14", "2001-12-14 21:59:43", "=", "<<", "-", "--- a", "---", "...", "? a", ": b", "a: b", "a:", "a #b", "a#b", "#a", "&a", "*a", "!a", "|", ">", "%a",
            "@a", "`a", "'a", "\"a", "a'b", "a\"b", "[a", "{a", "]", ",", "a,b", "1.2.3", "0b1", "back\\slash", "tab\tin", "\tlead", "trail ", " lead", "nl\n", "\nnl", "a\nb",
            "a\n\nb\n", "a\n\n", "  a\nb", "a\n  b\n", "\n\n", " \n ", "a\n ", "a \nb", "\ta\nb", "#c\nb\n", "- a\n- b\n", "é", "日本語", "\U0001f600", "\u2028", "\x85", "\ufeff", "\x00", "\x07\x1b",
            "\x7f", "\r\n", "a\rb", "\xa0", "x" * 200, "word " * 40, "k" * 1100, "-a", "?a", ":a", "::", "a:b", "http://x/y?z#w", "\uffff", "!!str x", "\n a\n", "\n  \nfoo"]
    return r.choice(pool) if r.random() < 0.7 else "".join(r.choice("ab \n:#-'\"\\\t,[]{}é&*!|>%?01.") for _ in range(r.randrange(12)))
def value(r, depth):
    kind = r.randrange(9 if depth < 5 else 7)
    if kind < 3: return nasty(r)
    if kind == 3: return r.choice([None, True, False])
    if kind == 4: return r.choice([0, -1, r.randrange(-2**63, 2**63), 2**64 - 1, -2**63, 2**63])
    if kind == 5: return r.choice([0.0, -0.0, 1.0, 1e16, 1e-7, 5e-324, 1.7976931348623157e308, math.inf, -math.inf, r.uniform(-1e6, 1e6), 1e22, 123456789012345680.0])
    if kind == 6: return r.choice([r.randbytes(r.randrange(90)), datetime.date(2020, 2, 29), datetime.datetime(2020, 1, 2, 3, 4, 5, 600), datetime.datetime(1999, 1, 2, 3, 4, 5, tzinfo=datetime.timezone.utc)])
    if kind == 7: return [value(r, depth + 1) for _ in range(r.randrange(5))]
    return {nasty(r): value(r, depth + 1) for _ in range(r.randrange(5))}

exe, work, roots = sys.argv[1], sys.argv[2], sys.argv[3:]
tally, shown = {}, 0
def note(kind, path="", detail=""):
    global shown
    tally[kind] = tally.get(kind, 0) + 1
    if kind.isupper() and shown < 25:
        shown += 1
        print(kind, path, detail[:300])
def compare(kind, path, want, got):
    if want == got: note(kind + " equal"); return
    text_w, text_g = json.dumps(want, default=str), json.dumps(got, default=str)
    at = next((i for i, (a, b) in enumerate(zip(text_w, text_g)) if a != b), 0)
    note(kind.upper() + " DIFFERS", path, "want " + text_w[max(0, at - 60):at + 60] + " got " + text_g[max(0, at - 60):at + 60])

# 1. Corpora.
files = []
for root in roots:
    for d, dirs, names in os.walk(root):
        dirs.sort()
        files += [os.path.join(d, n) for n in sorted(names) if n.endswith((".yaml", ".yml"))][:40]
read = tool(exe, "json", "", files)
copies = []
for path, line in zip(files, read):
    try:
        with open(path, "rb") as f: want = [tidy(view(d)) for d in yaml.load_all(f, Core)]
    except Exception as e:
        want = "!" + (str(e) if str(e) in ("duplicate_key", "complex_key") else "invalid: " + " ".join(str(e).split())[:160])
    if line[0] == "!" or isinstance(want, str):
        if line[0] == "!" and isinstance(want, str): note("both reject: " + line[1:].split()[0])
        else: note("ONLY ONE ACCEPTS", path, f"capsule {line[:100]} | pyyaml {want if isinstance(want, str) else 'accepts'}")
        continue
    compare("corpus read", path, want, [tidy(x) for x in json.loads(line)])
    copy = os.path.join(work, f"corpus{len(copies)}.yaml")
    with open(path, "rb") as f, open(copy, "wb") as g: g.write(f.read())
    copies.append(copy)
for flags in ("", "4"):
    states = tool(exe, "yaml", flags, copies)
    expected = tool(exe, "json", flags, copies)
    again = tool(exe, "json", flags, [c + ".out" for c in copies])
    for path, state, line, back in zip(copies, states, expected, again):
        if json.loads(line) == []: note("no documents"); continue
        if state != "ok": note("WRITE FAILED", path, state); continue
        note("corpus reread equal" if line == back else "REREAD DIFFERS", path)
        with open(path + ".out", "rb") as f: got = [tidy(view(d)) for d in yaml.load_all(f, Stock)]
        compare("corpus write", path, [tidy(x) for x in json.loads(line)], got)

# 2. Seeded random data.
r, made, wants = random.Random(20260731), [], []
def differs(v):  # PyYAML writes these plain or as line breaks under YAML 1.1; 1.2 reads them differently
    if isinstance(v, str): return v in ("0o7", "1e3") or any(c in v for c in "\u2028\x85")
    if isinstance(v, list): return any(map(differs, v))
    return isinstance(v, dict) and any(differs(k) or differs(x) for k, x in v.items())
def jsonable(v):
    if isinstance(v, float): return math.isfinite(v)
    if isinstance(v, (bytes, datetime.date)): return False
    if isinstance(v, list): return all(map(jsonable, v))
    return not isinstance(v, dict) or all(map(jsonable, v.values()))
for i in range(6000):
    v = value(r, 0)
    if i % 2:  # JSON is YAML: carries every string through the capsule's writer
        if not jsonable(v): note("random json skipped"); continue
        path = os.path.join(work, f"random{i}.yaml")
        with open(path, "w", encoding="utf-8", newline="") as f:
            json.dump(v, f, ensure_ascii=r.random() < 0.7, indent=r.choice([None, 1, "\t"]))
        if "\x7f" in open(path, encoding="utf-8", newline="").read(): note("random json with a raw DEL skipped"); continue
        made.append(path); wants.append([tidy(view(v))])
        continue
    if differs(v): note("random 1.1-only spelling skipped"); continue
    path = os.path.join(work, f"random{i}.yaml")
    with open(path, "w", encoding="utf-8", newline="") as f:
        yaml.safe_dump(v, f, default_flow_style=r.choice([None, True, False]), allow_unicode=r.random() < 0.5, width=r.choice([20, 80, 10**6]),
                       indent=r.choice([2, 4, 7]), sort_keys=False, default_style=r.choice([None, None, None, "'", '"', "|", ">"]),
                       explicit_start=r.random() < 0.5)
    made.append(path); wants.append([tidy(view(v))])
# PyYAML writes 1.1 forms (tagged scalars when default_style is set); timestamps need the option.
read = tool(exe, "json", "bt", made)
states = tool(exe, "yaml", "bt", made)
for path, want, line, state in zip(made, wants, read, states):
    if line[0] == "!": note("RANDOM REJECTED", path, line); continue
    compare("random read", path, want, [tidy(x) for x in json.loads(line)])
    if state != "ok": note("WRITE FAILED", path, state); continue
    with open(path + ".out", "rb") as f: got = [tidy(view(d)) for d in yaml.load_all(f, Stock)]
    compare("random write", path, want, got)
print(len(files), "corpus files", tally)
