#!/bin/bash
# 从当前 Git 提交和发行流程指定的 SDL 提交准备离线构建，不安装应用。
set -euo pipefail
if [[ $# -lt 1 || $# -gt 2 ]]; then
    echo "Usage: bash tools/fdps/check_apple.sh SDL_GIT_DIR [--prepare-only|macos|iphonesimulator]" >&2
    exit 2
fi
sdl=$(cd "$1" && pwd -P)
cd "$(dirname "$0")/../.."
case "${2:-}" in
    --prepare-only|macos|iphonesimulator|"") ;;
    *) echo "Expected --prepare-only, macos or iphonesimulator" >&2; exit 2 ;;
esac
commit=$(git rev-parse --verify HEAD)
revision=$(git show "$commit:.github/workflows/desktop-release.yml" | awk '$1=="SDL_COMMIT:" {print $2}')
[[ "$revision" =~ ^[0-9a-f]{40}$ && "$(git -C "$sdl" rev-parse --verify "$revision^{commit}")" == "$revision" ]]
mkdir -p build/test-artifacts
out=$(mktemp -d "$PWD/build/test-artifacts/fdps-apple-XXXXXX")
echo "Results: $out"
python3 -B tools/record_windows_release.py snapshot --target fdpssdl --source-root "$PWD" --output "$out/inputs.json"
# 只提取构建需要的源码，排除本地配置、玩家文件和测试输出。
paths=(tools/rebuild_release.sh src/platform/posix/{files.c,sync.c,sync.h,user_directory.h}
       src/platform/ios/{Info.plist.in,folder.m} src/platform/mobile/{display.h,imports.c,imports.h})
python3 - "$out/inputs.json" > "$out/paths.txt" <<'PY'
import json, sys
for row in json.load(open(sys.argv[1], encoding="utf-8"))["source_files"]:
    print(row["path"])
PY
while IFS= read -r path; do paths+=("$path"); done < "$out/paths.txt"
mkdir -p "$out/source/vendor/SDL"
git archive "$commit" -- "${paths[@]}" | tar -xf - -C "$out/source"
git -C "$sdl" archive "$revision" -- . ':!test' ':!src/test' ':!examples' | tar -xf - -C "$out/source/vendor/SDL"
printf 'fdpssdl %s\nSDL %s\n' "$commit" "$revision" | tee "$out/source/SOURCE-REVISIONS.txt"
cd "$out/source"
version=$(awk -F'[ )]' '/^set\(FDPSSDL_VERSION / {print $2}' CMake/FDPS.cmake)
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]]
if command -v shasum >/dev/null 2>&1; then
    shasum -a 256 "${paths[@]}" > "$out/SHA256SUMS"
else
    sha256sum "${paths[@]}" > "$out/SHA256SUMS"
fi
echo "Prepared fdpssdl $version with ${#paths[@]} project files."
if [[ "${2:-}" == --prepare-only ]]; then exit 0; fi
[[ "$(uname -s)" == Darwin ]] || { echo "Apple builds require macOS." >&2; exit 1; }
xcodebuild -version
check_bundle() {
    local plist="$1"
    [[ "$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIdentifier' "$plist")" == org.fdpssdl.game ]]
    [[ "$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$plist")" == "$version" ]]
}

build_macos() {
    local name="fdpssdl-v$version-macos-universal"
    bash tools/rebuild_release.sh macos fdpssdl
    mkdir -p "$name/src/third_party/miniz" "$name/src/third_party/stb"
    cp LICENSE THIRD_PARTY_NOTICES-fdps.md CHANGELOG-fdps.md "$name/"
    cp src/third_party/LICENSE.* "$name/src/third_party/"
    cp src/third_party/miniz/LICENSE "$name/src/third_party/miniz/"
    cp src/third_party/stb/LICENSE.stb "$name/src/third_party/stb/"
    ditto build/macos/fdpssdl.app "$name/fdpssdl.app"
    codesign --force --sign - "$name/fdpssdl.app"
    ditto -c -k --norsrc --keepParent "$name" "$out/$name.zip"
    ditto -x -k "$out/$name.zip" "$out/verify"
    local app="$out/verify/$name/fdpssdl.app"
    local exe="$app/Contents/MacOS/fdpssdl"
    codesign --verify --strict "$app"
    check_bundle "$app/Contents/Info.plist"
    # 部分 Xcode 版本会把第二个架构名当作另一个输入文件。
    lipo "$exe" -verify_arch x86_64
    lipo "$exe" -verify_arch arm64
    [[ "$("$exe" --no-config --version)" == "fdpssdl $version" ]]
    (cd "$out" && shasum -a 256 "$name.zip" > "$name.zip.sha256")
    echo "macOS package verified: $app"
}

build_simulator() {
    local prefix="$PWD/build/sdk-iphonesimulator" sdl_build=build/sdl-iphonesimulator
    local common=(-G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphonesimulator
                  -DCMAKE_OSX_DEPLOYMENT_TARGET=15.0)
    local config app
    xcrun --sdk iphonesimulator --show-sdk-path
    cmake -S vendor/SDL -B "$sdl_build" "${common[@]}" \
        -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DSDL_TEST_LIBRARY=OFF \
        -DSDL_EXAMPLES=OFF -DSDL_INSTALL=ON "-DCMAKE_INSTALL_PREFIX=$prefix"
    cmake --build "$sdl_build" --config Release --parallel
    cmake --install "$sdl_build" --config Release
    config=$(find "$prefix" -name SDL3Config.cmake -print)
    [[ -f "$config" ]]
    cmake -S . -B build/iphonesimulator "${common[@]}" -DFD_BUILD_FD2=OFF -DFD_BUILD_FDPS=ON \
        -DBUILD_TESTING=OFF -DFETCHCONTENT_FULLY_DISCONNECTED=ON -DFD2SDL_USE_SYSTEM_SDL3=ON \
        "-DSDL3_DIR=$(dirname "$config")"
    cmake --build build/iphonesimulator --target fdpssdl --config Release --parallel
    app=build/iphonesimulator/Release-iphonesimulator/fdpssdl.app
    check_bundle "$app/Info.plist"
    [[ -x "$app/fdpssdl" ]]
    lipo -archs "$app/fdpssdl"
    xcrun simctl list devices available
    echo "Simulator package built: $PWD/$app"
}

failed=0
for target in ${2:-macos iphonesimulator}; do
    set +e
    (
        set -e
        case "$target" in
            macos) build_macos ;;
            iphonesimulator) build_simulator ;;
        esac
    ) 2>&1 | tee "$out/$target.log"
    rc=$?
    set -e
    printf '%s %s\n' "$target" "$rc" >> "$out/exit-codes.txt"
    if [[ $rc != 0 ]]; then failed=1; fi
done
echo "Build results: $out. Check input, media and save recovery in each app separately."
exit "$failed"
