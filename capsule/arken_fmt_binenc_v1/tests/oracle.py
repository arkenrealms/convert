"""Oracle for arken_fmt_binenc_v1: python base64/binascii and the openssl command line.

generate DIR | corpus DIR FILES | verify DIR   (see oracle_tests.cpp)

expect.tsv holds, per manifest id, "same PATH" (the output must equal that file) or
"fail CODES" (a typed failure, one of the comma-separated codes) or "note REASON" (tallied).
"""
import base64
import binascii
import collections
import os
import random
import re
import shutil
import subprocess
import sys

mode, root = sys.argv[1], sys.argv[2]
OPENSSL = shutil.which("openssl")


class Cases:
    def __init__(self):
        self.count = 0
        self.manifest = open(os.path.join(root, "manifest.tsv"), "w")
        self.expect = open(os.path.join(root, "expect.tsv"), "w")

    def store(self, name, data):
        path = os.path.join(root, name)
        with open(path, "wb") as f:
            f.write(data)
        return path

    def add(self, source, target, data, expected, kind="", **options):
        """data: bytes or an existing path; expected: bytes, or a string fail/note verdict."""
        ident = "c%05d" % self.count
        self.count += 1
        path = data if isinstance(data, str) else self.store(ident + ".in", data)
        fields = [ident, source, target, path] + ["%s=%s" % item for item in options.items()]
        self.manifest.write("\t".join(fields) + "\n")
        if isinstance(expected, bytes):
            expected = "same " + self.store(ident + ".want", expected)
        self.expect.write("%s\t%s\t%s\n" % (ident, kind or source + "->" + target, expected))

    def close(self):
        self.manifest.close()
        self.expect.close()


def fold(text, width):
    if not width:
        return text
    return b"".join(text[i:i + width] + b"\n" for i in range(0, len(text), width))


def uuencode(data, backtick=True, name=b"data.bin"):
    lines = [binascii.b2a_uu(data[i:i + 45], backtick=backtick) for i in range(0, len(data), 45)]
    return b"begin 644 " + name + b"\n" + b"".join(lines) + (b"`" if backtick else b" ") + b"\nend\n"


def openssl(*arguments, data=None):
    done = subprocess.run([OPENSSL, *arguments], input=data, capture_output=True, check=False)
    return done.stdout if done.returncode == 0 else None


def generate():
    cases = Cases()
    rng = random.Random(4648)
    flag = {True: "true", False: "false"}
    sizes = list(range(1, 40)) + [44, 45, 46, 57, 58, 90, 135, 255, 256, 1000, 4096, 100003]
    for size in sizes:
        data = bytearray(rng.randbytes(size))
        for at in range(0, size - 8, 40):
            data[at:at + 8] = bytes(8)
        data = bytes(data)
        for width in (0, 4, 64, 76):
            for url in (False, True):
                text = (base64.urlsafe_b64encode if url else base64.b64encode)(data)
                cases.add("bin", "base64", data, fold(text, width), url_safe=flag[url], wrap=width)
                cases.add("bin", "base64", data, fold(text.rstrip(b"="), width), url_safe=flag[url], wrap=width, padding="false")
                cases.add("base64", "bin", fold(text, width), data)
                cases.add("base64", "bin", fold(text.rstrip(b"="), width), data)
            for hexed in (False, True):
                text = (base64.b32hexencode if hexed else base64.b32encode)(data)
                cases.add("bin", "base32", data, fold(text, width), hex_alphabet=flag[hexed], wrap=width)
                cases.add("base32", "bin", fold(text, width), data, hex_alphabet=flag[hexed])
                cases.add("base32", "bin", fold(text.rstrip(b"=").lower(), width), data, hex_alphabet=flag[hexed])
            text = binascii.hexlify(data)
            cases.add("bin", "hex", data, fold(text, width), wrap=width)
            cases.add("bin", "hex", data, fold(text.upper(), width), wrap=width, uppercase="true")
            cases.add("hex", "bin", fold(text, width), data)
            for raw in (False, True):
                text = base64.a85encode(data, adobe=not raw, wrapcol=width) + (b"\n" if width else b"")
                cases.add("bin", "ascii85", data, text, raw=flag[raw], wrap=width)
                cases.add("ascii85", "bin", text, data, raw=flag[raw])
        for separator in (":", "-", " "):
            cases.add("hex", "bin", binascii.hexlify(data, separator), data)
        cases.add("hex", "bin", b" ".join(b"0x%02X" % byte for byte in data), data)
        cases.add("bin", "uue", data, uuencode(data))
        cases.add("bin", "uue", data, uuencode(data, name=b"x y").replace(b"644", b"0600", 1), name="x y", mode="0600")
        for backtick in (False, True):
            cases.add("uue", "bin", uuencode(data, backtick), data)
            cases.add("uue", "bin", b"From: me\r\n\r\n" + uuencode(data, backtick).replace(b"\n", b"\r\n"), data)
        stripped = b"".join(line.rstrip() + b"\n" for line in uuencode(data, False).split(b"\n"))
        cases.add("uue", "bin", stripped, data, restore_stripped_spaces="true")
    # Random edits: base64 must agree with python's strict decoder wherever that one accepts.
    for _ in range(3000):
        text = bytearray(base64.b64encode(rng.randbytes(rng.randrange(1, 12))))
        text[rng.randrange(len(text))] = rng.choice(b"ABCxyz019+/==!*\x00\xff")
        text = bytes(text)
        try:
            data = binascii.a2b_base64(text, strict_mode=True)
        except binascii.Error:
            data = None
        if data and base64.b64encode(data) == text:
            cases.add("base64", "bin", text, data, "edited base64")
        elif data:
            cases.add("base64", "bin", text, "fail noncanonical_tail", "edited base64")
        elif b"=" in text:
            cases.add("base64", "bin", text, "fail invalid_character,invalid_padding,trailing_data,truncated,noncanonical_tail", "edited base64")
        else:  # padding edited away; python wants it, this decoder does not
            cases.add("base64", "bin", text, "note unpadded", "edited base64")
    if OPENSSL:
        ders = []
        for curve in ("prime256v1", "secp384r1", "secp521r1"):
            pem = openssl("ecparam", "-name", curve, "-genkey", "-noout")
            ders.append(("EC PRIVATE KEY", pem, openssl("ec", "-outform", "DER", data=pem), None))
            pkcs8 = openssl("pkcs8", "-topk8", "-nocrypt", data=pem)
            ders.append(("PRIVATE KEY", pkcs8, openssl("pkey", "-outform", "DER", data=pkcs8), "pkey"))
            public = openssl("ec", "-pubout", data=pem)
            ders.append(("PUBLIC KEY", public, openssl("pkey", "-pubin", "-pubout", "-outform", "DER", data=public), None))
            encrypted = openssl("ec", "-aes128", "-passout", "pass:oracle", data=pem)
            if encrypted:
                cases.add("pem", "der", encrypted, "fail encrypted_pem", "openssl encrypted key")
            sealed = openssl("pkcs8", "-topk8", "-passout", "pass:oracle", data=pem)
            if sealed:
                body = b"".join(sealed.split(b"\n")[1:-2])
                cases.add("pem", "der", sealed, base64.b64decode(body), "openssl encrypted PKCS#8")
        for label, pem, der, _ in ders:
            if not pem or not der:
                sys.exit("openssl could not produce " + label)
            if label != "PRIVATE KEY":  # openssl re-encodes private keys; the others are byte-exact
                cases.add("pem", "der", pem, der, "openssl pem->der")
            cases.add("der", "pem", base64.b64decode(b"".join(pem.split(b"\n")[1:-2])), pem, "openssl der->pem", label=label)
        for size in (1, 47, 48, 49, 5000):
            data = rng.randbytes(size)
            cases.add("bin", "base64", data, openssl("base64", "-e", data=data), "openssl base64", wrap=64)
    else:
        print("SKIPPED: the openssl command is not available; its cases did not run")
    cases.close()
    print("oracle cases: %d (python%s)" % (cases.count, " and openssl" if OPENSSL else ""))


BLOCK = re.compile(rb"^-----BEGIN ([^\r\n]*?)-----[ \t]*\r?\n(.*?)^-----END \1-----[ \t]*\r?$", re.S | re.M)


def corpus(base):
    cases = Cases()
    for folder, folders, names in os.walk(base):
        folders[:] = sorted(f for f in folders if f != ".git")
        for name in sorted(names):
            path = os.path.join(folder, name)
            if "\t" in path or os.path.islink(path) or os.path.getsize(path) > 32 << 20:
                continue
            with open(path, "rb") as f:
                data = f.read()
            if not data:
                continue
            if name.endswith((".uu", ".uue")):
                cases.add("uue", "bin", path, uudecode(data), "corpus uue")
            elif name.endswith((".der", ".crt", ".cer", ".crl", ".p8")) and data[0] == 0x30:
                whole = b"-----BEGIN X-----\n" + fold(base64.b64encode(data), 64) + b"-----END X-----\n"
                cases.add("der", "pem", path, whole if spans(data) else "note not one definite value", "corpus der", label="X")
            elif re.search(rb"^-----BEGIN ", data, re.M) and not name.endswith((".php", ".phpt", ".py", ".rst", ".inc", ".t", ".md")):
                blocks = BLOCK.findall(data)
                for index, (label, body) in enumerate(blocks[:8] or [(b"", b"")]):
                    verdict = "note outside the oracle"
                    if b"Proc-Type" in body:
                        verdict = "fail encrypted_pem"
                    elif body and b":" not in body:
                        try:
                            verdict = binascii.a2b_base64(b"".join(body.split()), strict_mode=True)
                        except binascii.Error:
                            pass
                    cases.add("pem", "bin", path, verdict, "corpus pem->bin", index=index)
                    if isinstance(verdict, bytes) and not spans(verdict):
                        verdict = "note not one definite value"
                    cases.add("pem", "der", path, verdict, "corpus pem->der", index=index)
            for text in re.findall(rb"<~[!-uz\s]+~>", data)[:4]:
                try:
                    cases.add("ascii85", "bin", text, ascii85(text), "corpus ascii85")
                except ValueError:
                    pass
            if name.endswith(".pdf"):
                for text in re.findall(rb"/(?:ASCII85Decode|A85)\b[^>]{0,400}>>\s*stream\r?\n(.*?)endstream", data, re.S):
                    framed = text.strip() if text.lstrip().startswith(b"<~") else b"<~" + text.strip()
                    try:
                        verdict = ascii85(framed)
                    except ValueError as error:
                        verdict = "note python: " + re.sub("found: .*", "found", str(error))
                    cases.add("ascii85", "bin", text, verdict, "corpus pdf ascii85")
    cases.close()


def ascii85(framed):
    data = base64.a85decode(framed, adobe=True)
    digits = len(re.sub(rb"[\sz]", b"", framed[2:-2]))
    if digits % 5 == 1:  # python drops a lone final digit without a word; Adobe calls it an error
        return "fail truncated"
    return data or "fail empty_payload"


def spans(data):
    """One definite-length BER value that is exactly the data."""
    if len(data) < 2 or data[0] == 0 or data[0] & 0x1F == 0x1F or data[1] == 0x80:
        return False
    if data[1] < 0x80:
        return len(data) == 2 + data[1]
    count = data[1] & 0x7F
    return len(data) == 2 + count + int.from_bytes(data[2:2 + count], "big")


def uudecode(data):
    lines = iter(data.split(b"\n"))
    for line in lines:
        if re.match(rb"begin(-base64)? [0-7]{3,} \S", line):
            break
    else:
        return "note no begin line"
    if line.startswith(b"begin-base64"):
        return base64.b64decode(b"".join(iter(lambda: next(lines).strip(), b"====")))
    out = []
    for line in lines:
        if line.strip() == b"end":
            return b"".join(out)
        try:
            out.append(binascii.a2b_uu(line.rstrip(b"\r")))
        except binascii.Error as error:
            return "note python: %s" % error
    return "note no end line"


def verify():
    tally = collections.Counter()
    wrong = 0
    for line in open(os.path.join(root, "expect.tsv")):
        ident, kind, expected = line.rstrip("\n").split("\t")
        out, err = os.path.join(root, ident + ".out"), os.path.join(root, ident + ".err")
        failure = open(err).read().split("\t") if os.path.exists(err) else None
        verdict, _, detail = expected.partition(" ")
        if verdict == "note":
            tally[kind, detail + " -> " + (failure[0] if failure else "converted")] += 1
            if os.environ.get("ARKEN_ORACLE_VERBOSE") and failure:
                print(next(l for l in open(os.path.join(root, "manifest.tsv")) if l.startswith(ident)).rstrip("\n"), failure)
            continue
        if verdict == "same":
            good = not failure and open(out, "rb").read() == open(detail, "rb").read()
        else:
            good = bool(failure) and failure[0] in detail.split(",")
        tally[kind, "agree" if good else "DISAGREE"] += 1
        if not good:
            wrong += 1
            if wrong <= 20:
                source = next(l for l in open(os.path.join(root, "manifest.tsv")) if l.startswith(ident))
                print("DISAGREE", source.rstrip("\n"), expected, failure)
    for (kind, what), count in sorted(tally.items()):
        print("%-28s %-44s %d" % (kind, what, count))
    sys.exit(1 if wrong or not tally else 0)


if mode == "generate":
    generate()
elif mode == "corpus":
    corpus(sys.argv[3])
else:
    verify()
