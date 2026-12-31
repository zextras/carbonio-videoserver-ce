#!/bin/bash
set -euo pipefail
# usage: run.sh [seeds] [frames per seed]
# env: JANUS_TARBALL (v1.4.5.tar.gz), SPEECH (16 kHz mono s16le raw), OPUS_INC (opus headers), OPUS_LIBDIR (libopus.so)
HERE=$(cd "$(dirname "$0")" && pwd)
REPO=$(cd "$HERE/../.." && pwd)
PKG="$REPO/videoserver/videoserver"
W=/home/mattogalvagni/IdeaProjects/videoserver-cpu-2026-12-30
TARBALL=${JANUS_TARBALL:-/home/mattogalvagni/IdeaProjects/wsc-webinar-repro/investigation-2026-12-05/janus/build/dl/v1.4.5.tar.gz}
SPEECH=${SPEECH:-/home/mattogalvagni/IdeaProjects/wsc-webinar-repro/investigation-2026-12-05/opusbench/audio/speech16k.raw}
OPUS_INC=${OPUS_INC:-/home/mattogalvagni/IdeaProjects/wsc-webinar-repro/investigation-2026-12-05/opusbench/src/opus-1.6.1/include}
OPUS_LIBDIR=${OPUS_LIBDIR:-$W/artifacts/published-devel/x/carbonio-libopus_1.6.1-2jammy_amd64/opt/zextras/common/lib}
SEEDS=${1:-300}
FRAMES=${2:-3000}
BUILD=$(mktemp -d)
trap 'rm -rf "${BUILD:?}"' EXIT
mkdir "$BUILD/orig" "$BUILD/new"
tar -xzf "$TARBALL" -C "$BUILD/orig"
tar -xzf "$TARBALL" -C "$BUILD/new"
# shellcheck disable=SC2016
mapfile -t PATCHES < <(sed -n 's|^  patch -p1 <"${srcdir}/\(.*\)"$|\1|p' "$PKG/PKGBUILD")
for p in "${PATCHES[@]}"; do
  patch -s -p1 -d "$BUILD/new/janus-gateway-1.4.5" <"$PKG/$p"
  [[ $p == *zero-mix-cache* ]] || patch -s -p1 -d "$BUILD/orig/janus-gateway-1.4.5" <"$PKG/$p"
done
echo "patches applied to new: ${#PATCHES[@]}, to orig: $((${#PATCHES[@]} - 1))"
python3 -I "$HERE/gen.py" --check "$BUILD/new/janus-gateway-1.4.5/src/plugins/janus_audiobridge.c"
python3 -I "$HERE/gen.py" "$BUILD/orig/janus-gateway-1.4.5/src/plugins/janus_audiobridge.c" "$HERE" orig
python3 -I "$HERE/gen.py" "$BUILD/new/janus-gateway-1.4.5/src/plugins/janus_audiobridge.c" "$HERE" new
gcc -O2 -Wall -Wno-unused -I"$OPUS_INC" -c "$HERE/impl_orig.c" -o "$BUILD/impl_orig.o"
gcc -O2 -Wall -Wno-unused -I"$OPUS_INC" -c "$HERE/impl_new.c" -o "$BUILD/impl_new.o"
gcc -O2 -Wall -I"$OPUS_INC" -c "$HERE/main.c" -o "$BUILD/main.o"
gcc -o "$BUILD/zerodiff" "$BUILD/main.o" "$BUILD/impl_orig.o" "$BUILD/impl_new.o" -L"$OPUS_LIBDIR" -lopus -Wl,-rpath,"$OPUS_LIBDIR"
ldd "$BUILD/zerodiff" | grep opus
"$BUILD/zerodiff" "$SPEECH" "$SEEDS" "$FRAMES"
