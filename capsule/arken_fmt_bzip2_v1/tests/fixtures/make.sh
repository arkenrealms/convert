#!/bin/sh
# How the fixtures were made (bzip2 1.0.8, GNU tar 1.35). Run in an empty directory.
set -e
printf 'Hello from the bzip2 command.\n' | bzip2 -1 > greeting.txt.bz2
mkdir -p t/docs
echo hi > t/docs/hi.txt
ln -s docs/hi.txt t/latest
tar --sort=name --mtime=@1600000000 --owner=0 --group=0 --numeric-owner -C t -cjf gnu.tar.bz2 docs latest
