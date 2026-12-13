#!/bin/sh
set -eu

# Install only the verified uv executable from the matching PyPI wheel.
install_uv() (
    umask 077
    case "$platform" in
        Linux-x86_64)
            wheel=0c/31/f774e18ea9282f63fb3a4f83db8b818b860fb10efda1d295e4547e993bf8/uv-$version-py3-none-manylinux_2_17_x86_64.manylinux2014_x86_64.whl
            sha=5312891392eb5b72eaca9b880e85fe3e706a2b11342e59f7a5cf0304d14d5cc5 ;;
        Linux-aarch64)
            wheel=6a/94/0b1156a245e6ce20d68fa401c34a18d304d7dd0be0569345e62459e34821/uv-$version-py3-none-manylinux_2_17_aarch64.manylinux2014_aarch64.musllinux_1_1_aarch64.whl
            sha=891aff3e186cd5844102750372304e9ca20edffc50cb39a14cd047ea3416de75 ;;
        Darwin-x86_64)
            wheel=7b/e9/de1916ac6602c226838aa1eee1033ce68138427399c63f9b47a5a1fa3dba/uv-$version-py3-none-macosx_10_12_x86_64.whl
            sha=ac7f135750b7419283029edb93453b4d41c7d7ff90f9b3860a6e474ddf98f016 ;;
        Darwin-arm64)
            wheel=2a/33/ef14dc7c9c4cfaf0c3a4aed5a298b76b5dea94c75b233f7620c49c9b2e09/uv-$version-py3-none-macosx_11_0_arm64.whl
            sha=f86e5f02883c2e7a21bf522f4aa520c20d4f779d9a3368fbd6cdfe4a8f9549b5 ;;
        *) echo "Install uv manually for $platform." >&2; exit 1 ;;
    esac
    mkdir -p "$cache"
    tmp=$(mktemp -d "$cache/install.XXXXXXXX")
    trap 'rm -f "$tmp/uv.whl" "$tmp/uv"; rmdir "$tmp" 2>/dev/null || true' EXIT INT TERM
    echo "Downloading uv $version for $platform..." >&2
    curl -fsSL --proto '=https' --retry 3 "https://files.pythonhosted.org/packages/$wheel" -o "$tmp/uv.whl"
    if command -v sha256sum >/dev/null 2>&1; then
        actual=$(sha256sum < "$tmp/uv.whl")
    else
        actual=$(shasum -a 256 < "$tmp/uv.whl")
    fi
    [ "${actual%% *}" = "$sha" ] || { echo "uv SHA-256 mismatch" >&2; exit 1; }
    unzip -p "$tmp/uv.whl" "uv-$version.data/scripts/uv" > "$tmp/uv"
    chmod 700 "$tmp/uv"
    mv -f "$tmp/uv" "$uv"
)

root=$(CDPATH= cd -P "$(dirname "$0")" && pwd)
if ! uv=$(command -v uv); then
    version=0.12.13
    platform=$(uname -s)-$(uname -m)
    cache=${XDG_CACHE_HOME:-"$HOME/.cache"}/fdpssdl/uv/$version/$platform
    uv=$cache/uv
    [ -x "$uv" ] || install_uv
fi

# Use the system encoder if possible. Keep the optional FFmpeg wheel out of the release.
help_requested=0
requested_encoder=
expect_encoder=0
for arg in "$@"; do
    if [ "$expect_encoder" -eq 1 ]; then
        requested_encoder=$arg
        expect_encoder=0
        continue
    fi
    case "$arg" in
        --) break ;;
        -h|--help) help_requested=1 ;;
        --encoder) expect_encoder=1 ;;
        --encoder=*) requested_encoder=${arg#--encoder=} ;;
    esac
done
if [ "$help_requested" -eq 1 ] || [ "$requested_encoder" = "oggenc" ]; then
    set -- python -I "$root/dump_cd_audio.py" "$@"
elif ffmpeg -hide_banner -encoders 2>/dev/null | grep -qw libvorbis; then
    set -- python -I "$root/dump_cd_audio.py" "$@"
elif [ -z "$requested_encoder" ] && command -v oggenc >/dev/null 2>&1; then
    set -- python -I "$root/dump_cd_audio.py" --encoder oggenc "$@"
else
    set -- --with-requirements "$root/ffmpeg.txt" python -I "$root/dump_cd_audio.py" "$@"
fi
exec "$uv" run --no-config --no-project --managed-python --python 3.12 --no-build "$@"
