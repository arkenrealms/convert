#!/bin/sh
# Regenerates the fixtures with other software: zstd 1.5.5 CLI, pzstd, GNU tar, python-zstandard. Not part of the build.
set -eu
cd "$(dirname "$0")"
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
i=0
while [ $i -lt 100 ]; do echo "hello hello zstandard"; i=$((i + 1)); done > "$scratch/greeting"
# Known size and checksum; then from a pipe with no size, no checksum and a 128 MiB window.
zstd -q -19 -c "$scratch/greeting" > cli-file.zst
zstd -q --no-check --long=27 -c < "$scratch/greeting" > cli-pipe-long27.zst
pzstd -q -p 2 -c "$scratch/greeting" > pzstd.zst
printf 'hello hello zstandard\n' > "$scratch/raw-dictionary"
python3 - "$scratch/greeting" <<'PY'
import sys, zstandard
data = open(sys.argv[1], "rb").read()
words = [b"%d hello zstandard %d dictionary\n" % (i, i * i) for i in range(3000)]
trained = zstandard.train_dictionary(4096, words)
open("dictionary-required.zst", "wb").write(zstandard.ZstdCompressor(dict_data=trained).compress(data))
stream = zstandard.ZstdCompressor(level=5).compressobj()
open("python-flushed.zst", "wb").write(stream.compress(data[:500]) + stream.flush(zstandard.COMPRESSOBJ_FLUSH_BLOCK) + stream.compress(data[500:]) + stream.flush())
PY
mkdir "$scratch/d"
printf 'one' > "$scratch/d/one.txt"
ln -s one.txt "$scratch/d/link"
tar -C "$scratch" --format=gnu --owner=0 --group=0 --numeric-owner --mtime=@1700000000 --sort=name --mode=u=rwX,go=rX -cf - d | zstd -q -c > gnu-tar.tar.zst
