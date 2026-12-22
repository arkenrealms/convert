#!/bin/sh
# Regenerates the fixtures with Info-ZIP zip, 7-Zip and Python zipfile. Not run by the tests.
# Usage: make.sh <new empty output directory>
set -eu
out=$(cd "${1:?usage: make.sh <output directory>}" && pwd)
work=$(mktemp -d)
cd "$work"
export TZ=UTC LC_ALL=C.UTF-8
umask 022
mkdir tree
for i in $(seq 50); do echo "hello zip fixture"; done > tree/hello.txt
echo e > "tree/é.txt"
chmod 640 tree/hello.txt
touch -d @1600000000 tree/hello.txt
7z a -bso0 -tzip "$out/7zip.zip" tree
7z a -bso0 -tzip -psecret -mem=AES256 "$out/encrypted-aes.zip" tree
ln -s hello.txt tree/link
zip -qry "$out/infozip.zip" tree
zip -qry -P secret "$out/encrypted-traditional.zip" tree
python3 - "$out" <<'P'
import sys, zipfile
class Pipe:  # not seekable, so zipfile writes data descriptors
    def __init__(self, path): self.file = open(path, "wb")
    def write(self, data): return self.file.write(data)
    def flush(self): self.file.flush()
def write(target, zip64):
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as z:
        z.write("tree")
        for name in ("tree/hello.txt", "tree/é.txt"):
            info = zipfile.ZipInfo.from_file(name)
            info.compress_type = zipfile.ZIP_DEFLATED
            with open(name, "rb") as source, z.open(info, "w", force_zip64=zip64) as member:
                member.write(source.read())
write(sys.argv[1] + "/python-zip64.zip", True)
write(Pipe(sys.argv[1] + "/python-stream.zip"), False)
write(Pipe(sys.argv[1] + "/python-stream-zip64.zip"), True)
P
