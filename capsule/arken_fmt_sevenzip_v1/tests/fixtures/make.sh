#!/bin/sh
# Regenerates the fixtures with the 7z command line (7-Zip 23.01 was used). Run in an empty
# directory and copy the archives here. The tests hold the expected content.
set -eu
export TZ=UTC
umask 022
mkdir -p tree/sub/deep tree/empty-dir
printf 'Hello, 7z.\n' > tree/hello.txt
: > tree/empty.txt
i=0; while [ $i -lt 400 ]; do echo "line $i of a compressible file"; i=$((i+1)); done > tree/sub/lines.txt
python3 -c "
open('tree/sub/deep/n\u00e4me \U0001F600.txt','wb').write(b'umlaut \xc3\xa4\n')
# x86-looking code: E8 calls with nearby targets, so that BCJ and BCJ2 have work to do.
code=bytearray()
for i in range(600): code += b'\x55\x89\xe5\xe8' + ((5000 - i * 9) & 0xffffffff).to_bytes(4,'little') + bytes([i & 255])
open('tree/sub/code.bin','wb').write(code)
"
ln -s hello.txt tree/link
chmod 755 tree/sub/lines.txt
find tree -exec touch -h -d '2023-11-14T22:13:20Z' {} +
make() { name=$1; shift; 7z a -bso0 -bsp0 -snl "$@" "$name.7z" ./tree/* ; }
make lzma2-solid -m0=lzma2
make lzma2-nonsolid -m0=lzma2 -ms=off
make lzma-plain-header -m0=lzma -mhc=off
make ppmd-solid -m0=ppmd:mem=1m
make copy -m0=copy
make bcj2 -m0=bcj2 -m1=lzma:d=64k -m2=lzma:d=64k -m3=lzma:d=64k -mb0:1 -mb0s1:2 -mb0s2:3
make bcj -m0=bcj -m1=lzma2
make delta-bcj -m0=delta:2 -m1=bcj -m2=lzma2
for f in arm armt arm64 ppc sparc ia64; do make $f -m0=$f -m1=lzma2; done
make deflate -m0=deflate
make bzip2 -m0=bzip2
make encrypted -psecret
make encrypted-header -psecret -mhe=on
