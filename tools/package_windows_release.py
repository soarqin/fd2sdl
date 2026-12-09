"""Windows Release本地白名单包；只复制已绑定输入，不构建、安装或运行程序。

源码/SDK清单由同一函数生成并在复制前后复核。实际SDL target与DLL依赖须来自
CMake Release记录；本工具不从文件名猜静态链接，也不复制Windows系统DLL。
"""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import re
import struct


SCHEMA = "fd2-windows-release-inputs-v1"
RELEASE_TARGETS = ("fd2sdl", "fdpssdl")
CODE_EXTENSIONS = {".c", ".cpp", ".h", ".hpp", ".inl", ".inc", ".ipp", ".tcc", ".cmake", ".in"}
COMMON_SOURCE = {"LICENSE", "README.md", "CMakeLists.txt", "CMake/StaticData.cmake", "src/version.h.in",
                   "src/common/game_profile.c", "src/common/game_profile.h", "src/common/static_flow.h",
                   "src/common/clock/bios_clock.c", "src/common/clock/bios_clock.h",
                   "src/common/clock/ail_timer.c", "src/common/clock/ail_timer.h",
                   "src/common/video/glsl.c", "src/common/video/glsl.h",
                   "src/common/video/palette.c", "src/common/video/palette.h",
                   "src/common/video/vga_core.c", "src/common/video/vga_core.h",
                   "src/common/video/afm.c", "src/common/video/afm.h",
                   "src/common/video/indexed_rle.c", "src/common/video/indexed_rle.h",
                   "src/common/font/glyph16.c", "src/common/font/glyph16.h",
                   "src/common/save/save_crypto.c", "src/common/save/save_crypto.h",
                   "src/common/fs/game_zip.c", "src/common/fs/game_zip.h",
                   "src/common/fs/host_files.c", "src/common/fs/host_files.h", "src/common/fs/asset_io.h",
                   "src/common/settings/ini.c", "src/common/settings/ini.h",
                   "src/common/settings/settings_core.c", "src/common/settings/settings_core.h",
                   "src/common/settings/settings_text.c", "src/common/settings/settings_text.h",
                   "src/common/settings/options.h",
                   "src/common/input/events.c", "src/common/input/events.h",
                   "src/common/input/bindings.c", "src/common/input/bindings.h",
                   "src/common/audio/audio.c", "src/common/audio/audio.h", "src/common/audio/audio_internal.h",
                   "src/common/audio/audio_pcm_capture.c", "src/common/audio/audio_pcm_capture.h",
                   "src/common/audio/output.c", "src/common/audio/output.h",
                   "src/launcher/setup_font.c", "src/launcher/setup_font.h",
                   "src/launcher/setup.c", "src/launcher/setup.h",
                   "src/launcher/folder.c", "src/launcher/folder.h", "src/launcher/desktop_folder.c",
                   "src/platform/host.h", "src/platform/windows/files.c",
                   "CMake/BuildOptions.cmake", "CMake/Common.cmake", "CMake/WindowsRelease.cmake",
                   "CMake/SDL3.cmake", "CMake/Setup.cmake", "src/third_party/LICENSE.unifont",
                   "src/third_party/miniz/miniz.c", "src/third_party/miniz/miniz.h", "src/third_party/miniz/LICENSE",
                   "src/third_party/setup-glyphs.hex", "tools/static_data/setup_font.py"}
REQUIRED_SOURCE = COMMON_SOURCE | {"CHANGELOG.md", "src/fd2/main.c", "src/fd2/launcher.c", "src/fd2/launcher.h",
                   "src/fd2/profile.c", "src/fd2/profile.h",
                   "src/fd2/input.c", "src/fd2/input.h", "src/fd2/bindings.c", "src/fd2/bindings.h",
                   "src/fd2/audio.c", "src/fd2/audio.h", "src/fd2/audio_pcm_capture.h",
                   "src/platform/app.h", "src/platform/windows/main.c", "src/platform/windows/interrupt.c",
                   "CMake/FD2.cmake",
                   "data/static/fd2/manifest.json", "tools/static_data/generate.py", "tools/static_data/table_schema.py",
                   "src/third_party/nukedopl3.c", "src/third_party/nukedopl3.h",
                   "src/third_party/LICENSE.nukedopl3"}
FDPS_NOTICES = "THIRD_PARTY_NOTICES-fdps.md"
FDPS_REQUIRED_SOURCE = COMMON_SOURCE | {
    FDPS_NOTICES, "CHANGELOG-fdps.md", "CMake/FDPS.cmake", "CMake/FDPSMedia.cmake", "CMake/CDDA.cmake",
    "src/fdps/launcher.c", "src/fdps/launcher.h", "src/fdps/main.c", "src/fdps/session.c", "src/fdps/session.h",
    "src/fdps/input.c", "src/fdps/input.h", "src/fdps/setup.c", "src/fdps/setup.h",
    "src/common/audio/cdda_vorbis.c", "src/common/audio/cdda_vorbis.h",
    "src/third_party/stb/stb_vorbis.c", "src/third_party/stb/LICENSE.stb",
    "src/third_party/LICENSE.SDL3", "src/third_party/LICENSE.SDL3-HIDAPI",
    "src/third_party/LICENSE.SDL3-HIDAPI-original", "src/third_party/LICENSE.SDL3-yuv2rgb",
    "src/third_party/LICENSE.SDL3-libm", "src/third_party/LICENSE.SDL3-Khronos",
    "src/third_party/LICENSE.SDL3-OpenVR", "src/third_party/LICENSE.Apache-2.0",
    "tools/static_data/generate.py", "tools/static_data/table_schema.py", "tools/static_data/fdps_layouts.py",
    "data/static/fdps/manifest.json",
    "data/static/fdps/tables/attack_terrain.json",
    "data/static/fdps/tables/fdps_battle.json",
    "data/static/fdps/tables/fdps_cel.json",
    "data/static/fdps/tables/fdps_growth.json",
    "data/static/fdps/tables/fdps_interface.json",
    "data/static/fdps/tables/fdps_media.json",
    "data/static/fdps/tables/fdps_motion.json",
    "data/static/fdps/tables/fdps_opening.json",
    "data/static/fdps/tables/fdps_numbers.json",
    "data/static/fdps/tables/fdps_scene.json",
    "data/static/fdps/tables/fdps_turn_events.json",
    "data/static/fdps/tables/fdps_village.json",
    "data/static/fdps/tables/fdps_village_scene.json",
    "data/static/fdps/flows/campaign.json",
    "data/static/fdps/flows/field_turn.json",
}
# 仅发布说明：main启动/音乐路径与battle_animation的BG/TAI读取，不作第二套runtime校验。
DOCUMENTED_RESOURCE_FILES = ("ANI.DAT", "BG.DAT", "DATO.DAT", "FDFIELD.DAT", "FDICON.B24",
                             "FDMUS.DAT", "FDOTHER.DAT", "FDSHAP.DAT", "FDTXT.DAT", "FIGANI.DAT",
                             "SAMPLE.AD", "TAI.DAT")


def release_target(record: dict) -> str:
    target = record.get("app_target", "fd2sdl")
    if target not in RELEASE_TARGETS:
        raise ValueError("unknown Windows release target")
    return target


def sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _link(path: Path) -> bool:
    return path.is_symlink() or (hasattr(path, "is_junction") and path.is_junction())


def _relative(value: str) -> str:
    path = PurePosixPath(value)
    if not value or any(c in value for c in '\\:"`$\r\n\0') or path.is_absolute() or any(
            part in {"", ".", ".."} for part in value.split("/")):
        raise ValueError(f"unsafe relative path: {value}")
    return path.as_posix()


def _read(path: Path, expected: str | None = None) -> bytes:
    if _link(path) or not path.is_file():
        raise ValueError(f"ordinary input file required: {path}")
    before = path.stat()
    data = path.read_bytes()
    after = path.stat()
    if (before.st_size, before.st_mtime_ns) != (after.st_size, after.st_mtime_ns):
        raise ValueError(f"input changed while reading: {path}")
    if expected is not None and sha256(data) != expected:
        raise ValueError(f"input SHA256 mismatch: {path}")
    return data


def _tree(root: Path):
    for directory, dirs, files in os.walk(root, followlinks=False):
        parent = Path(directory)
        for name in dirs:
            if _link(parent / name):
                raise ValueError(f"linked directory is not a source/SDK input: {parent / name}")
        for name in files:
            yield parent / name


def _source_allowed(relative: str, target: str) -> bool:
    parts = PurePosixPath(relative).parts
    name = parts[-1]
    if target == "fdpssdl":
        return relative in FDPS_REQUIRED_SOURCE or relative == ".gitattributes" or (
            parts[:2] == ("src", "fdps") and Path(name).suffix.lower() in CODE_EXTENSIONS)
    if parts[:3] == ("src", "third_party", "stb") or relative in {
            "src/common/audio/cdda_vorbis.c", "src/common/audio/cdda_vorbis.h"}:
        return False
    if parts[:2] == ("tools", "static_data"):
        return relative in REQUIRED_SOURCE
    if parts[:3] == ("data", "static", "fd2"):
        return relative == "data/static/fd2/manifest.json" or (
            len(parts) == 5 and parts[3] in {"tables", "flows", "stages"} and
            Path(name).suffix.lower() == ".json")
    if len(parts) == 1:
        return name in {"CMakeLists.txt", "LICENSE", "README.md", ".gitattributes",
                        "THIRD_PARTY_NOTICES", "THIRD_PARTY_NOTICES.md"}
    if parts[0] == "CMake":
        return relative in REQUIRED_SOURCE
    if parts[0] != "src":
        return False
    if len(parts) == 2:
        return relative == "src/version.h.in"
    if parts[1] not in {"common", "fd2", "launcher", "third_party"} and not (
            parts[1] == "platform" and (len(parts) == 3 or parts[2] == "windows")):
        return False
    return relative == "src/third_party/setup-glyphs.hex" or Path(name).suffix.lower() in CODE_EXTENSIONS or (
        "third_party" in parts and (name.startswith(("LICENSE", "COPYING", "NOTICE")) or name == "README.md"))


def _sdk_allowed(relative: str) -> bool:
    parts = PurePosixPath(relative).parts
    name = parts[-1]
    suffix = Path(name).suffix.lower()
    if parts[0] == "include":
        return suffix == ".h"
    if suffix == ".cmake":
        return parts[0] in {"lib", "cmake", "share"}
    if suffix in {".lib", ".dll"}:
        return parts[0] in {"lib", "bin"} and name.lower().startswith("sdl3")
    return (name.startswith(("LICENSE", "COPYING", "NOTICE")) or
            (parts[0] in {"licenses", "share"} and suffix in {".txt", ".md"}))


def _inventory(root: Path, paths) -> list[dict]:
    return [{"path": path.relative_to(root).as_posix(), "sha256": sha256(_read(path))}
            for path in sorted(paths)]


def source_inventory(root: Path | str, target: str = "fd2sdl") -> list[dict]:
    """完整App构建材料；测试/原版/反编译产物不属于BUILD_TESTING=OFF所需源码。"""
    if target not in RELEASE_TARGETS:
        raise ValueError("unknown Windows release target")
    fdps = target == "fdpssdl"
    notices = {FDPS_NOTICES} if fdps else {"THIRD_PARTY_NOTICES", "THIRD_PARTY_NOTICES.md"}
    required = FDPS_REQUIRED_SOURCE if fdps else REQUIRED_SOURCE
    root = Path(root).resolve(strict=True)
    changelog = "CHANGELOG-fdps.md" if fdps else "CHANGELOG.md"
    paths = [root / name for name in ("CMakeLists.txt", "LICENSE", "README.md", ".gitattributes", changelog, *notices)
             if (root / name).is_file()]
    src = root / "src"
    platform = src / "platform"
    if any(_link(path) for path in (src, platform, root / "data", root / "data/static")):
        raise ValueError("source directory must not be linked")
    paths += [path for path in src.iterdir()
              if path.is_file() and _source_allowed(path.relative_to(root).as_posix(), target)]
    if platform.is_dir():
        paths += [path for path in platform.iterdir()
                  if path.is_file() and _source_allowed(path.relative_to(root).as_posix(), target)]
    app_source = "src/fdps" if fdps else "src/fd2"
    for subtree in ("CMake", "src/third_party", "src/common", "src/launcher", "src/platform/windows",
                    "tools/static_data", "data/static/fdps" if fdps else "data/static/fd2", app_source):
        path = root / subtree
        if path.is_dir():
            if _link(path):
                raise ValueError("static source subtree must not be linked")
            paths += [entry for entry in _tree(path) if _source_allowed(entry.relative_to(root).as_posix(), target)]
    entries = _inventory(root, paths)
    names = {entry["path"] for entry in entries}
    if not required <= names or len(names & notices) != 1:
        raise ValueError("complete App source, MIT LICENSE and one THIRD_PARTY_NOTICES file are required")
    if "MIT License" not in _read(root / "LICENSE").decode("utf-8-sig"):
        raise ValueError("project LICENSE must be the selected MIT license")
    return entries


def sdk_inventory(root: Path | str) -> list[dict]:
    root = Path(root).resolve(strict=True)
    entries = _inventory(root, [path for path in _tree(root) if _sdk_allowed(path.relative_to(root).as_posix())])
    names = {entry["path"] for entry in entries}
    if "include/SDL3/SDL.h" not in names or not any(Path(name).name == "SDL3Config.cmake" for name in names):
        raise ValueError("installed SDL headers and CMake package are required")
    return entries


def _check_inventory(actual: list[dict], expected, label: str):
    if not isinstance(expected, list):
        raise ValueError(f"{label} inventory required")
    selected = []
    seen = set()
    for entry in expected:
        relative = _relative(entry["path"])
        if relative.casefold() in seen or not re.fullmatch("[0-9a-f]{64}", entry["sha256"]):
            raise ValueError(f"duplicate/invalid {label} entry")
        seen.add(relative.casefold())
        selected.append({"path": relative, "sha256": entry["sha256"]})
    if sorted(actual, key=lambda row: row["path"]) != sorted(selected, key=lambda row: row["path"]):
        raise ValueError(f"{label} whitelist/hash changed; freeze inputs again")


def _external(entry: dict) -> tuple[Path, bytes]:
    path = Path(entry["path"])
    if not path.is_absolute():
        raise ValueError("binary input must have an absolute path")
    return path.resolve(strict=True), _read(path, entry["sha256"])


def _pe_x64(data: bytes):
    if len(data) < 64 or data[:2] != b"MZ":
        raise ValueError("Windows x64 PE executable required")
    offset = struct.unpack_from("<I", data, 60)[0]
    if offset + 26 > len(data) or data[offset:offset + 4] != b"PE\0\0" or (
            struct.unpack_from("<H", data, offset + 4)[0] != 0x8664 or
            struct.unpack_from("<H", data, offset + 24)[0] != 0x20B):
        raise ValueError("Windows x64 PE executable required")


def _inside(path: Path, root: Path) -> bool:
    return path == root or root in path.parents


def _rebuild(config_dir: str, generator: str, target: str) -> bytes:
    if not re.fullmatch(r"Visual Studio [0-9]+ [0-9]{4}", generator):
        raise ValueError("this Windows kit requires the recorded Visual Studio generator")
    if target == "fdpssdl":
        comment = "# 使用随包的 SDL SDK 重新构建 fdpssdl。\n"
        flags = "-DFD_BUILD_FD2=OFF -DFD_BUILD_FDPS=ON"
    else:
        comment = "# 修改 source/src/third_party/nukedopl3.c/.h 后可用同一SDK重新构建。\n"
        flags = "-DFD_BUILD_FD2=ON -DFD_BUILD_FDPS=OFF"
    return (comment +
            "$ErrorActionPreference = 'Stop'\n"
            "$kit = $PSScriptRoot\n"
            "& cmake -S \"$kit/source\" -B \"$kit/rebuild\" -G '" + generator + "' -A x64 "
            "-DBUILD_TESTING=OFF -DFD2SDL_USE_SYSTEM_SDL3=ON -DFETCHCONTENT_FULLY_DISCONNECTED=ON " + flags + " "
            '"-DSDL3_DIR=$kit/sdk/sdl/' + config_dir + '"\n'
            "if ($LASTEXITCODE) { exit $LASTEXITCODE }\n"
            f"& cmake --build \"$kit/rebuild\" --config Release --target {target} --parallel 4 -- /nodeReuse:false\n"
            "exit $LASTEXITCODE\n").encode("utf-8-sig")


def _root_notices(data: bytes) -> bytes:
    # source中的通知保持原字节；这里只改包根通知中这类相对Markdown链接。
    text = data.decode("utf-8")
    return re.sub(r"(\]\(\s*<?)(?:\./)?src/third_party/", r"\1source/src/third_party/", text).encode("utf-8")


def _player_readme(target: str) -> bytes:
    if target == "fdpssdl":
        return ("# FDPS-SDL Windows 启动与重建\n\n"
                "运行需要 Windows x64 和 [Microsoft Visual C++ x64 运行库](https://aka.ms/vc14/vc_redist.x64.exe)。\n\n"
                "用 `./play.cmd --setup` 选择安装目录、CD1 和 CD2。默认在安装目录下查找 `cd1` 和 `cd2`。"
                "两张光盘各有独立的 `PACK.VFS`，音轨从各自的 `audio/` 读取。用 `./play.cmd` 启动游戏。"
                "默认存档是包根的 `FDE.SAV`，也可在 `fdpssdl.cfg` 的 `[paths]` 中设置 `save_path`。"
                "游戏资源由玩家自备。从标题选择「新游戏」即可开始序章，无需起始存档。\n\n"
                "安装清单记录的 Visual Studio C/C++ 工具链、Windows SDK、CMake 和 Python 3.9+ 后，"
                "执行 `./rebuild.ps1`。脚本使用 `source/` 和 `sdk/sdl/`，关闭测试与依赖下载。"
                "第三方许可见 [第三方声明](THIRD_PARTY_NOTICES.md)。\n").encode("utf-8")
    resources = "\n".join(f"- `{name}`" for name in DOCUMENTED_RESOURCE_FILES)
    return ("# Windows 版启动与重建\n\n"
            "## 启动\n\n"
            "运行需要 Windows x64 和 [Microsoft Visual C++ x64 运行库](https://aka.ms/vc14/vc_redist.x64.exe)。\n\n"
            "把合法取得的原版资源放到与 `play.cmd` 同一层，然后双击 `play.cmd`，或从 PowerShell 运行 `./play.cmd`。"
            "启动脚本以解压后的包根目录为工作目录，也支持在包根目录下的 `original_game/` 中存放资源。\n\n"
            "首次启动会显示设置窗口。在「路径」页可填写游戏数据路径，或点「选择游戏数据 ZIP」。"
            "ZIP 内的必需文件须位于根目录或同一子目录，包内存档会被忽略。"
            "用 `./play.cmd --setup` 重开设置，或用 `./play.cmd --no-config` 按默认值直接运行。"
            "默认存档写入包根的 `FD2.SAV`。验证旧档请使用副本。\n\n"
            "游戏需要以下 12 个资源文件。\n\n" + resources +
            "\n\n本包不包含这些资源、SAV、截图、录音或dump。\n\n"
            "## 重建与许可\n\n自有代码使用MIT；第三方许可见THIRD_PARTY_NOTICES.md及source/src/third_party。"
            "完整应用源码位于 `source/`，匹配的 SDL SDK 位于 `sdk/sdl/`。"
            "请安装清单记录的 Visual Studio C/C++ 工具链、Windows SDK、CMake 和 Python 3.9+。"
            "使用 Visual Studio 2026 时，CMake 需要 4.2 或更新版本。"
            "可以修改 Nuked 源码后执行 `./rebuild.ps1`，构建使用随包提供的 SDK。\n\n"
            "随包源码只包含运行程序所需的构建材料。rebuild.ps1 已设置 BUILD_TESTING=OFF。\n\n"
            "包内清单记录文件摘要、构建输入及实际运行依赖。\n").encode("utf-8")


def package(source_root: Path, manifest_path: Path, output: Path) -> dict:
    root = source_root.resolve(strict=True)
    raw = _read(manifest_path)
    manifest = json.loads(raw)
    if manifest.get("schema") != SCHEMA or manifest.get("configuration") != "Release" or manifest.get("architecture") != "x64":
        raise ValueError("actual Windows x64 Release manifest required")
    target = release_target(manifest)
    sources = source_inventory(root, target)
    _check_inventory(sources, manifest.get("source_files"), "source")
    sdl = manifest["sdl"]
    if not sdl.get("target") or sdl.get("type") not in {"STATIC_LIBRARY", "SHARED_LIBRARY"}:
        raise ValueError("actual CMake SDL target/type required")
    sdk = Path(sdl["sdk_root"]).resolve(strict=True)
    sdk_files = sdk_inventory(sdk)
    _check_inventory(sdk_files, sdl.get("sdk_files"), "SDL SDK")
    config_files = [row["path"] for row in sdk_files if Path(row["path"]).name == "SDL3Config.cmake"]
    if len(config_files) != 1:
        raise ValueError("one relocatable SDL CMake package required")
    licenses = sdl.get("license_files", [])
    if not licenses or any(_relative(name) not in {row["path"] for row in sdk_files} for name in licenses):
        raise ValueError("actual SDL and bundled-component license files required")
    for key in ("target_file", "link_file"):
        _, data = _external(sdl[key])
        if sha256(data) not in {row["sha256"] for row in sdk_files}:
            raise ValueError("installed SDK differs from the SDL binary actually linked")
    # CMake 记录可能保留调用方所用的 Windows 短路径或目录别名。
    forbidden = [str(source_root.absolute()), str(root), sdl["sdk_root"], str(sdk)]
    forbidden += sdl.get("forbidden_prefixes", [])
    for row in sdk_files:
        if row["path"].endswith(".cmake"):
            text = _read(sdk / row["path"]).decode("utf-8-sig").replace("\\", "/").casefold()
            if any(prefix and prefix.replace("\\", "/").casefold() in text for prefix in forbidden):
                raise ValueError("build-tree/absolute SDL CMake reference; install a relocatable SDK")
    if manifest.get("unresolved_dependencies") or any(key not in manifest for key in (
            "runtime_dependencies", "system_dependencies", "unresolved_dependencies")):
        raise ValueError("complete actual runtime-dependency scan required")
    if not manifest.get("prerequisites"):
        raise ValueError("record Windows/VC++ runtime prerequisites")
    exe_path, exe = _external(manifest["executable"])
    if exe_path.name.casefold() != target + ".exe":
        raise ValueError("actual executable does not match Windows release target")
    _pe_x64(exe)
    payload = {f"bin/{target}.exe": exe}
    expected_dll = sdl["target_file"] if sdl["type"] == "SHARED_LIBRARY" else None
    dependencies = manifest["runtime_dependencies"]
    if len(dependencies) != (1 if expected_dll else 0) or (expected_dll and any(
            row["sha256"] != expected_dll["sha256"] or
            Path(row["path"]).name.casefold() != Path(expected_dll["path"]).name.casefold()
            for row in dependencies)):
        raise ValueError("this package supports only the actual typed SDL DLL; unknown non-system dependencies are refused")
    for row in dependencies:
        path, data = _external(row)
        if path.suffix.lower() != ".dll" or any(part.casefold() in {"system32", "syswow64", "winsxs"} for part in path.parts):
            raise ValueError("only resolved non-system DLLs belong in the runtime package")
        _pe_x64(data)
        name = "bin/" + path.name
        if name.casefold() in {key.casefold() for key in payload}:
            raise ValueError("duplicate runtime dependency basename")
        payload[name] = data
    if sdl["type"] == "SHARED_LIBRARY" and sdl["target_file"]["sha256"] not in {
            sha256(data) for name, data in payload.items() if name.lower().endswith(".dll")}:
        raise ValueError("actual shared SDL DLL is missing from runtime dependencies")
    for row in sources:
        payload["source/" + row["path"]] = _read(root / row["path"], row["sha256"])
    for row in sdk_files:
        payload["sdk/sdl/" + row["path"]] = _read(sdk / row["path"], row["sha256"])
    payload["LICENSE"] = _read(root / "LICENSE")
    notices = next(row for row in sources if Path(row["path"]).name.startswith("THIRD_PARTY_NOTICES"))
    payload["THIRD_PARTY_NOTICES.md"] = _root_notices(_read(root / notices["path"]))
    payload["rebuild.ps1"] = _rebuild(str(PurePosixPath(config_files[0]).parent),
                                      manifest["toolchain"]["generator"], target)
    payload["play.cmd"] = ("@echo off\r\nsetlocal\r\npushd \"%~dp0\"\r\n"
                           f"if errorlevel 1 exit /b 1\r\n\"bin\\{target}.exe\" %*\r\n"
                           "set \"fd2_exit=%errorlevel%\"\r\npopd\r\n"
                           "endlocal & exit /b %fd2_exit%\r\n").encode("ascii")
    payload["README-REBUILD.md"] = _player_readme(target)
    _check_inventory(source_inventory(root, target), sources, "source after read")
    _check_inventory(sdk_inventory(sdk), sdk_files, "SDK after read")
    if _read(manifest_path) != raw or _read(exe_path, manifest["executable"]["sha256"]) != exe:
        raise ValueError("release inputs changed")
    parent = output.parent.resolve(strict=True)
    destination = parent / output.name
    original = (root / "original_game").resolve()
    if destination.exists() or _inside(destination, original) or _inside(destination, sdk):
        raise ValueError("output must be new and outside actual original/SDK directories")
    destination.mkdir()
    for name, data in payload.items():
        path = destination / name
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open("xb") as stream:
            stream.write(data)
    result = {"schema": "fd2-windows-release-package-v1", "status": "local_package_created", "app_target": target,
              "input_manifest_sha256": sha256(raw), "project_license": "MIT (own code only)",
              "inputs": manifest, "files": [{"path": name, "sha256": sha256(data), "size": len(data)}
                                              for name, data in sorted(payload.items())],
              "game_resources_included": False, "offline_rebuild_verified_by_packager": False,
              "published": False}
    with (destination / "PACKAGE-MANIFEST.json").open("x", encoding="utf-8") as stream:
        json.dump(result, stream, ensure_ascii=False, indent=2)
        stream.write("\n")
    return result


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-root", type=Path, required=True)
    parser.add_argument("--inputs", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(argv)
    try:
        result = package(args.source_root, args.inputs, args.output)
    except (OSError, ValueError, KeyError, TypeError) as error:
        print(json.dumps({"ok": False, "error": str(error)}, ensure_ascii=False))
        return 1
    print(json.dumps({"ok": True, "status": result["status"], "files": len(result["files"]),
                      "offline_rebuild_verified_by_packager": False, "published": False}))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
