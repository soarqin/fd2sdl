#!/usr/bin/env bash
# Linux / WSL x86_64。构建独立的 DOSBox normal 解释器，仅用于本机原版覆盖。
set -euo pipefail
cd "$(dirname "$0")/../.."
export W="$PWD/build/test-artifacts/runs/original-pc"
S="$W/sources"
src="$S/dosbox-0.74-3"
if [[ "$(realpath -m "$W")" != "$W" || "$(realpath -m "$S")" != "$S" || "$PWD" == *" "* ]]; then
    echo "Use a checkout without whitespace or redirected build directories." >&2
    exit 1
fi
mkdir -p "$S" "$W/logs"
export TMPDIR="$W/logs"
fetch() {
    local path="$S/$1" url="$2" digest="$3"
    if [[ ! -e "$path" ]]; then
        curl -fsSL --retry 3 "$url" -o "$path"
    fi
    printf '%s  %s\n' "$digest" "$path" | sha256sum -c -
}
fetch dosbox.tar.gz https://deb.debian.org/debian/pool/main/d/dosbox/dosbox_0.74-3.orig.tar.gz \
    c0d13dd7ed2ed363b68de615475781e891cd582e8162b5c3669137502222260a
fetch sdl.deb https://archive.ubuntu.com/ubuntu/pool/universe/s/sdl12-compat/libsdl1.2-dev_1.2.68-2_amd64.deb \
    42f2799c0f5ac96f314797fdcfe90765849a6ad5389bde5b71d4be74ed448a7d
if [[ -e "$src" ]]; then
    if [[ ! -x "$src/src/dosbox" ]] || ! cmp -s tools/guest_coverage/trace.inc "$src/src/cpu/fd_guest.inc"; then
        echo "Existing build is incomplete or has a different observer. Preserve it separately before rebuilding." >&2
        exit 1
    fi
    sha256sum "$src/src/dosbox"
    exit 0
fi
tar xzf "$S/dosbox.tar.gz" -C "$S"
dpkg-deb -x "$S/sdl.deb" "$S/sdl"
cat > "$S/sdl-config" <<'EOF'
#!/bin/sh
case "$1" in
  --version) echo 1.2.68;;
  --cflags) echo "-I$W/sources/sdl/usr/include/SDL -D_GNU_SOURCE=1 -D_REENTRANT";;
  --libs) echo "-l:libSDL-1.2.so.0";;
esac
EOF
chmod +x "$S/sdl-config"
python3 -B tools/guest_coverage/instrument.py "$src"
cd "$src"
SDL_CONFIG="$S/sdl-config" CXXFLAGS="-O3 -std=gnu++11 -include cstdint -include limits -Wno-register" \
    CFLAGS="-O2" bash configure --disable-dynamic-core --disable-opengl --disable-alsa-midi \
    --disable-sdltest --disable-dependency-tracking > "$W/logs/configure.log" 2>&1
make -j"$(nproc)" > "$W/logs/make.log" 2>&1
sha256sum src/dosbox
