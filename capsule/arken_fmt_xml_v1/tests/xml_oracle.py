#!/usr/bin/env python3
"""Independent oracle for the XML capsule: expat, xml.etree and a second implementation of the mapping.

    python3 -I xml_oracle.py <test executable> [corpus directory ...]

Without a directory it checks generated documents and value trees only. Files below a corpus
directory are untrusted data: they are parsed, never executed.
"""
import collections
import json
import os
import random
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
from xml.parsers import expat

SPACE = " \t\r\n"
LATIN = ("us-ascii", "ascii", "iso-8859-1", "latin1", "latin-1", "windows-1252", "cp1252")
UTF = ("utf-8", "utf8", "utf-16", "utf-16le", "utf-16be")


class Rejected(Exception):
    pass


def events(data):
    """[kind, name, attributes or data, explicit] from expat without namespace processing."""
    out, info = [], {"encoding": None}
    parser = expat.ParserCreate()
    parser.ordered_attributes = True
    parser.buffer_text = False
    parser.SetParamEntityParsing(expat.XML_PARAM_ENTITY_PARSING_NEVER)
    in_cdata = [False]

    def text(value):
        at = parser.CurrentByteIndex
        explicit = in_cdata[0] or data[at:at + 1] == b"&" or data[at:at + 2] in (b"\0&",)
        out.append(["text", "", value, explicit, in_cdata[0]])

    def doctype(name, system, public, internal):
        if internal:
            raise Rejected("dtd_internal_subset")
        out.append(["doctype", name, (public and " ".join(public.split()), system), False, False])

    def skipped(name, parameter):
        raise Rejected("undefined_entity")

    def cdata(on):
        in_cdata[0] = on

    parser.StartElementHandler = lambda name, attributes: out.append(["start", name, attributes, False, False])
    parser.EndElementHandler = lambda name: out.append(["end", name, None, False, False])
    parser.CharacterDataHandler = text
    parser.CommentHandler = lambda value: out.append(["comment", "", value, False, False])
    parser.ProcessingInstructionHandler = lambda target, value: out.append(["pi", target, value, False, False])
    parser.StartDoctypeDeclHandler = doctype
    parser.SkippedEntityHandler = skipped
    parser.StartCdataSectionHandler = lambda: cdata(True)
    parser.EndCdataSectionHandler = lambda: cdata(False)
    parser.Parse(data, True)
    return out


class Node:
    def __init__(self, name, attributes, preserve):
        self.name, self.attributes, self.preserve, self.items = name, attributes, preserve, []


def tree(data):
    root = Node("", [], False)
    stack = [root]
    for kind, name, value, explicit, cdata in events(data):
        top = stack[-1]
        if kind == "start":
            preserve = top.preserve
            pairs = list(zip(value[::2], value[1::2]))
            for key, text in pairs:
                if key == "xml:space":
                    preserve = {"preserve": True, "default": False}.get(text, preserve)
            node = Node(name, pairs, preserve)
            top.items.append(node)
            stack.append(node)
        elif kind == "end":
            stack.pop()
        else:
            top.items.append((kind, name, value, explicit, cdata))
    return root


def kept(node, spaces=False):
    """Whether the element's character data is content."""
    texts = [i for i in node.items if isinstance(i, tuple) and i[0] == "text"]
    markup = any(not (isinstance(i, tuple) and i[0] == "text") for i in node.items)
    return bool(texts) and (spaces or node.preserve or not markup or any(t[3] or t[2].strip(SPACE) for t in texts))


def mapped(node, ordered=False, spaces=False):
    """The documented mapping, written independently of the C++ code."""
    keep = kept(node, spaces)
    children = [i for i in node.items if isinstance(i, Node)]
    sequence = []
    for item in node.items:
        if isinstance(item, Node):
            sequence.append({item.name: mapped(item, ordered, spaces)})
        elif item[0] == "text" and keep:
            if sequence and isinstance(sequence[-1], str):
                sequence[-1] += item[2]
            else:
                sequence.append(item[2])
    text = "".join(i for i in sequence if isinstance(i, str))
    if not node.attributes and not children:
        return text
    result = {"@" + k: v for k, v in node.attributes}
    runs = [c.name for i, c in enumerate(children) if not i or children[i - 1].name != c.name]
    if children and (keep or (ordered and len(set(runs)) != len(runs))):
        result["#mixed"] = sequence
    elif children:
        for child in sequence:
            (name, value), = child.items()
            if name not in result:
                result[name] = value
            elif isinstance(result[name], list):
                result[name].append(value)
            else:
                result[name] = [result[name], value]
    elif text:
        result["#text"] = text
    return result


def document(node, **options):
    root, = [i for i in node.items if isinstance(i, Node)]
    return {root.name: mapped(root, **options)}


def infoset(node):
    """What a reformatted file must keep: everything but formatting whitespace."""
    keep, out = kept(node), []
    for item in node.items:
        if isinstance(item, Node):
            out.append((item.name, item.attributes, infoset(item)))
        elif item[0] != "text":
            out.append(item[:3])
        elif keep:
            if out and out[-1][0] == "text" and out[-1][1] == item[4]:
                out[-1] = ("text", item[4], out[-1][2] + item[2])
            else:
                out.append(("text", item[4], item[2]))
    return out


def etree_shape(element):
    text = [element.text or ""] + [child.tail or "" for child in element]
    if not "".join(text).strip(SPACE):  # the event comparison above is exact about whitespace
        text = []
    return (element.tag, sorted(element.attrib.items()), text, [etree_shape(c) for c in element])


def ordered_json(value):
    if isinstance(value, dict):
        return [(k, ordered_json(v)) for k, v in value.items()]
    return [ordered_json(v) for v in value] if isinstance(value, list) else value


def pairs(text):
    def unique(items):
        assert len({k for k, _ in items}) == len(items), "repeated member"
        return dict(items)
    return json.loads(text, object_pairs_hook=unique)


def declared(data):
    head = data[:400]
    if head[:2] in (b"\xff\xfe", b"\xfe\xff") or b"\0" in head[:4]:
        head = head.replace(b"\0", b"")
    found = re.search(rb"<\?xml[^>]*encoding\s*=\s*[\"']([A-Za-z0-9._-]+)", head)
    return found.group(1).decode().lower() if found else ""


def check(what, name, ok, detail=""):
    if not ok:
        raise SystemExit("FAILED %s: %s %s" % (what, name, detail))


class Runner:
    def __init__(self, executable):
        self.executable = executable

    def run(self, jobs):
        """jobs: [(mode, bytes)] -> [bytes]"""
        with tempfile.TemporaryDirectory() as folder:
            lines = []
            for i, (mode, data) in enumerate(jobs):
                source, target = os.path.join(folder, "%d.in" % i), os.path.join(folder, "%d.out" % i)
                with open(source, "wb") as f:
                    f.write(data)
                lines.append("\t".join((mode, source, target)))
            batch = os.path.join(folder, "list")
            with open(batch, "w") as f:
                f.write("\n".join(lines) + "\n")
            subprocess.run([self.executable, "--batch", batch], check=True)
            results = []
            for i in range(len(jobs)):
                with open(os.path.join(folder, "%d.out" % i), "rb") as f:
                    results.append(f.read())
            return results


MODES = ("json", "ordered", "spaces", "pretty", "minify", "through", "through0")


def compare(runner, named, tally):
    results = runner.run([(mode, data) for _, data in named for mode in MODES])
    for index, (name, data) in enumerate(named):
        out = dict(zip(MODES, results[index * len(MODES):(index + 1) * len(MODES)]))
        code = out["json"].decode()[1:] if out["json"].startswith(b"!") else ""
        try:
            reference, reason = tree(data), ""
        except Rejected as error:
            reference, reason = None, str(error)
        except (expat.ExpatError, LookupError, ValueError) as error:
            reference, reason = None, "expat: " + str(error).split(":")[0]
        if code:
            check("codes agree", name, out["minify"].startswith(b"!") or code == "depth_limit", code)
            if reference is not None:
                encoding = declared(data)
                policy = (code == "unsupported_encoding" and encoding not in UTF + LATIN) or code == "encoding_mismatch" \
                    or (code == "undefined_entity" and b"<!DOCTYPE" in data) or code in ("depth_limit", "name_limit") \
                    or (code == "invalid_encoding" and encoding in ("windows-1252", "cp1252"))
                check("rejected what expat accepts", name, policy, code)
            elif reason in ("dtd_internal_subset", "undefined_entity"):
                # Characters and encoding are checked over the whole file before any markup.
                check("rejection reason", name, code in (reason, "unsupported_encoding", "encoding_mismatch", "invalid_character", "invalid_encoding"), code + " instead of " + reason)
            tally["rejected " + code] += 1
            continue
        if reference is None:
            if declared(data) == "utf16":  # a common misspelling that Python's expat does not know
                tally["accepted, encoding label utf16"] += 1
                continue
            # Expat implements the fourth edition's shorter list of name characters.
            fifth = any(ord(c) > 127 for c in data.decode("utf-8", "replace"))
            check("accepted what expat rejects", name, fifth and "invalid token" in reason, reason)
            tally["accepted, fifth edition names"] += 1
            continue
        for mode, options in (("json", {}), ("ordered", {"ordered": True}), ("spaces", {"spaces": True})):
            mine, theirs = pairs(out[mode].decode()), document(reference, **options)
            check(mode, name, ordered_json(mine) == ordered_json(theirs), "\n%.400r\n%.400r" % (mine, theirs))
        want = infoset(reference)
        for mode in ("pretty", "minify"):
            check(mode, name, infoset(tree(out[mode])) == want)
        ordered = document(reference, ordered=True)
        for mode in ("through", "through0"):
            check(mode, name, ordered_json(document(tree(out[mode]), ordered=True)) == ordered_json(ordered))
        try:
            shape = etree_shape(ET.fromstring(data))
        except (ET.ParseError, LookupError, ValueError):
            tally["accepted, not namespace-well-formed"] += 1
        else:
            if b"&#" not in data and b"CDATA" not in data and b"xml:space" not in data:
                for mode in ("pretty", "minify", "through"):
                    if mode == "through" and b"<!--" in data:
                        continue
                    check("etree " + mode, name, etree_shape(ET.fromstring(out[mode])) == shape)
            tally["accepted"] += 1


NAMES = ["a", "b", "c", "item", "n:x", "_y", "\u00e9l\u00e9ment", "d-1.2"]
TEXTS = ["", " ", "\n  ", "x", "a & b < c > d", "]]>", "\t'\"", "caf\u00e9 \U0001f600", "1\r\n2", "end\r"]


def generated(rng, depth=0):
    """Random XML text: every construct the reader admits."""
    def text(raw):
        out = ""
        for c in raw:
            pick = rng.random()
            if c in "<&" or (c == ">" and pick < 0.9) or pick < 0.05 or (c == "\r" and pick < 0.5):
                out += {"<": "&lt;", "&": "&amp;", ">": "&gt;"}.get(c, "&#%d;" % ord(c)) if pick < 0.7 else "&#x%x;" % ord(c)
            else:
                out += c
        return out.replace("]]>", "]]&gt;")
    name = rng.choice(NAMES)
    out = "<" + name
    for key in rng.sample(NAMES + ["xml:space"], rng.choice((0, 0, 0, 1, 2, 4))):
        value = rng.choice(("preserve", "default")) if key == "xml:space" else rng.choice(TEXTS)
        quote = rng.choice("'\"")
        out += rng.choice((" ", "\n ")) + key + rng.choice(("=", " = ")) + quote + text(value).replace(quote, "&#%d;" % ord(quote)) + quote
    pieces = []
    for _ in range(rng.choice((0, 0, 1, 2, 5)) if depth < 6 else 0):
        pick = rng.random()
        if pick < 0.6:
            pieces.append(generated(rng, depth + 1))
        elif pick < 0.7:
            pieces.append(text(rng.choice(TEXTS)))
        elif pick < 0.77:
            pieces.append("<![CDATA[" + rng.choice(TEXTS).replace("]]>", "]]") + "]]>")
        elif pick < 0.85:
            pieces.append("<!-- note\r\n -->")
        elif pick < 0.9:
            pieces.append("<?target some data?>")
        else:
            pieces.append("\n" + " " * depth)
    if not pieces and rng.random() < 0.5:
        return out + "/>"
    return out + ">" + "".join(pieces) + "</" + name + rng.choice(("", " ")) + ">"


def random_value(rng, depth=0):
    pick = rng.random()
    if depth > 4 or pick < 0.35:
        return rng.choice(TEXTS)
    if pick < 0.5:
        return rng.choice((None, True, False, 0, -7, 1 << 62, 0.5, 1e300, -2.25e-9))
    if pick < 0.7:
        return [random_value(rng, depth + 1) for _ in range(rng.randrange(4))]
    names = NAMES + ["first name", "1st", "@id", "@odd name", "#text", "_x0041_", "a/b", "\u540d"]
    out = {}
    for name in rng.sample(names, rng.randrange(5)):
        out[name] = rng.choice(TEXTS) if name[0] in "@#" else random_value(rng, depth + 1)
    return out


def tokens(value):
    if value is None:
        return "z\n"
    if isinstance(value, bool):
        return "b%d\n" % value
    if isinstance(value, int):
        return "i%d\n" % value
    if isinstance(value, float):
        return "d%r\n" % value
    if isinstance(value, str):
        return "s" + value.encode().hex() + "\n"
    if isinstance(value, list):
        return "a%d\n" % len(value) + "".join(map(tokens, value))
    return "o%d\n" % len(value) + "".join(k.encode().hex() + "\n" + tokens(v) for k, v in value.items())


def encoded(name):
    """XmlConvert.EncodeName, from its description. The alphabet of `random_value` is covered."""
    name = re.sub("_(?=x[0-9A-Fa-f]{4}_)", "_x005F_", name)
    return re.sub("^[0-9]|[ /]", lambda m: "_x%04X_" % ord(m.group()), name)


def scalar(value):
    if value is None:
        return ""
    if isinstance(value, bool):
        return "true" if value else "false"
    return value if isinstance(value, str) else None


def matches(value, node):
    """Whether an element read back by expat says what the value tree said."""
    children = [i for i in node.items if isinstance(i, Node)]
    text = "".join(i[2] for i in node.items if isinstance(i, tuple))
    if isinstance(value, (dict, list)):
        entries = [("item", v) for v in value] if isinstance(value, list) else []
        attributes, own = [], ""
        for key, item in value.items() if isinstance(value, dict) else ():
            if key.startswith("@"):
                attributes.append((encoded(key[1:]), item))
            elif key == "#text":
                own = item
            else:
                entries += [(encoded(key), v) for v in item] if isinstance(item, list) else [(encoded(key), item)]
        same = text == own or (own == "" and not text.strip(SPACE))
        return attributes == node.attributes and same and [n for n, _ in entries] == [c.name for c in children] \
            and all(matches(v, c) for (_, v), c in zip(entries, children))
    if node.attributes or children:
        return False
    if isinstance(value, (int, float)) and not isinstance(value, bool):
        return type(value)(text) == value
    return text == scalar(value)


def main():
    runner = Runner(sys.argv[1])
    rng = random.Random(7)
    tally = collections.Counter()
    documents = []
    for i in range(3000):
        text = generated(rng)
        prologue = rng.choice(("", "<?xml version='1.0'?>\n", "<!-- a --><!DOCTYPE a SYSTEM 'b'>", "<?p?>"))
        encoding = rng.choice(("utf-8", "utf-8", "utf-8-sig", "utf-16"))
        documents.append(("generated %d" % i, (prologue + text + rng.choice(("", "\n<!-- z -->"))).encode(encoding)))
    compare(runner, documents, tally)
    check("generated documents", "all", not any(k.startswith("rejected") for k in tally), str(tally))
    values = [random_value(rng) for _ in range(3000)]
    for value, data in zip(values, runner.run([("build", tokens(v).encode()) for v in values])):
        check("written tree", repr(value)[:300], not data.startswith(b"!"), repr(data[:300]))
        root, = tree(data).items
        check("written tree", repr(value)[:300], root.name == "r" and matches(value, root), repr(data[:600]))
    print("generated: %s; value trees: %d" % (dict(tally), len(values)))
    for folder in sys.argv[2:]:
        tally = collections.Counter()
        chunk = []
        for base, folders, files in os.walk(folder):
            folders.sort()
            for file in sorted(files):
                path = os.path.join(base, file)
                if file.lower().endswith((".xml", ".svg", ".rss", ".atom", ".pom")) and os.path.isfile(path) and not os.path.islink(path) \
                        and 0 < os.path.getsize(path) < 8 << 20:
                    with open(path, "rb") as f:
                        chunk.append((path, f.read()))
                if len(chunk) >= 200:
                    compare(runner, chunk, tally)
                    chunk = []
        compare(runner, chunk, tally)
        print("%s: %d files" % (folder, sum(tally.values())))
        for key, count in sorted(tally.items()):
            print("  %5d %s" % (count, key))


if __name__ == "__main__":
    sys.setrecursionlimit(20000)
    main()
