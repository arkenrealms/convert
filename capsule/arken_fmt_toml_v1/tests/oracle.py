#!/usr/bin/env python3
"""Independent oracle for arken_fmt_toml_v1 (manual; needs only the standard library).

usage: oracle.py TEST_EXECUTABLE TOML_TEST_CHECKOUT [DIRECTORY_WITH_TOML_FILES ...]

1. toml-lang/toml-test: every valid case must give the tagged JSON of the suite and every
   invalid case must be rejected, for TOML 1.0.0 and 1.1.0.
2. Every *.toml below the directories, plus seeded mutations of them, against tomllib.
3. What the writer makes of each accepted file, read back by tomllib, must equal the source.
"""
import datetime, json, math, pathlib, random, re, subprocess, sys, tempfile, tomllib


def run(tool, version, files, out=None, multiline=False):
    command = [tool, "--bridge", version] + ([str(out)] if out else []) + (["multiline"] if out and multiline else [])
    done = subprocess.run(command, input="".join(f"{f}\n" for f in files).encode(), stdout=subprocess.PIPE, check=True)
    lines = done.stdout.decode().split("\n")[:-1]
    assert len(lines) == len(files), (len(lines), len(files))
    return lines


def moment(kind, text):
    text = re.sub(r"(\.\d{6})\d+", r"\1", text.replace(" ", "T").upper())  # tomllib truncates to microseconds
    parse = {"date-local": datetime.date, "time-local": datetime.time}.get(kind, datetime.datetime)
    return kind, parse.fromisoformat(text)


def tagged(v):
    """toml-test JSON -> comparable Python value."""
    if isinstance(v, list):
        return [tagged(x) for x in v]
    if set(v) == {"type", "value"} and isinstance(v["type"], str):
        kind, text = v["type"], v["value"]
        if kind == "integer":
            return "integer", int(text)
        if kind == "float":
            number = float(text)
            return "float", "nan" if math.isnan(number) else number.hex()
        if kind in ("string", "bool"):
            return kind, text
        return moment(kind, text)
    return {k: tagged(x) for k, x in v.items()}


def python(v):
    """tomllib value -> the same comparable form."""
    if isinstance(v, dict):
        return {k: python(x) for k, x in v.items()}
    if isinstance(v, list):
        return [python(x) for x in v]
    if isinstance(v, bool):
        return "bool", "true" if v else "false"
    if isinstance(v, int):
        return "integer", v
    if isinstance(v, float):
        return "float", "nan" if math.isnan(v) else v.hex()
    if isinstance(v, str):
        return "string", v
    if isinstance(v, datetime.datetime):
        return ("datetime" if v.tzinfo else "datetime-local"), v
    return ("date-local" if isinstance(v, datetime.date) else "time-local"), v


def reference(data):
    try:
        return tomllib.loads(data.decode()), None
    except (UnicodeDecodeError, tomllib.TOMLDecodeError, ValueError, RecursionError) as error:
        return None, error


def suite(tool, checkout):
    failures = 0
    for version in ("1.0", "1.1"):
        names = (checkout / f"tests/files-toml-{version}.0").read_text().split()
        cases = [checkout / "tests" / n for n in names if n.endswith(".toml")]
        good = {"valid": 0, "invalid": 0}
        for path, line in zip(cases, run(tool, version, cases)):
            kind = path.relative_to(checkout / "tests").parts[0]
            if kind == "invalid":
                ok = line.startswith("ERR ")
            else:
                ok = line.startswith("OK ") and tagged(json.loads(line[3:])) == tagged(json.loads(path.with_suffix(".json").read_text()))
            good[kind] += ok
            if not ok:
                failures += 1
                print("  FAIL", version, path, line[:200])
        print(f"toml-test {version}.0: {good['valid']} valid and {good['invalid']} invalid cases as expected of {len(cases)}")
    return failures


def compare(tool, files, label, multiline):
    failures, equal, rejected, explained = 0, 0, 0, {}
    with tempfile.TemporaryDirectory() as out:
        for n, (path, line) in enumerate(zip(files, run(tool, "1.0", files, out, multiline))):
            data = pathlib.Path(path).read_bytes()
            value, error = reference(data.removeprefix(b"\xef\xbb\xbf"))
            if line.startswith("ERR "):
                code = line[4:]
                # Documented differences: Python has unbounded integers, turns overflow into inf,
                # and has no leap second or year 0.
                if error is None and code not in ("integer_range", "number_range", "depth_limit"):
                    failures += 1
                    print("  only we reject", path, code)
                elif error is None:
                    explained[code] = explained.get(code, 0) + 1
                else:
                    rejected += 1
                continue
            ours = json.loads(line[3:])
            if error is not None:
                if re.search(r":60|0000-", line):
                    explained["leap second or year 0"] = explained.get("leap second or year 0", 0) + 1
                    continue
                failures += 1
                print("  only we accept", path, repr(error)[:150])
                continue
            back, trouble = reference(pathlib.Path(out, f"{n}.toml").read_bytes())
            if tagged(ours) != python(value) or list(ours) != list(value):
                failures += 1
                print("  value differs", path)
            elif trouble is not None or python(back) != python(value):
                failures += 1
                print("  written file differs", path, trouble)
            else:
                equal += 1
    print(f"{label}: {equal} equal (read and written), {rejected} rejected by both, explained {explained}")
    return failures


def main():
    tool, checkout = sys.argv[1], pathlib.Path(sys.argv[2])
    failures = suite(tool, checkout)
    real = sorted(str(p) for d in sys.argv[3:] for p in pathlib.Path(d).rglob("*.toml") if p.is_file())
    listed = [str(p) for p in sorted((checkout / "tests").rglob("*.toml"))]
    seeds = [pathlib.Path(p).read_bytes() for p in listed + real]
    failures += compare(tool, listed, f"toml-test files against tomllib ({len(listed)})", False)
    for multiline in (False, True):
        failures += compare(tool, real, f"real files ({len(real)}, multiline_strings={multiline})", multiline)
    rng = random.Random(7)
    alphabet = b"\"'\\[]{}=.,#\n\r\t -_+:0123456789abexouUTZ"
    seeds = [s for s in seeds if 0 < len(s) < 4000]
    for round_ in range(6):
        with tempfile.TemporaryDirectory() as work:
            files = []
            for i in range(20000):
                data = bytearray(rng.choice(seeds))
                for _ in range(rng.randint(1, 3)):
                    at = rng.randrange(len(data) + 1)
                    action = rng.randrange(4)
                    if action == 0:
                        data[at:at] = bytes([rng.choice(alphabet)])
                    elif action == 1:
                        del data[at:at + rng.randint(1, 5)]
                    elif action == 2:
                        other = rng.choice(seeds).split(b"\n")
                        data[at:at] = b"\n" + rng.choice(other) + b"\n"
                    else:
                        data[at:at + 1] = bytes([rng.choice(alphabet)])
                path = pathlib.Path(work, f"{i}.toml")
                path.write_bytes(data)
                files.append(str(path))
            failures += compare(tool, files, f"mutations, round {round_ + 1}", bool(round_ % 2))
    print("differences:", failures)
    return bool(failures)


if __name__ == "__main__":
    sys.exit(main())
