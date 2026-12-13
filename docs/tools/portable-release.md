# 跨平台发布与重建

## 发行包

两款游戏独立编号。新发行包以 `fd2sdl-vX.Y.Z` 或 `fdpssdl-vX.Y.Z` 开头，同名的 `.sha256` 文件可用于核对下载内容。FD2SDL 的历史版本保留原有 `v0.2.1` 和 `v0.3.0` 标签。《风之纹章》请从 [FDPSSDL 0.1.1](https://github.com/soarqin/fd2sdl/releases/tag/fdpssdl-v0.1.1) 下载，仓库的 Latest 保留给 FD2SDL。[发行记录](https://github.com/soarqin/fd2sdl/releases) · [原版数据与使用方法](../../README.md#使用方法)

| 发行包后缀 | 游戏 | 使用方法 |
|---|---|---|
| `windows-x64.zip` | 两款 | 解压后运行 `play.cmd`。需要 Microsoft Visual C++ x64 运行库。 |
| `linux-x64.tar.gz` | 两款 | 在 Ubuntu 24.04 上构建。解包后从图形会话运行 `./fd2sdl` 或 `./fdpssdl`。 |
| `macos-universal.zip` | 两款 | macOS 11 或更新版本。打开对应的 `.app`。包含 Intel 和 Apple 芯片版本，使用临时签名，未经 Apple 公证。 |
| `android.apk` | 两款 | Android 5.0 或更新版本，包含 `arm64-v8a` 和 `x86_64`。两款 APK 独立安装和更新。 |
| `tools.zip` | FDPSSDL | 解压后按包内 `README.md` 运行 [PowerShell 或 Shell 脚本](../../tools/fdps/README.md)，从双盘 CUE/BIN 生成游戏数据 ZIP。运行环境与编码器按需下载。 |
| `web.zip` | FD2SDL | 通过 HTTP 或 HTTPS 提供解压后的文件，或打开[在线版](https://soarqin.github.io/fd2sdl/)。 |
| `source.tar.gz` | 两款 | 与该游戏版本匹配的源码和重建材料。FDPSSDL 的源码包还包含双盘 CUE/BIN 转储工具。 |

Android 会拒绝以不同签名覆盖同包名的调试 APK。如需迁移既有调试安装，先备份配置与存档。正式版之间使用同一发布签名和递增的 Android `versionCode`。

## 重建

Windows ZIP 中包含源码、匹配的 SDL SDK 和 `rebuild.ps1`。其余平台从同一游戏、同一版本的 `source.tar.gz` 重建。`SOURCE-REVISIONS.txt` 记录应用和 SDL 的提交。两款源码包均含 Android 的 SDL AAR 和 Web 版的 zip.js。FD2SDL 可修改 `src/third_party/nukedopl3.c` 后重新链接。[Windows 离线重建](windows-release.md)

核对归档的 SHA-256，解包后在源码包根目录执行对应命令。需要 CMake 3.21+、Python 3.9+、Ninja 和目标平台的编译器。

| 游戏 | 目标 | 命令 | 输出 |
|---|---|---|---|
| FD2SDL | Linux | `bash tools/rebuild_release.sh linux` | `build/linux/fd2sdl` |
| FDPSSDL | Linux | `bash tools/rebuild_release.sh linux fdpssdl` | `build/linux/fdpssdl` |
| FD2SDL | macOS | `bash tools/rebuild_release.sh macos` | `build/macos/fd2sdl.app` |
| FDPSSDL | macOS | `bash tools/rebuild_release.sh macos fdpssdl` | `build/macos/fdpssdl.app` |
| FD2SDL | Android | `src/platform/android/gradlew -p src/platform/android :app:assembleRelease` | `src/platform/android/app/build/outputs/apk/release/app-release-unsigned.apk` |
| FDPSSDL | Android | `src/platform/android/gradlew -p src/platform/android :fdps:assembleRelease` | `src/platform/android/fdps/build/outputs/apk/release/fdps-release-unsigned.apk` |
| FDPSSDL | Web | `bash tools/rebuild_release.sh web fdpssdl` | `build/web/web-fdps/` |
| FD2SDL | Web | `bash tools/rebuild_release.sh web` | `build/web/web/` |

Linux 发布构建关闭 SDL 的 XTest 扩展，所需开发包列在桌面工作流的 `Install Linux build dependencies` 步骤中。macOS 需要 Xcode Command Line Tools。Web 需要激活 Emscripten SDK 7.0.1。[桌面打包工作流](../../.github/workflows/desktop-release.yml)

Android 使用项目指定的 SDK、NDK、CMake 与 JDK。Windows PowerShell 将表中的 `gradlew` 换为 `gradlew.bat`。本地安装时使用自己的密钥签名。iOS 版使用 Xcode 构建。[Android 工具链](platforms.md#android) · [Apple 构建步骤](platforms.md#macos-与-ios)

## 发布流程

| 游戏 | 版本来源 | 更新日志 | GitHub Actions 入口 | 发布标签 |
|---|---|---|---|---|
| FD2SDL | 根 `CMakeLists.txt` 的 `project` 版本 | [CHANGELOG.md](../../CHANGELOG.md) | [Release fd2sdl](../../.github/workflows/release.yml) | `fd2sdl-vX.Y.Z` |
| FDPSSDL | `CMake/FDPS.cmake` 的 `FDPSSDL_VERSION` | [CHANGELOG-fdps.md](../../CHANGELOG-fdps.md) | [Release fdpssdl](../../.github/workflows/release-fdps.yml) | `fdpssdl-vX.Y.Z` |

1. 准备期间，在对应工作流手动运行 `Run workflow`。手动运行只生成候选附件，可以在功能验收前检查打包流程。Windows 包须通过全部文件的 SHA-256、解包启动和随包 SDK 离线重建检查。Linux 与 macOS 用同一源码包重建，并从发行包运行 `--version`。
2. 确认该游戏功能完整后，设置其正式版本，在对应更新日志中增加 `## [X.Y.Z] - YYYY-MM-DD` 条目。在本作的 Android 模块中同步 `versionName`，并为后续更新递增本作的 `versionCode`。FD2SDL 0.5.1 使用 `versionCode 5`，FDPSSDL 0.1.1 使用 `versionCode 2`。
3. 验收通过后，才向已验收的提交推送该游戏的版本标签。工作流核对标签、程序版本、带日期的更新日志和提交，并只上传本作列出的附件及 SHA-256。旧式 `vX.Y.Z` 标签不触发新工作流。

两款游戏都从各自的源码包构建并校验 Android APK。源码包逐项列出平台文件，APK 的 `assets/` 文件清单必须与构建生成的许可清单一致。FD2SDL 在发布前更新 GitHub Pages，仓库的 `github-pages` 环境需允许 `fd2sdl-v*.*.*` 部署。FDPSSDL 发布桌面包、Android APK、双盘工具和源码包，保留仓库现有的 Latest 指向。

两款 Android 应用共用 FD2SDL 原有的 PKCS#12 签名密钥，别名为 `fd2sdl`。GitHub Actions Secrets `FD2_ANDROID_KEYSTORE_BASE64` 和 `FD2_ANDROID_KEYSTORE_PASSWORD` 分别保存密钥库的 Base64 和密码。工作流核对包名、版本、签名证书 SHA-256、两种 ABI 的运行库和本作许可。维护者须在私有位置备份原密钥库及解密凭据，以便继续签署正式更新。[Android 打包与验签工作流](../../.github/workflows/android-release.yml)
