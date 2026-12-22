#!/bin/sh
# Regenerates the fixtures with GNU tar and Python tarfile. Not run by the tests.
set -eu
out=$(cd "$(dirname "$0")" && pwd)
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
cd "$work"
umask 022
long=$(printf 'w%.0s' $(seq 200)); d=$(printf 'd%.0s' $(seq 90)); f=$(printf 'f%.0s' $(seq 90))
mkdir -p tree "wide/tree" "deep/tree/$d"
printf 'hello\n' > tree/hello.txt; chmod 640 tree/hello.txt; ln tree/hello.txt tree/hard.txt; ln -s hello.txt tree/link
chmod 755 tree
touch -d @1600000000 tree/hello.txt
opts="--sort=name --owner=user:1000 --group=group:1000 -b 2"
tar $opts --format=v7 -cf "$out/v7.tar" tree
mkfifo tree/pipe; mkdir "tree/$d"; printf 'deep\n' > "tree/$d/$f"
tar $opts --format=ustar -cf "$out/ustar.tar" tree
printf 'wide\n' > "tree/$long"; ln -s "$long" tree/long-link
tar $opts --format=gnu -cf "$out/gnu.tar" tree
tar $opts --format=pax -cf "$out/pax.tar" tree
python3 - "$out" <<'P'
import sys, tarfile
for name, form in (("python-pax", tarfile.PAX_FORMAT), ("python-gnu", tarfile.GNU_FORMAT)):
    with tarfile.open(f"{sys.argv[1]}/{name}.tar", "w", format=form, copybufsize=1024) as t:
        t.add("tree")
P
