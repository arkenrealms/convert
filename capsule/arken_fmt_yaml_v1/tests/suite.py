"""Runs the YAML test suite (https://github.com/yaml/yaml-test-suite, data branch) against the
capsule: python3 -I suite.py TEST_EXECUTABLE SUITE_DIRECTORY. Prints every deviation."""
import base64, json, os, subprocess, sys

def documents(text):
    decoder, out, at = json.JSONDecoder(object_pairs_hook=lambda p: ("map", p)), [], 0
    while True:
        while at < len(text) and text[at].isspace():
            at += 1
        if at == len(text):
            return out
        value, at = decoder.raw_decode(text, at)
        out.append(value)

def plain(v):
    if isinstance(v, tuple):
        if len(v[1]) == 1 and v[1][0][0] == "$real":
            return plain(float(v[1][0][1]))
        if len(v[1]) == 1 and v[1][0][0] == "$bytes":
            return base64.b64encode(bytes.fromhex(v[1][0][1])).decode()
        return {k: plain(x) for k, x in v[1]}
    if isinstance(v, list):
        return [plain(x) for x in v]
    # The suite writes some floats as JSON integers and wraps !!binary text; bool stays apart from int.
    if isinstance(v, float) and v.is_integer():
        return int(v)
    return v

def same(a, b):
    if isinstance(a, dict) and isinstance(b, dict):
        return a.keys() == b.keys() and all(same(a[k], b[k]) for k in a)
    if isinstance(a, list) and isinstance(b, list):
        return len(a) == len(b) and all(map(same, a, b))
    return type(a) is type(b) and (a == b or isinstance(a, str) and len(a) > 40 and "".join(b.split()) == a)

exe, root = sys.argv[1:]
cases = sorted(d for d, _, files in os.walk(root) if "in.yaml" in files and ".git" not in d and "/name" not in d and "/tags" not in d)
names = "".join(os.path.join(c, "in.yaml") + "\n" for c in cases)
lines = subprocess.run([exe, "--tool", "json"], input=names, capture_output=True, text=True, check=True).stdout.split("\n")
tally = {}
for case, line in zip(cases, lines):
    has = lambda n: os.path.exists(os.path.join(case, n))
    if has("error"):
        kind = "error rejected" if line[0] == "!" else "ERROR ACCEPTED"
    elif has("in.json"):
        want = plain(documents(open(os.path.join(case, "in.json"), encoding="utf-8").read()))
        got = line if line[0] == "!" else plain(documents(line)[0])
        kind = "json equal" if same(got, want) else "VALID REJECTED" if line[0] == "!" else "JSON DIFFERS"
    else:
        kind = ("no json, rejected " + line.split()[0][1:]) if line[0] == "!" else "no json, accepted"
    tally[kind] = tally.get(kind, 0) + 1
    if kind.isupper() or (kind.startswith("no json, rej") and "complex_key" not in kind):
        title = open(os.path.join(case, "===")).read().strip()
        print(f"{kind}: {os.path.relpath(case, root)} ({title}) {line[:150]}")
        if kind == "JSON DIFFERS":
            print("   want", json.dumps(want)[:300])
print(len(cases), "cases", tally)
