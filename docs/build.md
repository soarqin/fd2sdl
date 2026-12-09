# 从源码构建 FD2SDL 和 FDPSSDL

在仓库根目录运行 CMake。需要 CMake 3.21 或更新版本、Python 3.9 或更新版本，以及支持 C11 和 C++14 的编译器。Python 在编译时生成冷数据和字形。运行游戏所需的原版数据在启动时选择。[返回项目首页](../README.md#使用方法)

## Windows、Linux 和 macOS

桌面默认同时构建两个程序。单独构建时，为每款游戏使用独立目录。切换平台、编译器或生成器时也应新建构建目录。旧的 `-S src` 构建目录无法复用。

### Windows x64

安装 Visual Studio 的 C++ 桌面开发工具和 Windows SDK。MSVC 需要 19.28（v142）或更新版本。以下 PowerShell 命令使用本机默认的 Visual Studio 生成器。

```powershell
cmake -S . -B build/windows-fd2 -A x64 -DFD_BUILD_FD2=ON -DFD_BUILD_FDPS=OFF
cmake --build build/windows-fd2 --config Release --target fd2sdl --parallel
./build/windows-fd2/Release/fd2sdl.exe --setup

cmake -S . -B build/windows-fdps -A x64 -DFD_BUILD_FD2=OFF -DFD_BUILD_FDPS=ON
cmake --build build/windows-fdps --config Release --target fdpssdl --parallel
./build/windows-fdps/Release/fdpssdl.exe --setup
```

也可在 MSYS2 中使用 GCC 或 Clang。[Windows 工具链选项](tools/platforms.md#windows-x64-工具链)

### Linux 和 macOS

Linux 使用 GCC 或 Clang。macOS 需要 Command Line Tools 或完整 Xcode。以下 Bash 命令使用默认的单配置生成器。

```bash
cmake -S . -B build/desktop-fd2 -DCMAKE_BUILD_TYPE=Release -DFD_BUILD_FD2=ON -DFD_BUILD_FDPS=OFF
cmake --build build/desktop-fd2 --target fd2sdl --parallel

cmake -S . -B build/desktop-fdps -DCMAKE_BUILD_TYPE=Release -DFD_BUILD_FD2=OFF -DFD_BUILD_FDPS=ON
cmake --build build/desktop-fdps --target fdpssdl --parallel
```

Linux 运行 `./build/desktop-fd2/fd2sdl --setup` 或 `./build/desktop-fdps/fdpssdl --setup`。macOS 打开对应目录中的 `fd2sdl.app` 或 `fdpssdl.app`。

Windows 和 Linux 优先使用目标平台已安装的 SDL3，找不到时会下载并构建。macOS 默认从源码静态链接 SDL3。已有匹配的开发包时，可用 `-DSDL3_DIR=<含 SDL3Config.cmake 的目录>` 指定。使用 Visual Studio 2026 生成器需要 CMake 4.2 或更新版本。

## 移动端与浏览器版

- 两款游戏的 Android APK 都包含 ARM64 和 x86-64。使用项目的 Gradle Wrapper，FD2SDL 的发行构建任务是 `:app:assembleRelease`，FDPSSDL 的是 `:fdps:assembleRelease`。[Android 工具链与安装步骤](tools/platforms.md#android)
- iOS 版使用 Xcode，模拟器与 iPhoneOS 分别构建。真机安装需要签名。[Apple 构建步骤](tools/platforms.md#macos-与-ios)
- Web 版使用 Emscripten 和 Ninja。以下示例构建 FD2SDL。激活 Emscripten 环境后执行以下命令，通过本地 HTTP 服务打开浏览器版。[Web 构建与本地预览](tools/platforms.md#web-构建与本地预览)

```text
emcmake cmake -S . -B build/wasm -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/wasm --target fd2sdl --parallel
python -m http.server 8000 --bind 127.0.0.1 --directory build/wasm/web
```

构建 FDPSSDL 浏览器版时使用独立的构建目录。

```text
emcmake cmake -S . -B build/wasm-fdps -G Ninja -DCMAKE_BUILD_TYPE=Release -DFD_BUILD_FD2=OFF -DFD_BUILD_FDPS=ON
cmake --build build/wasm-fdps --target fdpssdl --parallel
python -m http.server 8000 --bind 127.0.0.1 --directory build/wasm-fdps/web-fdps
```
