#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."

platform=${1:-}
if [[ -n "${2:-}" ]]; then
    game=$2
elif [[ ! -f CMake/FD2.cmake && -f CMake/FDPS.cmake ]]; then
    game=fdpssdl
else
    game=fd2sdl
fi
configure=(cmake)
flags=(-G Ninja -DCMAKE_BUILD_TYPE=Release)
sdl_flags=(-DSDL_SHARED=OFF -DSDL_STATIC=ON -DSDL_TESTS=OFF -DSDL_TEST_LIBRARY=OFF -DSDL_EXAMPLES=OFF)
app_flags=(-DBUILD_TESTING=OFF -DFD2SDL_USE_SYSTEM_SDL3=ON -DFETCHCONTENT_FULLY_DISCONNECTED=ON)
case "$game" in
    fd2sdl)
        [[ -f CMake/FD2.cmake ]] || { echo "This source package does not contain fd2sdl (missing CMake/FD2.cmake)" >&2; exit 1; }
        app_flags+=(-DFD_BUILD_FD2=ON -DFD_BUILD_FDPS=OFF)
        ;;
    fdpssdl)
        [[ -f CMake/FDPS.cmake ]] || { echo "This source package does not contain fdpssdl (missing CMake/FDPS.cmake)" >&2; exit 1; }
        app_flags+=(-DFD_BUILD_FD2=OFF -DFD_BUILD_FDPS=ON)
        ;;
    *) echo "Unknown game: $game" >&2; exit 2 ;;
esac
case "$platform" in
    linux)
        sdl_flags+=(-DSDL_X11_XTEST=OFF)
        app_flags+=(-DFD2SDL_STATIC_RUNTIME=ON)
        ;;
    macos) flags+=('-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64' -DCMAKE_OSX_DEPLOYMENT_TARGET=11.0) ;;
    web)
        configure=(emcmake cmake)
        app_flags+=("-DFETCHCONTENT_SOURCE_DIR_FD2_ZIPJS=$PWD/vendor/zip.js")
        ;;
    *) echo "Usage: bash tools/rebuild_release.sh {linux|macos|web} [fd2sdl|fdpssdl]" >&2; exit 2 ;;
esac

sdk="$PWD/build/sdk-$platform"
sdl_build="build/sdl-$platform"
"${configure[@]}" -S vendor/SDL -B "$sdl_build" "${flags[@]}" "${sdl_flags[@]}" \
    -DSDL_INSTALL=ON "-DCMAKE_INSTALL_PREFIX=$sdk"
cmake --build "$sdl_build" --parallel
cmake --install "$sdl_build"
sdl_config=$(find "$sdk" -name SDL3Config.cmake -print)
if [[ ! -f "$sdl_config" ]]; then
    echo "Expected one installed SDL3 CMake package under $sdk" >&2
    exit 1
fi

"${configure[@]}" -S . -B "build/$platform" "${flags[@]}" "${app_flags[@]}" \
    "-DSDL3_DIR=$(dirname "$sdl_config")"
cmake --build "build/$platform" --target "$game" --parallel
