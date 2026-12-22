#!/bin/sh
# Regenerates the fixtures (not part of the build):
#   sh make.sh <arken-fmt-xz-xz_tests> <riscv encoder>
# xz 5.4.5 and lzma_alone 9.22 (LZMA SDK, Debian package lzma-alone) write everything except
# riscv.xz: xz 5.4 predates that filter, so pass any command that compresses stdin to stdout
# like `xz -C crc64 --riscv --lzma2` of xz 5.6 or newer.
set -eu
cd "$(dirname "$0")"
plain=$(mktemp)
"$1" --plain > "$plain"
pack() { out=$1; shift; xz -T1 -c "$@" < "$plain" > "$out"; }
pack x86.xz -C crc64 --x86 --lzma2=dict=64KiB
pack powerpc.xz -C crc64 --powerpc --lzma2=dict=64KiB
pack ia64.xz -C crc64 --ia64 --lzma2=dict=64KiB
pack arm.xz -C crc32 --arm --lzma2=preset=6
pack armthumb.xz -C crc64 --armthumb --lzma2=dict=64KiB
pack sparc.xz -C sha256 --sparc --lzma2=dict=64KiB
pack arm64.xz -C none --arm64 --lzma2=dict=64KiB
pack delta.xz -C crc32 --delta=dist=4 --lzma2=dict=64KiB
pack chain.xz -C sha256 --x86 --delta=dist=1 --delta=dist=256 --lzma2=dict=64KiB,lc=1,lp=3,pb=0
pack dictionary-1536m.xz -C crc32 --lzma2=preset=0,dict=1536MiB
"$2" < "$plain" > riscv.xz
xz -T2 --block-size=1000 -C crc64 -c < "$plain" > blocks.xz
{ xz -C sha256 -c < "$plain"; head -c 12 /dev/zero; head -c 1000 "$plain" | xz -C crc32 -0 -c; tail -c +1001 "$plain" | xz -9e -c; } > streams.xz
xz --format=lzma -c < "$plain" > xz-tool.lzma
lzma_alone e "$plain" known-size.lzma -d16 > /dev/null 2>&1
lzma_alone e "$plain" end-marker.lzma -d16 -eos > /dev/null 2>&1
lzma_alone e "$plain" lc0lp4pb0.lzma -d16 -lc0 -lp4 -pb0 > /dev/null 2>&1
lzma_alone e "$plain" lc8.lzma -d16 -lc8 > /dev/null 2>&1
lzma_alone e "$plain" small-dictionary.lzma -d12 > /dev/null 2>&1
# -eos stores an unknown size; put the known one in.
{ head -c 5 end-marker.lzma; head -c 13 known-size.lzma | tail -c 8; tail -c +14 end-marker.lzma; } > known-size-end-marker.lzma
rm -f "$plain"
