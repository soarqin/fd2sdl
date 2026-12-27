# 跨平台构建与命令约定

项目提供 Windows、Linux、macOS、Android、iOS 和 Web（WebAssembly）构建入口。除非另有说明，工作目录均为项目根目录。两款游戏的构建入口见[构建指南](../build.md)，测试入口见[工具速查](README.md)，成品下载与重建见[跨平台发布](portable-release.md)。

## 解释器与构建目录

| 项目 | Windows（PowerShell） | Linux（Bash） |
|---|---|---|
| Python 3 | `python`；先用 `python --version` 确认版本 | `python3` |
| CMake 构建目录 | `build/windows` | `build/linux` |
| 主程序 | Visual Studio Debug 为 `./build/windows/Debug/fd2sdl.exe`，Release 为 `./build/windows/Release/fd2sdl.exe` | `./build/linux/fd2sdl` |
| Windows Ninja 主程序 | 单配置生成器直接写入 `-B` 目录，例如 `./build/ucrt64/fd2sdl.exe` | 不适用 |
| CTest 配置参数 | Visual Studio 等多配置生成器需 `-C Debug`，与构建配置相同 | 单配置生成器不需要 `-C` |
| Python 虚拟环境激活 | `./.venv/Scripts/Activate.ps1` | `source .venv/bin/activate` |
| PATH 中的程序 | `Get-Command cmake, python` | `command -v cmake python3` |

Windows 的 `python3` 可能是 Microsoft Store 执行别名。本文档中的 Bash 示例使用 `python3`；在 PowerShell 中使用实际安装的 Python 3 对应命令 `python`。激活虚拟环境后，两平台也可统一使用 `python`。依赖安装使用同一解释器的 `-m pip`，避免把包装进另一套 Python。

CMake 的源码入口是仓库根目录。旧 `-S src` 的缓存不可复用。CMake 配置包含编译器、生成器和绝对路径。切换编译器、工具集、生成器或平台时使用新的 `-B` 目录。Visual Studio 构建和 CTest 使用同一配置，例如 `--config Debug` 和 `-C Debug`。每套构建的可执行文件、库、PDB、对象文件和生成的冷定义均保存在自己的构建目录。

### Windows x64 工具链

Visual Studio 可通过 `-A x64 -T v142,host=x64` 选择已安装的 64 位 v142 工具，v143 和 v145 同理。v142 需 MSVC 19.28 及以上。v140 和 v141 缺少本项目需要的 C11 支持。14.44 属于 v143，Visual Studio 2026 使用 v145。

MSYS2 在两个独立 PowerShell 中分别配置。GCC 使用 UCRT64 的 `gcc`／`g++`，Clang 使用 CLANG64 的 `clang`／`clang++`。各自使用同一环境的 Ninja、SDL3 和运行库。

```powershell
# GCC（UCRT64）
$env:Path = "C:\msys64\ucrt64\bin;$env:Path"
cmake -S . -B build/ucrt64 -G Ninja -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ -DCMAKE_PREFIX_PATH=C:/msys64/ucrt64 -DCMAKE_BUILD_TYPE=Release
cmake --build build/ucrt64 --parallel

# Clang（CLANG64，在另一个 PowerShell 中执行）
$env:Path = "C:\msys64\clang64\bin;$env:Path"
cmake -S . -B build/clang64 -G Ninja -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++ -DCMAKE_PREFIX_PATH=C:/msys64/clang64 -DCMAKE_BUILD_TYPE=Release
cmake --build build/clang64 --parallel
```

从项目根目录运行程序。链接 MSYS2 的 SDL3 DLL 时，运行环境的 `PATH` 需要包含对应的 `bin` 目录。配置时加 `-DBUILD_TESTING=ON` 可构建无窗口回归。Windows WGC 和进程音频测试工具使用 MSVC 的 Windows SDK。

### 静态运行库与链接时优化

- `-DFD2SDL_STATIC_RUNTIME=ON` 在 MSVC 构建中选择 `/MT`，Debug 选择 `/MTd`。通过 CPM 编译的静态 SDL3 使用同一 CRT。使用预编译静态 SDL3 时，SDK 的 CRT 必须匹配，或加 `-DFD2SDL_USE_SYSTEM_SDL3=OFF` 让 CPM 从源码构建。
- 在 MSYS2 上，静态运行库开关使用 `-static` 链接编译器运行库。系统 SDL3 仍按 CMake 选中的目标链接，选中共享 SDL3 时运行仍需要对应 DLL。Linux 的 GCC／Clang 静态链接编译器运行库，保留系统 C 库的默认链接方式。
- `-DFD2SDL_LTO=ON` 启用项目目标的链接时优化。配置阶段会检查 C 和 C++ 工具链的 IPO 支持，检查失败时报告编译器或链接器的诊断。

## Android

用 Android Studio 的 SDK Manager 准备 Android SDK Platform 35、NDK `28.2.13676358`、CMake `3.31.6` 和 Platform-Tools。使用 JDK 17 或 21，并设置 `ANDROID_HOME` 或项目本地的 `local.properties`。宿主的 Python 需能从命令行调用。以下从仓库根目录执行。

```powershell
python src/platform/android/prepare_sdl.py
./src/platform/android/gradlew.bat -p src/platform/android :app:assembleDebug
adb devices
$device = "emulator-5580"  # 换成 adb devices 列出的设备序列号
adb -s $device install -r src/platform/android/app/build/outputs/apk/debug/app-debug.apk
adb -s $device shell am start -n org.fd2sdl.game/.GameActivity
```

macOS／Linux 使用 `./src/platform/android/gradlew`。准备脚本取得固定版本的 SDL 官方 AAR 并校验 SHA-256。两款 APK 均包含 `arm64-v8a` 和 `x86_64`，可并排安装。模拟器可使用 API 35 的 x86-64 镜像。

FD2SDL 从系统选择器导入资源。将自备原版文件放在设备的 `Documents` 子目录，在设置页选择该目录。先试缺件、取消，再成功导入、保存并彻底关闭重开。进入标题后切回主屏幕再返回，标题和原有存档应保留。

FDPSSDL 从应用专属外部目录读取安装文件和双盘，配置和默认存档写入私有目录。以下示例中的 `game-data` 包含原版安装文件以及已整理的 `cd1/`、`cd2/`。首次打开应用后再传文件。回到「路径」页重新检查资源，应显示安装文件齐全且两张盘均已验证。[双盘目录结构](../fdps/cd-and-audio.md#从双盘镜像准备资源)

```powershell
./src/platform/android/gradlew.bat -p src/platform/android :fdps:assembleDebug
adb -s $device install -r src/platform/android/fdps/build/outputs/apk/debug/fdps-debug.apk
adb -s $device shell am start -n org.fdpssdl.game/.GameActivity
adb -s $device push game-data/. /sdcard/Android/data/org.fdpssdl.game/files/
```

FDPSSDL 也可从「选择游戏数据 ZIP」打开 Android 系统文件选择器，直接选择下载目录中的游戏 ZIP。应用保留压缩包供以后使用。[准备双盘 ZIP](../fdps/cd-and-audio.md#从双盘镜像准备资源)

验收时先取消文件选择，再选一份只有普通文本的 ZIP。两次都应返回设置页，原配置和存档保持原值。选入双盘 ZIP 并进入标题后，可以在测试设备上移除下载目录里的那份副本，停止应用进程再重开。重开后应能从应用保留的 ZIP 进入标题，存档仍独立保存。

## macOS 与 iOS

两个目标共用 CMake、宿主 Python 和固定版本的 SDL 源码。Apple 应用包默认静态链接 SDL，首次下载依赖需要网络。

**macOS** 安装 Command Line Tools 即可构建。在仓库根目录执行以下命令，生成的 Release 应用包可以从 Finder 打开。

```bash
cmake -S . -B build/macos -G "Unix Makefiles" -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build/macos --parallel
ctest --test-dir build/macos -N
ctest --test-dir build/macos --output-on-failure --no-tests=error
open build/macos/fd2sdl.app
```

若已安装完整 Xcode，也可以用独立目录生成 Xcode 工程。若 `xcode-select -p` 仍指向 Command Line Tools，在本次终端会话指定 Xcode 的 Developer 目录即可。以下假设 Xcode 安装在「应用程序」中。

```bash
export DEVELOPER_DIR=/Applications/Xcode.app/Contents/Developer
cmake -S . -B build/macos-xcode -G Xcode -DBUILD_TESTING=ON
cmake --build build/macos-xcode --config Debug
ctest --test-dir build/macos-xcode -C Debug -N
ctest --test-dir build/macos-xcode -C Debug --output-on-failure --no-tests=error
open -W build/macos-xcode/Debug/fd2sdl.app
build/macos-xcode/Debug/fd2sdl.app/Contents/MacOS/fd2sdl --setup
```

Finder 和终端各启动一次。在「路径」页选择原版文件夹，验证取消、保存和启动到标题。若要随 CTest 运行依赖本地原版文件的用例，将原版目录放在仓库的 `original_game/`，并在配置时加 `-DFD2SDL_TEST_ORIGINAL=ON`。

构建 FDPSSDL 时使用独立的构建目录，在配置命令中加上 `-DFD_BUILD_FD2=OFF -DFD_BUILD_FDPS=ON`。构建目标和应用包分别为 `fdpssdl` 和 `fdpssdl.app`，模拟器启动标识为 `org.fdpssdl.game`。在「路径」页选择自备的双盘 ZIP，待安装文件齐全且两张盘均已验证后，点「启动游戏」。[从双盘镜像生成 ZIP](../fdps/cd-and-audio.md#从双盘镜像准备资源)

FDPSSDL 在 Android 和 iOS 上支持点按标题菜单项，长按标题可打开设置。序章和战场中，点按确认或翻页，向上、下、左、右滑动选择方向，长按返回。存档页可直接点按按钮。

**iOS** 需要完整 Xcode 和 iOS SDK，默认最低部署版本为 iOS 15.0。先用 `xcodebuild -version` 核对工具链。运行模拟器还需要对应的运行时，可用 `xcrun simctl list runtimes` 查看，缺少时用 `xcodebuild -downloadPlatform iOS` 安装。

```bash
cmake -S . -B build/ios-sim -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphonesimulator
cmake --build build/ios-sim --config Debug --target fd2sdl
xcrun simctl list devices available
device="替换为测试 iPhone 模拟器的 UDID"
xcrun simctl bootstatus "$device" -b
xcrun simctl install "$device" build/ios-sim/Debug-iphonesimulator/fd2sdl.app
xcrun simctl launch "$device" org.fd2sdl.game
```

将自备资源文件夹放入该模拟器「文件」可访问的位置，验证触屏导入、取消、冷启动和切回前台。检查 iPhoneOS 的编译和链接时，另建真机目录。

```bash
cmake -S . -B build/iphoneos -G Xcode -DCMAKE_SYSTEM_NAME=iOS -DCMAKE_OSX_SYSROOT=iphoneos
cmake --build build/iphoneos --config Debug --target fd2sdl -- CODE_SIGNING_ALLOWED=NO
```

真机安装需要在 Xcode 为相应的游戏目标选择开发团队、签名和设备，再重新构建并运行。

FDPSSDL 已在 Apple Silicon 的 macOS 27.2.1 和 iOS 27.2 的 iPhone 17 Pro 模拟器上从新游戏进入首战。两端在同一位置保存后，活动存档逐字节一致。iPhoneOS 的 arm64 Release 构建已通过，真机运行仍待验证。

## Web 构建与本地预览

在当前终端运行 Emscripten SDK 的 `emsdk_env.ps1`（PowerShell）或 `source /path/to/emsdk/emsdk_env.sh`（Bash），并确认 `emcc --version` 可用。安装 Ninja 后，从仓库根目录运行以下命令。首次配置会获取目标平台的 SDL3（本机没有可用包时）及固定版本的 ZIP 读取器。

```text
emcmake cmake -S . -B build/wasm -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/wasm --parallel
python -m http.server 8000 --bind 127.0.0.1 --directory build/wasm/web
```

Bash 下使用已安装的 `python3` 或虚拟环境中的 `python`。打开 `http://127.0.0.1:8000/`。服务器应使用 `application/wasm` 提供 `.wasm`，用 JavaScript MIME 类型提供 `.mjs`。Web 版需要支持 WebGL 和原始 Deflate 解压流的浏览器。`web/` 包含运行文件和许可文本。对外分发时还须提供与该构建匹配的源码及重新链接材料，见[许可与第三方声明](../../THIRD_PARTY_NOTICES.md)。

FD2SDL 可选择直接包含[必需资源](../user-guide.md#游戏资源和启动模式)的目录，或选择 ZIP。ZIP 中的必需资源可放在根目录或任意同一子目录。资源文件名忽略 ASCII 大小写。校验通过后启用「开始游戏」，并用 IndexedDB 保存这 12 个文件，刷新后自动恢复。再次选择目录或 ZIP 可更换数据。浏览器无法保存时，本次导入仅在当前页面可用。

FDPSSDL 使用独立的 `web-fdps/` 页面。它接收准备好的双盘目录或 ZIP，在浏览器内保留 61 个游戏资源，与 FD2SDL 分开保存数据和存档。[FDPSSDL 构建命令](../build.md#移动端与浏览器版) · [双盘目录与容量限制](../fdps/cd-and-audio.md#从双盘镜像准备资源)

FD2SDL Web 版使用默认规则和节奏。点击画布后用方向键、Enter 和 Esc 操作。浏览器占用 F1 或 F2 时，可用 Page Up 或 Home 执行相同的游戏操作。

在 HTTPS 或本机回环地址上，浏览器可通过 Web Locks 独占同一来源的 `FD2.SAV`，并在游戏保存时写入 IndexedDB。另一标签页提示存档被占用时，先退出正在运行的游戏，再点「开始游戏」，即可读取最新进度。存档按浏览器配置和来源（协议、主机、端口）保存。浏览器无法使用 Web Locks 或 IndexedDB 时会提示本次存档仅在当前页面保留。

### Windows 迭代构建的路径

MSVC 的持续迭代源码、头文件和构建输出使用项目目录，或经当前 MSBuild 验证未排除的普通独立目录，例如 `E:/Projects/fd2sdl-work/`。不要使用 `$env:TEMP` 或 `$env:LOCALAPPDATA/fd2sdl-work/` 作为增量构建根目录；没有出现 `MSB8029` 也不证明依赖跟踪有效。

本机 VS18 的公开 `FileTracker.FileIsExcludedFromDependencies()` 对规范化的 LocalAppData 工作路径及 Temp 路径均返回 `true`，对 `E:/Projects` 下路径返回 `false`；实际 `CL.read.1.tlog` 也缺少相应项目头文件和被包含的 `.cpp`。因此此前“离开 Temp、改放 LocalAppData 即可”的建议不充分，问题不限于 `.cpp` 包含方式。自选缓存目录时应核实实际路径是否被当前 FileTracker 排除。[FileTracker API](https://learn.microsoft.com/dotnet/api/microsoft.build.utilities.filetracker.fileisexcludedfromdependencies)

出现源码已变而对象未重编时，先保留失败二进制、日志与源码清单，再在未排除目录用完整冻结源码创建全新构建，核对项目实际绑定及依赖记录。不要只重新链接、修改断言或重跑旧程序。历史全新构建或显式 Rebuild 的结果保留原路径和证据身份；它们不证明该目录适合后续增量构建。测试存档、截图及报告仍可放临时目录，不因此重跑所有历史功能。

## 换行与迁移

`.gitattributes` 将 `docs/generated/` 的发布证据与所有 `.sh` 固定为 LF。该规则在 Windows 开启 `core.autocrlf` 时也生效：发布清单检验原始文件字节，CRLF 转换会改变 SHA-256；Bash 脚本的 CRLF 还会破坏 shebang 或命令解释。

已有 Windows 工作区在新增规则后，旧文件可能仍保留 CRLF。应先检查工作区改动，再只将已确认没有内容改动的证据恢复为 Git 索引中登记的 LF 字节；不要覆盖未提交修改，不通过更新 `SHA256SUMS` 掩盖换行差异，也不需要为此重跑 IDA。恢复后运行下文的 `test_ida_crosscheck.py`。这是字节保存修复，不是新的逆向验证结果。发布生成器仍须输出与登记格式一致的 LF 字节。

## 环境变量与存档副本

[离屏回放](replay.md)只初始化 SDL 事件系统，使用软件渲染器直接绘制到内存。测试脚本只在子进程中指定 `SDL_VIDEO_DRIVER=dummy` 和 `SDL_AUDIO_DRIVER=dummy`，避免意外访问真实设备。若启动了视频子系统，回放检查会失败。

Windows 的[原版显存对照](replay.md#原版显存对照)使用 DOSBox-X SDL2 的 `-silent` 模式和独立的 `fd_windows_job` 工具。默认关闭实窗测试，构建回放程序无需编译窗口采集代码。Linux、macOS 可运行普通 SDL 离屏回放，此组 Windows 模拟器用例不在这些平台注册。

原生窗口验收须使用真实视频驱动。以下仅演示手工执行无窗口资源检查，完成后恢复环境，避免影响随后启动的窗口。

Windows（PowerShell）：

```powershell
$oldVideo = $env:SDL_VIDEO_DRIVER
$oldAudio = $env:SDL_AUDIO_DRIVER
try {
    $env:SDL_VIDEO_DRIVER = 'dummy'
    $env:SDL_AUDIO_DRIVER = 'dummy'
    ./build/windows/Debug/fd2sdl.exe --no-config --field-play-once
} finally {
    $env:SDL_VIDEO_DRIVER = $oldVideo
    $env:SDL_AUDIO_DRIVER = $oldAudio
}
```

Linux（Bash）：

```bash
SDL_VIDEO_DRIVER=dummy SDL_AUDIO_DRIVER=dummy ./build/linux/fd2sdl --no-config --field-play-once
```

写存档的检查必须使用独立副本，不把 `FD2SDL_SAVE_PATH` 或 `FDPSSDL_SAVE_PATH` 指向原版目录。离屏回放在 `build/test-artifacts/runs/replay/` 下自动创建每轮独立目录。验证存档读写时，在启用 `FD2SDL_TEST_ORIGINAL` 的完整测试构建中运行以下用例。

Windows（PowerShell）：

```powershell
ctest --test-dir build/windows-test -C Debug -N -R '^(field_save|field_active_rejection)$'
ctest --test-dir build/windows-test -C Debug -R '^(field_save|field_active_rejection)$' --output-on-failure --no-tests=error
```

Linux（Bash）：

```bash
ctest --test-dir build/linux-test -N -R '^(field_save|field_active_rejection)$'
ctest --test-dir build/linux-test -R '^(field_save|field_active_rejection)$' --output-on-failure --no-tests=error
```

临时目录保留供检查；确认不再需要后，只删除这次创建的目录。历史证据中的 `/tmp/...` 路径是 Linux 当时的产物位置，Windows 重跑应指向新建工作目录，不把旧路径当作仍存在的输入。

## Bash 示例转换为 PowerShell

| Bash 写法 | PowerShell 对应方式 |
|---|---|
| `\` 续行 | 反引号续行，或把命令写成一行；反引号后不能有空格 |
| `NAME=value command` | 先用 `$env:NAME = 'value'` 设置，执行后恢复原值 |
| `export NAME=value` | `$env:NAME = 'value'` |
| `$NAME`／`${NAME}` 环境变量 | `$env:NAME`；普通脚本变量仍是 `$name` |
| `$(mktemp -d ...)` | `Join-Path ([System.IO.Path]::GetTempPath()) ('fd2-' + [guid]::NewGuid())`，再用 `New-Item -ItemType Directory` 创建 |
| `cp source target` | `Copy-Item -LiteralPath source -Destination target` |
| `(cd directory && command)` | `Push-Location directory`，在 `try` 中执行，`finally` 中 `Pop-Location` |
| `command >file 2>&1` | 同样可用；二进制输出应由工具直接写文件，避免旧版 PowerShell 重编码 |
| 运行含空格路径的程序 | `& 'C:/Program Files/Tool/tool.exe' ...` |

参数和项目相对路径通常可保持 `/` 分隔。调用 IDA、Ghidra、DOSBox 等外部程序时，以其 Windows 安装路径和实际可执行文件名为准。IDA Python API 必须使用与安装版本匹配的 Python／`idalib`，不能仅把历史 `/opt/...` 改成任意 Python；具体流程见 [IDA 操作](ida.md)。`.sh` 是 Bash 脚本，PowerShell 不能直接解释；脚本限定 Linux 时保留限制，或在明确配置了依赖的 WSL 环境中单独执行，不当作 Windows 原生验证。

## 哈希、二进制比较与发布清单

以下命令只读取文件。Windows（PowerShell）：

```powershell
Get-FileHash -Algorithm SHA256 original_game/FD2.EXE
python -c "import filecmp,sys; sys.exit(0 if filecmp.cmp('expected.bin','actual.bin',shallow=False) else 1)"
python -c "from pathlib import Path; data=Path('original_game/FD2.EXE').read_bytes()[0x36014:0x36094]; print(data.hex(' '))"
python -m unittest discover -s tools/tests -p test_ida_crosscheck.py
```

Linux（Bash）：

```bash
sha256sum original_game/FD2.EXE
cmp -s expected.bin actual.bin
xxd -g1 -s $((0x36014)) -l 128 original_game/FD2.EXE
python3 -m unittest discover -s tools/tests -p test_ida_crosscheck.py
```

二进制比较返回码为 `0` 才相同。`test_ida_crosscheck.py` 在两平台都检查发布清单覆盖范围和每个文件的 SHA-256，不需要运行 IDA，也不会刷新发布文件。它不等于重新运行完整机器码复核。不要为让校验通过而先刷新清单；清单变化必须来自可追溯的生成发布流程，项目数据库操作不再逐次授权。

## 平台验收的边界

开发验收只要求当前执行平台的适用检查通过，其他平台未执行不阻塞当前开发任务。Windows 原生测试结果不能登记成 Linux、WSL 或 macOS 已通过，Linux 历史测试结果也不证明 Windows 已验证。当前平台缺依赖、跳过或未注册的必测项仍不能记为通过；其他平台专用检查注明未执行即可。

X11／XTest、WGC 等平台专用检查有独立运行条件。`field_play_result` 的错误出口替身通过测试目标私有的编译宏实现，两平台均可运行，不再依赖 GNU 链接器 `--wrap`。仅在 Windows 实窗测试中，SDL 和 DOSBox 的目标窗口截图统一使用 WGC。桌面要求和证据归档见[原生窗口测试](gui-testing.md)。
