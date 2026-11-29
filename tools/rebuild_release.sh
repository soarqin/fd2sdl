#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

platform=${1:-}
configure=(cmake)
target_flags=()
app_flags=()
case "$platform" in
    linux) app_flags+=(-DFD2SDL_STATIC_RUNTIME=ON) ;;
    macos) target_flags+=('-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64' -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0) ;;
    web)
        configure=(emcmake cmake)
        app_flags+=("-DFETCHCONTENT_SOURCE_DIR_FD2_ZIPJS=$PWD/vendor/zip.js")
        ;;
    *) echo "Usage: bash tools/rebuild_release.sh {linux|macos|web}" >&2; exit 2 ;;
esac

sdk="$PWD/build/sdk-$platform"
sdl_build="build/sdl-$platform"
flags=(-G Ninja -DCMAKE_BUILD_TYPE=Release "${target_flags[@]}")
"${configure[@]}" -S vendor/SDL -B "$sdl_build" "${flags[@]}" \
    -DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DSDL_TEST_LIBRARY=OFF -DSDL_EXAMPLES=OFF \
    -DSDL_INSTALL=ON "-DCMAKE_INSTALL_PREFIX=$sdk"
cmake --build "$sdl_build" --parallel
cmake --install "$sdl_build"
sdl_config=$(find "$sdk" -name SDL3Config.cmake -print)
if [[ ! -f "$sdl_config" ]]; then
    echo "Expected one installed SDL3 CMake package under $sdk" >&2
    exit 1
fi

"${configure[@]}" -S . -B "build/$platform" "${flags[@]}" "${app_flags[@]}" \
    -DBUILD_TESTING=OFF -DFD2SDL_USE_SYSTEM_SDL3=ON -DFETCHCONTENT_FULLY_DISCONNECTED=ON \
    "-DSDL3_DIR=$(dirname "$sdl_config")"
cmake --build "build/$platform" --target fd2sdl --parallel
