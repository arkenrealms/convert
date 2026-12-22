"""Reference parsers for the playlist capsule, written from the format descriptions with the
Python standard library only (xml.etree, html.parser, re). A test tool, not a product part.

    python3 -I oracle.py <test executable>                    generated files (run by CTest)
    python3 -I oracle.py <test executable> <directory>        real files too, never executed or changed

For every file the capsule's rows must equal the reference rows, or both must refuse. Every
accepted file is then converted to all six formats and the results are read back here.
"""
import html.parser
import json
import os
import random
import re
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET

FORMATS = ("m3u", "pls", "xspf", "wpl", "asx", "cue")


class Refused(Exception):
    pass


def text_of(raw):
    if raw[:2] in (b"\xff\xfe", b"\xfe\xff"):
        return raw.decode("utf-16")
    if raw[:3] == b"\xef\xbb\xbf":
        return raw[3:].decode("utf-8")
    if raw.endswith(b"\x1a"):
        raw = raw[:-1]
    if re.search(rb"[\x00-\x08\x0b\x0c\x0e-\x1f]", raw):
        raise Refused("control characters")
    try:
        return raw.decode("utf-8")
    except UnicodeDecodeError:
        try:
            return raw.decode("cp1252")
        except UnicodeDecodeError:
            raise Refused("encoding")


def lines_of(text):
    return [line.strip(" \t") for line in re.split(r"\r\n|\r|\n", text)]


def seconds(text):
    text = text.strip()
    if re.fullmatch(r"\d+:\d\d?(:\d\d?)?(\.\d+)?", text):
        total = 0.0
        for part in text.split(":"):
            total = total * 60 + float(part)
        return total
    if re.fullmatch(r"\d+(\.\d*)?|\.\d+", text):
        return float(text)
    return None  # negative (unknown) or not a duration


def split_display(text):
    match = re.match(r"(.+?) - (.+)$", text)
    if match and match[1].strip() and match[2].strip():
        return match[2].strip(), match[1].strip()
    return text, ""


HLS = re.compile(r"#EXT-X-(TARGETDURATION|STREAM-INF|I-FRAME-STREAM-INF|MEDIA|MEDIA-SEQUENCE|ENDLIST|PLAYLIST-TYPE|VERSION|KEY|MAP|BYTERANGE|"
                 r"DISCONTINUITY|DISCONTINUITY-SEQUENCE|PROGRAM-DATE-TIME|INDEPENDENT-SEGMENTS|ALLOW-CACHE|I-FRAMES-ONLY|SESSION-DATA|SESSION-KEY|START)\s*(:|$)", re.I)


def m3u(raw):
    text = text_of(raw)
    lines = [line for line in lines_of(text) if line]
    if any(HLS.match(line) for line in lines):
        raise Refused("hls")
    if lines and (lines[0][0] == "<" or lines[0].lower() == "[playlist]"):
        raise Refused("other format")
    rows, info, albums, artists, started, pending = [], None, [], [], False, {}
    for line in lines:
        low = line.lower()
        if low.startswith("#extinf:"):
            started = True
            body = line[8:].strip()
            # duration, then key="value" attributes, then the name after the first bare comma
            match = re.match(r'([^\s,="]*)(?=[\s,]|$)', body)
            length = match[1] if match else ""
            body = body[match.end():].strip() if match else body
            while True:
                blank = re.sub(r'"[^"]*"', lambda m: "_" * len(m[0]), body)
                if "," not in blank.split('"')[0]:
                    at = body.find(",", body.rfind('"')) if '"' in blank else -1
                    if at < 0 and '"' in blank:
                        at = body.find(",")
                else:
                    at = blank.index(",")
                if at < 0:
                    name = "" if "=" in blank else body
                    break
                body = body[at + 1:].strip()
                if not re.match(r'[^=\s,"]+="', body):
                    name = body
                    break
            info = (seconds(length), name)
        elif low.startswith("#extalb:"):
            pending["album"] = line[8:].strip()
            albums.append(started)
        elif low.startswith("#extart:"):
            pending["artist"] = line[8:].strip()
            artists.append(started)
        elif not line.startswith("#"):
            started = True
            length, name = info or (None, "")
            if "artist" in pending:
                artist, title = pending["artist"], name
                if artist and title.startswith(artist + " - "):
                    title = title[len(artist) + 3:].strip()
            else:
                title, artist = split_display(name)
            rows.append([line, title, artist, pending.get("album", ""), length])
            info, pending = None, {}
    if (len(albums) == 1 and not albums[0]) or (len(artists) == 1 and not artists[0]):
        if len(rows) > 1:
            raise NotImplementedError  # list-wide tags: covered by exact C++ expectations
    if not rows and not any(line.lower().startswith("#extm3u") for line in lines):
        raise Refused("nothing")
    return rows


def pls(raw):
    lines = [line for line in lines_of(text_of(raw)) if line and line[0] not in ";#"]
    if not any(line.lower() == "[playlist]" for line in lines):
        raise Refused("no section")
    keys, section = {}, False
    for line in lines:
        if line.startswith("["):
            section = line.lower() == "[playlist]"
        elif section and "=" in line:
            key, value = line.split("=", 1)
            keys.setdefault(key.strip().lower(), value.strip())
    rows = []
    for number, name in sorted((int(m[1]), key) for key in keys if (m := re.fullmatch(r"file(\d+)", key))):
        if keys[name]:
            tail = name[4:]
            title, artist = split_display(keys.get("title" + tail, ""))
            rows.append([keys[name], title, artist, "", seconds(keys.get("length" + tail, ""))])
    return rows


def tree(raw):
    try:
        if b"<!DOCTYPE" in raw:
            raise Refused("doctype")
        return ET.fromstring(raw)
    except (ET.ParseError, ValueError, LookupError):
        raise Refused("markup")


def milliseconds(text):
    text = (text or "").strip()
    return int(text) / 1000 if text.isdigit() else None


def xspf(raw):
    root = tree(raw)
    match = re.fullmatch(r"(\{http://xspf\.org/ns/0/\}|)playlist", root.tag)
    if not match or root.get("version", "1") not in ("0", "1"):
        raise Refused("root")
    ns = match[1]
    lists = root.findall(ns + "trackList")
    if len(lists) != 1:
        raise Refused("trackList")

    def field(track, name):
        found = track.find(ns + name)
        return "" if found is None else ((found.text or "") + "".join(child.tail or "" for child in found)).strip()
    return [[field(t, "location"), field(t, "title"), field(t, "creator"), field(t, "album"), milliseconds(field(t, "duration"))]
            for t in lists[0].findall(ns + "track")]


def wpl(raw):
    raw = re.sub(rb"&(?!(?:amp|lt|gt|quot|apos|#\d+|#x[0-9a-fA-F]+);)", b"&amp;", raw)
    root = tree(raw)
    if root.tag.lower() != "smil" or root.find("body") is None:
        raise Refused("root")
    media = list(root.iter("media"))
    if not media and root.find(".//smartPlaylist") is not None:
        raise Refused("auto playlist")
    return [[m.get("src", "").strip(), m.get("trackTitle", "").strip(), m.get("trackArtist", "").strip(), m.get("albumTitle", "").strip(),
             milliseconds(m.get("duration"))] for m in media]


class Asx(html.parser.HTMLParser):
    CDATA_CONTENT_ELEMENTS = ()
    RCDATA_CONTENT_ELEMENTS = ()

    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.rows, self.entry, self.leaf, self.root, self.closed = [], None, None, False, False

    def handle_starttag(self, tag, attributes):
        if self.closed:
            return
        values = {}
        for key, value in attributes:
            values.setdefault(key, value or "")
        if not self.root:
            if tag != "asx":
                raise Refused("root")
            self.root = True
            return
        self.leaf = None
        if tag == "entry":
            self.flush()
            self.entry = {}
        elif tag == "ref":
            if self.entry is None:
                self.rows.append([values.get("href", "").strip(), "", "", "", None])
            else:
                self.entry.setdefault("location", values.get("href", "").strip())
        elif tag == "entryref":
            self.flush()
            self.rows.append([values.get("href", "").strip(), "", "", "", None])
        elif self.entry is not None:
            if tag in ("title", "author") and tag not in self.entry:
                self.entry[tag] = ""
                self.leaf = tag
            elif tag == "duration":
                self.entry.setdefault("duration", seconds(values.get("value", "")))
            elif tag == "param" and values.get("name", "").lower() in ("album", "wm/albumtitle"):
                self.entry.setdefault("album", values.get("value", "").strip())

    def handle_startendtag(self, tag, attributes):
        self.handle_starttag(tag, attributes)
        self.handle_endtag(tag)

    def handle_data(self, data):
        if not self.root and data.strip():
            raise Refused("root")
        if self.leaf:
            self.entry[self.leaf] += data

    def handle_endtag(self, tag):
        if self.closed:
            return
        if tag == self.leaf:
            self.leaf = None
        if tag in ("entry", "asx"):
            self.flush()
        self.closed = self.closed or tag == "asx"

    def flush(self):
        if self.entry is not None:
            e = self.entry
            self.rows.append([e.get("location", ""), e.get("title", "").strip(), e.get("author", "").strip(), e.get("album", ""), e.get("duration")])
        self.entry = self.leaf = None


def asx(raw):
    text = text_of(raw)
    if text.strip().lower().startswith("[reference]"):
        rows = [[m[1].strip(), "", "", "", None] for line in lines_of(text) if (m := re.match(r"ref\d+\s*=(.*)", line, re.I))]
        if not rows:
            raise Refused("empty")
        return rows
    parser = Asx()
    parser.feed(text)
    parser.close()
    if not parser.closed:
        raise Refused("unclosed")
    return parser.rows


def cue(raw):
    commands = {"rem", "catalog", "cdtextfile", "file", "flags", "index", "isrc", "performer", "postgap", "pregap", "songwriter", "title", "track"}
    disc, tracks, files, current, fresh, replaced = {}, [], 0, None, True, set()
    for line in lines_of(text_of(raw)):
        word, _, value = re.sub(r"\t", " ", line, count=1).partition(" ") if re.match(r"\w+\t", line) else line.partition(" ")
        word, value = word.lower(), value.strip()
        quoted = re.match(r'"(.*)"', value)
        plain = quoted[1] if quoted else value[1:] if value.startswith('"') else value
        if word not in commands:
            continue
        if word == "file":
            files += 1
            name = plain if value.startswith('"') else re.sub(r"\s+\S+$", "", value)
            if not name.strip():
                raise Refused("file")
            disc["file"] = name.strip()
            if current is not None and "at" in current:
                current = None
        elif word == "track":
            match = re.match(r"(\d{1,3})(\s|$)", value)
            if not match or not files:
                raise Refused("track")
            current = {"track": int(match[1]), "file": disc["file"], "performer of disc": disc.get("performer", ""), "title of disc": disc.get("title", "")}
            fresh = True
            tracks.append(current)
        elif word == "index":
            match = re.fullmatch(r"(\d\d?)\s+(\d+):(\d\d?):(\d\d?)", value)
            if not match or current is None or int(match[3]) > 59 or int(match[4]) > 74:
                raise Refused("index")
            if int(match[1]) == 1:
                if "at" in current:
                    raise Refused("two indexes")
                current.update(at=(int(match[2]) * 60 + int(match[3])) * 75 + int(match[4]), file=disc["file"], ordinal=files)
        elif word in ("title", "performer"):
            if current is not None:
                current.setdefault(word, plain.strip())
            else:
                if fresh:  # the first field after a track opens a new file-level set
                    replaced, fresh = set(), False
                if word not in replaced:
                    disc[word] = plain.strip()
                    replaced.add(word)
    if not tracks:
        raise Refused("no tracks")
    rows = []
    for track, after in zip(tracks, tracks[1:] + [{}]):
        same = "at" in track and "at" in after and track["ordinal"] == after["ordinal"] and after["at"] >= track["at"]
        at = track.get("at")
        rows.append([track["file"], track.get("title", ""), track.get("performer", track["performer of disc"]), track["title of disc"],
                     (after["at"] - at) / 75 if same else None, str(track["track"]),
                     "" if at is None else "%02d:%02d:%02d" % (at // 4500, at // 75 % 60, at % 75), track["file"]])
    return rows


PARSERS = {"m3u": m3u, "pls": pls, "xspf": xspf, "wpl": wpl, "asx": asx, "cue": cue}


def reference(kind, raw):
    try:
        return PARSERS[kind](raw)
    except UnicodeDecodeError:
        raise Refused("encoding")


def equal(ours, theirs, tolerance=0.0011):
    if len(ours) != len(theirs):
        return False
    for a, b in zip(ours, theirs):
        if len(a) != len(b) or a[:4] != b[:4] or a[5:] != b[5:] or (a[4] == "") != (b[4] is None):
            return False
        if a[4] and abs(float(a[4]) - b[4]) > tolerance:
            return False
    return True


class Session:
    def __init__(self, executable):
        self.executable, self.failures, self.compared, self.refused, self.skipped, self.converted = executable, [], {}, {}, 0, 0

    def fail(self, message):
        self.failures.append(message)

    def check(self, kind, path):
        dumped = subprocess.run([self.executable, "--dump", kind, path], capture_output=True)
        if dumped.returncode:
            return self.fail(f"{path}: exit {dumped.returncode} {dumped.stderr[:200]}")
        ours = json.loads(dumped.stdout)
        with open(path, "rb") as file:
            raw = file.read()
        try:
            theirs = reference(kind, raw)
        except Refused as reason:
            if "rows" in ours:
                return self.fail(f"{path}: read here, refused by the reference ({reason})")
            code = f"{kind}:{ours['failure']}"
            self.refused[code] = self.refused.get(code, 0) + 1
            return None
        except NotImplementedError:
            self.skipped += 1
            return None
        if "failure" in ours:
            return self.fail(f"{path}: refused with {ours['failure']}, read by the reference ({len(theirs)} rows)")
        if not equal(ours["rows"], theirs):
            pair = next(((a, b) for a, b in zip(ours["rows"], theirs) if not equal([a], [b])), None)
            return self.fail(f"{path}: {len(ours['rows'])} rows against {len(theirs)}; first difference {pair}")
        self.compared[kind] = self.compared.get(kind, 0) + 1
        self.convert(kind, path, ours["rows"])
        return ours

    def convert(self, kind, path, rows):
        for target in FORMATS:
            done = subprocess.run([self.executable, "--recode", kind, target, path], capture_output=True)
            located = [r for r in rows if r[0] or (target == "xspf" and any(r))]
            if done.returncode:
                code = done.stderr.decode().strip()
                allowed = {"track_limit": len(located) > 99, "no_tracks": not located, "unrepresentable_location": any('"' in r[0] for r in rows)}
                if done.returncode != 3 or target != "cue" or not allowed.get(code):
                    self.fail(f"{path} to {target}: {done.returncode} {code}")
                continue
            try:
                back = reference(target, done.stdout)
            except Refused as reason:
                self.fail(f"{path} to {target}: the reference refuses the output ({reason})")
                continue
            self.converted += 1
            if len(back) != len(located):
                self.fail(f"{path} to {target}: {len(back)} rows instead of {len(located)}")
                continue
            for a, b in zip(located, back):
                joined = target == "pls" and " - ".join(filter(None, (a[2], a[1]))) == " - ".join(filter(None, (b[2], b[1])))
                quotes = target == "cue"
                same = joined or [a[1].replace('"', "'") if quotes else a[1], a[2].replace('"', "'") if quotes else a[2]] == b[1:3]
                if target in ("m3u", "xspf", "wpl", "asx"):
                    same = same and a[3] == b[3]
                    same = same and (a[4] == "") == (b[4] is None) and (not a[4] or abs(float(a[4]) - b[4]) <= (0.5 if target == "m3u" else 0.0006))
                if target == "cue" and kind == "cue":
                    same = same and (a[6] or "00:00:00") == b[6]
                if target == "m3u" and a[0].startswith("#"):
                    b[0] = b[0][2:]
                if not same or a[0] != b[0]:
                    self.fail(f"{path} to {target}: {a} became {b}")
                    break


def generated(directory, seed=20):
    """Files built by Python's own serialisers from random entries."""
    rng = random.Random(seed)
    words = ["Ada", "Byrne", "na\u00efve", "\u65e5\u672c", "R&B", "<live>", "\U0001f600", "100%", "it's", "a;b", "[x]", "No. 1", "=", "--"]

    def words_of(low, high):
        return " ".join(rng.choice(words) for _ in range(rng.randint(low, high)))
    for index in range(40):
        entries = [{"location": rng.choice(["http://h/%s?a=1&b=2", "C:\\Music\\%s.mp3", "../%s.flac", "file:///m/%s"]) % words_of(1, 3),
                    "title": words_of(0, 4), "artist": words_of(0, 2), "album": words_of(0, 2), "ms": rng.choice([None, 0, rng.randrange(9999999)])}
                   for _ in range(rng.randint(1, 30))]
        end = rng.choice(["\n", "\r\n", "\r"])
        lines = ["#EXTM3U"]
        for e in entries:
            name = " - ".join(filter(None, (e["artist"], e["title"])))
            lines += ["#EXTINF:%s%s,%s" % (-1 if e["ms"] is None else e["ms"] / 1000, rng.choice(["", ' tvg-id="a,b" x="y"']), name), e["location"]]
        yield "m3u", end.join(lines).encode(rng.choice(["utf-8", "utf-8-sig", "utf-16"]))
        lines = ["[playlist]", f"NumberOfEntries={len(entries)}"]
        for number, e in enumerate(entries, 1):
            keys = [f"File{number}={e['location']}", f"title{number}={e['title']}", f"LENGTH{number}={-1 if e['ms'] is None else e['ms'] // 1000}"]
            rng.shuffle(keys)
            lines += keys
        yield "pls", end.join(lines).encode()
        ET.register_namespace("", "http://xspf.org/ns/0/")
        ns = "{http://xspf.org/ns/0/}"
        root = ET.Element(ns + "playlist", version="1")
        tracks = ET.SubElement(root, ns + "trackList")
        smil = ET.Element("smil")
        ET.SubElement(ET.SubElement(smil, "head"), "title").text = words_of(1, 3)
        seq = ET.SubElement(ET.SubElement(smil, "body"), "seq")
        page = ["<Asx Version=3.0>", "<TITLE>T</Title>"]
        for e in entries:
            track = ET.SubElement(tracks, ns + "track")
            for tag, value in (("title", e["title"]), ("location", e["location"]), ("creator", e["artist"]), ("album", e["album"])):
                if value:
                    ET.SubElement(track, ns + tag).text = value
            values = {"src": e["location"], "trackTitle": e["title"], "trackArtist": e["artist"], "albumTitle": e["album"]}
            if e["ms"] is not None:
                ET.SubElement(track, ns + "duration").text = str(e["ms"])
                values["duration"] = str(e["ms"])
            ET.SubElement(seq, "media", values)
            page += [rng.choice(["<Entry>", "<ENTRY>"]), rng.choice(['<REF HREF="%s"/>', "<ref href = \"%s\" >", '<Ref Href="%s"></REF>']) % html.escape(e["location"]),
                     "<Title>%s</TITLE>" % html.escape(e["title"]), "<author>%s</author>" % html.escape(e["artist"]), "</entry>"]
        encoding = rng.choice(["utf-8", "us-ascii", "utf-16"])
        yield "xspf", ET.tostring(root, encoding=encoding)
        yield "wpl", b'<?wpl version="1.0"?>\n' + ET.tostring(smil, encoding=rng.choice(["utf-8", "us-ascii"])).split(b"?>")[-1]
        yield "asx", end.join(page + ["</ASX>"]).encode()
        lines, at = ['PERFORMER "Disc artist"', 'TITLE "%s"' % words_of(1, 3)], 0
        for number, e in enumerate(entries, 1):
            if number == 1 or rng.random() < 0.2:
                lines.append('FILE "%s" WAVE' % e["location"])
                at = 0
            lines += [f"  TRACK {number:02d} AUDIO", '    TITLE "%s"' % e["title"]]
            if e["artist"]:
                lines.append('    PERFORMER "%s"' % e["artist"])
            lines.append("    INDEX 01 %02d:%02d:%02d" % (at // 4500, at // 75 % 60, at % 75))
            at += rng.randrange(30000)
        yield "cue", end.join(lines).encode()


def main():
    session = Session(os.path.abspath(sys.argv[1]))
    with tempfile.TemporaryDirectory() as directory:
        for index, (kind, raw) in enumerate(generated(directory)):
            path = os.path.join(directory, f"{index}.{kind}")
            with open(path, "wb") as file:
                file.write(raw)
            session.check(kind, path)
            if session.failures:
                sys.exit("FAILED (generated)\n" + "\n".join(session.failures) + "\n" + repr(raw[:1500]))
        print("generated:", session.compared, "converted and read back:", session.converted)
    if len(sys.argv) > 2:
        session = Session(session.executable)
        kinds = {"m3u8": "m3u", "wax": "asx", "wvx": "asx", "zpl": "wpl"}
        for name in sorted(os.listdir(sys.argv[2])):
            path = os.path.join(sys.argv[2], name)
            extension = name.rsplit(".", 1)[-1].lower()
            kind = kinds.get(extension, extension)
            if kind in PARSERS and os.path.isfile(path) and os.path.getsize(path):
                session.check(kind, path)
        print("real files:", session.compared, "refused by both:", session.refused, "not compared:", session.skipped, "converted and read back:", session.converted)
    if session.failures:
        sys.exit("FAILED\n" + "\n".join(session.failures))


if __name__ == "__main__":
    main()
