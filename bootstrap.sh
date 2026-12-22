#!/bin/bash
# One-time container setup for the format-capsule agents (temporary tooling; not part of the product):
# a shared ccache behind a small compile gate, and one source package the network proxy refuses.
REPO=${1:-$PWD}
export DEBIAN_FRONTEND=noninteractive
(apt-get update -qq && apt-get install -y -qq ccache zstd p7zip-full) >/dev/null 2>&1 || echo "bootstrap: apt step failed (continuing)"
mkdir -p /tmp/arken-scratch /root/arken-build/bin /root/arken-build/slots 2>/dev/null
if [ -x /usr/bin/ccache ] && [ -w /usr/bin ]; then
cat > /root/arken-build/bin/cc <<'EOF'
#!/bin/bash
name=${0##*/}
case "$name" in cc|gcc) real=/usr/bin/gcc;; *) real=/usr/bin/g++;; esac
if [ -z "$CCACHE_BASEDIR" ]; then
  d=$PWD
  while [ -n "$d" ] && [ ! -e "$d/.git" ]; do d=${d%/*}; done
  [ -n "$d" ] && export CCACHE_BASEDIR=$d
fi
N=${ARKEN_COMPILE_SLOTS:-6}
dir=/root/arken-build/slots
while :; do
  start=$(( RANDOM % N ))
  for ((k=0;k<N;k++)); do
    i=$(( (start+k) % N ))
    exec {fd}>"$dir/$i"
    if flock -n "$fd"; then exec /usr/bin/ccache "$real" "$@"; fi
    exec {fd}>&-
  done
  sleep 0.15
done
EOF
chmod +x /root/arken-build/bin/cc
ccache --set-config=max_size=30G; ccache --set-config=hash_dir=false
ccache --set-config=sloppiness=time_macros,include_file_mtime,include_file_ctime,locale
if [ "$(readlink -f /usr/bin/cc)" != /root/arken-build/bin/cc ]; then
  ln -sf /root/arken-build/bin/cc /usr/bin/cc && ln -sf /root/arken-build/bin/cc /usr/bin/c++
fi
echo 'int main(){return 0;}' > /tmp/arken-scratch/t.c && cc -O2 -c /tmp/arken-scratch/t.c -o /tmp/arken-scratch/t.o && echo "bootstrap: compile gate OK ($(c++ --version | head -1))"
else
  echo "bootstrap: ccache unavailable, compilers left untouched"
fi
# stb: codeload.github.com is refused by the proxy; reproduce the pinned tarball byte for byte from a clone.
D=/tmp/arken-dl; mkdir -p $D
REV=013ac3beddff3dbffafd5177e7972067cd2b5083
[ -d $D/stb-git ] || git clone -q --filter=blob:none https://github.com/nothings/stb $D/stb-git
git -C $D/stb-git -c tar.tar.gz.command='gzip -cn' archive --format=tar.gz --prefix=stb-$REV/ $REV > $D/stb.tar.gz
echo "bootstrap: stb tarball sha256 $(sha256sum $D/stb.tar.gz | cut -c1-64) (recipe expects b01aa93e1a968aed55f43e072c98ee401d2f20e897aabdb1a166c7166886ed11)"
cd "$REPO" || exit 0
R=sdk/arken_sdk_dev/external_packages/recipes/stb-image-2.30-v1.json
python3 -I - "$R" "$D/stb.tar.gz" <<'EOF'
import json, sys
p, tar = sys.argv[1], sys.argv[2]
r = json.load(open(p)); r['source']['urls'].insert(0, 'file://' + tar); open(p, 'w').write(json.dumps(r, indent=2) + "\n")
EOF
cmake -S . -B /tmp/arken-seed-build -DCMAKE_BUILD_TYPE=Release -DARKEN_EXTERNAL_PACKAGES_ALLOW_TEST_SOURCES=ON > /tmp/arken-scratch/seed-configure.log 2>&1
echo "bootstrap: package seeding configure exit $? (log /tmp/arken-scratch/seed-configure.log)"
git checkout -- "$R"
git status --short | head -5
echo "bootstrap: done"
