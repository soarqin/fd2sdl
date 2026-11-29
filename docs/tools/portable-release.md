# 跨平台发布与重建

## 下载与使用

从同一版本的 [GitHub Release](https://github.com/soarqin/fd2sdl/releases) 下载发行包及同名的 `.sha256` 文件。游戏需要用户自备[原版数据](../user-guide.md#游戏资源和启动模式)。

| 发行包后缀 | 平台与启动方式 |
|---|---|
| `windows-x64.zip` | Windows x64。解压后运行 `play.cmd`，需要 Microsoft Visual C++ x64 运行库。 |
| `linux-x64.tar.gz` | Linux x64，在 Ubuntu 24.04 上构建。解包后从图形会话运行 `./fd2sdl`。 |
| `macos-universal.zip` | macOS 11 或更新版本，包含 Apple 芯片和 Intel 架构。解压后打开 `fd2sdl.app`。使用临时签名（ad hoc），未经 Apple 公证。 |
| `android.apk` | Android 5.0 或更新版本，包含 `arm64-v8a` 和 `x86_64`。安装后在启动设置中导入资源。 |
| `web.zip` | 解压后由 HTTP 或 HTTPS 服务提供所有文件，也可直接打开[在线版](https://soarqin.github.io/fd2sdl/)。 |
| `source.tar.gz` | Linux、macOS、Android 和 WebAssembly 的对应源码及重建材料。 |

Android 会拒绝以不同签名覆盖同包名的调试 APK。如需迁移既有调试安装，先备份配置与存档。正式版之间使用同一发布签名和递增的 Android `versionCode`。

## 重建

Windows 的 ZIP 包内含自己的源码、SDL SDK 和 `rebuild.ps1`。其余发行包使用同版本的 `source.tar.gz`，内含应用构建源码、匹配的 SDL 源码与 AAR 以及 zip.js。`SOURCE-REVISIONS.txt` 记录应用和 SDL 的提交。可编辑 `src/third_party/nukedopl3.c` 再构建和链接。

先核对源码归档的 SHA-256，再解包并切到归档根目录。需要 CMake 3.21+、Python 3.9+、Ninja 和对应平台的编译器。

| 目标 | 命令 | 输出 |
|---|---|---|
| Linux | `bash tools/rebuild_release.sh linux` | `build/linux/fd2sdl` |
| macOS | `bash tools/rebuild_release.sh macos` | `build/macos/fd2sdl.app` |
| Web | `bash tools/rebuild_release.sh web` | `build/web/web/` |

Linux 发布构建关闭 SDL 的 XTest 扩展。SDL 图形与音频开发包见[发布工作流](../../.github/workflows/release.yml)的 `Install Linux build dependencies` 步骤。构建 macOS 版需要 Xcode Command Line Tools。构建 Web 版前，激活 Emscripten SDK 7.0.1，并将 `emcmake` 加入 `PATH`。

Android 使用[指定版本的 SDK、NDK、CMake 与 JDK](platforms.md#android)。在 Bash 中运行 `src/platform/android/gradlew -p src/platform/android :app:assembleRelease`，在 Windows PowerShell 中改用 `./src/platform/android/gradlew.bat`。构建输出为 `src/platform/android/app/build/outputs/apk/release/app-release-unsigned.apk`。本地安装重建包时，用自己的签名密钥签署 APK。

## 发布流程

1. 在根 `CMakeLists.txt`、Android `app/build.gradle` 和 [CHANGELOG.md](../../CHANGELOG.md) 同步版本，并递增 Android 的 `versionCode`。
2. 在 GitHub Actions 手动运行 [Release](../../.github/workflows/release.yml)。工作流构建各平台发行包并核对版本、校验和及 APK 签名。
3. 验收后推送同版本的 `vX.Y.Z` 标签。标签构建完成后先部署 GitHub Pages，再发布 GitHub Release。检查[在线版](https://soarqin.github.io/fd2sdl/)和 [Release 附件](https://github.com/soarqin/fd2sdl/releases)。

仓库的 Pages 发布来源为 GitHub Actions。`github-pages` 环境允许 `v*.*.*` 标签部署。手动运行工作流只生成候选产物。iOS 保留[源码构建入口](platforms.md#macos-与-ios)。

Android 签名使用 `fd2sdl` 别名的 PKCS#12 密钥库。GitHub Actions Secrets `FD2_ANDROID_KEYSTORE_BASE64` 和 `FD2_ANDROID_KEYSTORE_PASSWORD` 分别保存密钥库的 Base64 和密码。工作流校验 APK 中的证书 SHA-256。维护者须在私有位置备份原密钥库及解密凭据，以便继续签署正式更新。
