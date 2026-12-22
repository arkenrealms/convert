#!/usr/bin/env python3
"""Authoring-time trainer of the detection statistics (src/models.inc). Never run by the build.

usage: python3 -I train_models.py <capsule directory> <django checkout> <wooorm/udhr checkout> <stopwords-iso checkout>
Letter-pair costs are -log2 P(next | previous) in eighths of a bit, for pairs that contain a
non-ASCII letter; character costs are -log2 P(character) for Japanese, Chinese and Korean."""
import collections, html, json, math, re, sys, unicodedata
from pathlib import Path
capsule, django, udhr, stop = map(Path, sys.argv[1:5])
LANGS = {  # name: (django locales, udhr codes, stopwords codes)
 "fr": (["fr"],["fra"],["fr"]), "de": (["de"],["deu_1996"],["de"]), "es": (["es"],["spa"],["es"]), "pt": (["pt","pt_BR"],["por_BR","por_PT"],["pt"]),
 "it": (["it"],["ita"],["it"]), "nl": (["nl"],["nld"],["nl"]), "sv": (["sv"],["swe"],["sv"]), "da": (["da"],["dan"],["da"]), "nb": (["nb","nn"],["nob","nno"],["no"]),
 "fi": (["fi"],["fin"],["fi"]), "is": (["is"],["isl"],[]), "et": (["et"],["est"],["et"]), "lv": (["lv"],["lav"],["lv"]), "lt": (["lt"],["lit"],["lt"]),
 "pl": (["pl"],["pol"],["pl"]), "cs": (["cs"],["ces"],["cs"]), "sk": (["sk"],["slk"],["sk"]), "hu": (["hu"],["hun"],["hu"]), "hr": (["hr","bs","sr_Latn"],["hrv","bos_latn"],["hr"]),
 "sl": (["sl"],["slv"],["sl"]), "ro": (["ro"],["ron_2006"],["ro"]), "tr": (["tr"],["tur"],["tr"]), "sq": (["sq"],["als"],[]), "ga": (["ga"],["gle"],["ga"]),
 "cy": (["cy"],["cym"],[]), "eo": (["eo"],["epo"],["eo"]), "mt": ([],["mlt"],[]), "ca": (["ca"],["cat"],["ca"]), "vi": (["vi"],["vie"],["vi"]),
 "gl": (["gl"],["glg"],["gl"]), "lb": (["lb"],["ltz"],[]), "br": (["br"],["bre"],["br"]), "gd": (["gd"],["gla"],[]),
 "ru": (["ru"],["rus"],["ru"]), "uk": (["uk"],["ukr"],["uk"]), "bg": (["bg"],["bul"],["bg"]), "be": (["be"],["bel"],[]), "sr": (["sr"],["srp_cyrl"],[]), "mk": (["mk"],["mkd"],[]),
 "el": (["el"],["ell_monotonic"],["el"]), "he": (["he"],["heb"],["he"]), "ar": (["ar"],["arb"],["ar"]), "fa": (["fa"],["pes_1"],["fa"]), "th": (["th"],["tha"],["th"])}
CJK = {"ja": (["ja"],["jpn"],["ja"]), "zhs": (["zh_Hans"],["cmn_hans"],["zh"]), "zht": (["zh_Hant"],["cmn_hant"],[]), "ko": (["ko"],["kor"],["ko"])}
stopwords = json.loads((stop / "stopwords-iso.json").read_text())
def corpus(spec, name):
    parts = []
    for loc in spec[0]:
        for po in sorted(django.glob(f"django/**/locale/{loc}/LC_MESSAGES/*.po")):
            body = re.sub(r'"\n"', "", po.read_text("utf-8"))
            for m in re.finditer(r'^msgstr(?:\[\d\])? "(.*)"$', body, re.M):
                parts.append(re.sub(r"%\(\w+\)\w|%\w|\{\w*\}|\\.|<[^>]*>", " ", m.group(1)))
    for code in spec[1]:
        f = udhr / "declaration" / f"{code}.html"
        if not f.exists(): print("missing", name, code, file=sys.stderr); continue
        body = html.unescape(re.sub(r"<[^>]*>", " ", f.read_text("utf-8").split("<body>")[1]))
        parts += [body] * 2
    for code in spec[2]: parts += [" ".join(stopwords[code])]
    return unicodedata.normalize("NFC", " \n ".join(parts))
def fold(c):
    l = c.lower(); return l if len(l) == 1 else c
def vietnamese(text):
    out = []
    for c in text:
        try: c.encode("cp1258"); out.append(c); continue
        except UnicodeError: pass
        full = unicodedata.normalize("NFD", c)
        for tone in "\u0300\u0301\u0303\u0309\u0323":
            if tone in full[1:]:
                out.append(unicodedata.normalize("NFC", full.replace(tone, "", 1)) + tone); break
        else: out.append(c)
    return "".join(out)
letter = lambda c: unicodedata.category(c)[0] in "LM"
keys, costs, langs, alphabet = [], [], [], []
for name, spec in LANGS.items():
    text = corpus(spec, name)
    if name == "ro": text += text.translate(str.maketrans("șțȘȚ", "şţŞŢ"))
    if name == "vi": text = vietnamese(text)
    text = [fold(c) if letter(c) else " " for c in text]
    prior, pairs = collections.Counter(), collections.Counter()
    for a, b in zip(text, text[1:]):
        prior[a] += 1; pairs[a, b] += 1
    freq = collections.Counter(c for c in text if ord(c) > 127); total = sum(freq.values())
    letters = sorted(ord(c) for c, n in freq.items() if n / total > 0.0004 and ord(c) < 0x10000)
    entries = []
    for (a, b), n in pairs.items():
        if ord(a) < 128 and ord(b) < 128 or ord(a) not in letters and ord(a) > 127 or ord(b) not in letters and ord(b) > 127: continue
        if n < 2 and total > 4000: continue
        entries.append((ord(a) << 16 | ord(b), min(88, max(1, round(-8 * math.log2(n / (prior[a] + 8)))))))
    entries.sort()
    langs.append((name, len(keys), len(entries), len(alphabet), len(letters)))
    keys += [k for k, _ in entries]; costs += [c for _, c in entries]; alphabet += letters
    print(name, len(text), total, len(letters), len(entries), file=sys.stderr)
cjk, chars, charCosts = [], [], []
for name, spec in CJK.items():
    freq = collections.Counter(c for c in corpus(spec, name) if 127 < ord(c) < 0x10000); total = sum(freq.values())
    top = sorted((ord(c), min(104, round(-8 * math.log2(n / total)))) for c, n in freq.most_common(1500))
    cjk.append((name, len(chars), len(top))); chars += [c for c, _ in top]; charCosts += [c for _, c in top]
    print(name, total, len(freq), len(top), file=sys.stderr)
folds = [x for c in range(0x80, 0x2000) if letter(chr(c)) and fold(chr(c)) != chr(c) for x in (c, ord(fold(chr(c)))) if ord(fold(chr(c))) > 127]
out = ["// Generated by tools/train_models.py (statistics only; sources in NOTES.md). Do not edit.\n"]
def array(name, type, values):
    lines, line = [], ""
    for v in values:
        t = str(v) + ","
        if len(line) + len(t) > 158: lines.append(line); line = ""
        line += t
    out.append(f"constexpr {type} {name}[{len(values)}] = {{\n" + "\n".join(lines + [line]) + "\n};\n")
array("kPairKeys", "std::uint32_t", keys); array("kPairCosts", "std::uint8_t", costs); array("kAlphabets", "std::uint16_t", alphabet)
array("kCharacters", "std::uint16_t", chars); array("kCharacterCosts", "std::uint8_t", charCosts); array("kFold", "std::uint16_t", folds)
out.append("struct Language { std::string_view name; std::uint32_t pairs, pairCount, letters, letterCount; };\nconstexpr Language kLanguages[] = {\n"
    + "\n".join('{"%s",%d,%d,%d,%d},' % l for l in langs) + "\n};\n")
out.append("struct Characters { std::string_view name; std::uint32_t first, count; };\nconstexpr Characters kIdeographic[] = {\n"
    + "\n".join('{"%s",%d,%d},' % l for l in cjk) + "\n};\n")
(capsule / "src/models.inc").write_text("".join(out))
