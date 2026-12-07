# 跨平台启动器实施计划

基线为 v0.2.1（`233db8d`）。首版覆盖 Linux、macOS、Android、iOS 和 WebAssembly（WASM），Windows 作为兼容性回归平台。建议保留现有 SDL3 六页设置界面，让各平台只负责程序入口、资源选择和可写目录。Web 继续用已有网页接收 ZIP。这些选择可以复用现有配置、字库和输入绑定，无需引入 Qt、GTK 或新的前端框架。

## 实施与交接记录（2026-11-29）

启动器和平台入口的实现提交为 `d074801`。Windows、Linux 和 macOS 共用桌面设置页。Android、iOS 在同一窗口中用触屏选目录和导入资源。Web 在同一画布中从设置进入游戏，设置和存档共用浏览器的存储锁。Windows、WSL2、Android 和 WASM 的结果由 `0708915` 记录，Apple 平台在此基础上完成构建与验证。[平台构建说明](../tools/platforms.md)

| 环境 | 验证结果 |
|---|---|
| Windows x64 | MSVC Release 完整 CTest 60/60。WGC 启动窗口和战场输入通过。白名单发布包在独立副本使用随包 SDL SDK 离线重建，生成的程序输出 `fd2sdl 0.2.1`。 |
| WSL2 Ubuntu 24.04，X11／Xvfb | GCC 13.3、SDL 3.2.12，完整 CTest 57/57。启动器实测 Zenity 选择及取消、手输路径、仅保存和重开，标题与原版资源模板匹配。战场等待、普通攻击和致死攻击按游戏响应逐步核对。 |
| Android | Gradle Debug APK 含 `arm64-v8a` 和 `x86_64`。在 API 35 的 x86-64 AVD `fd2sdl_api35_x64` 上验证缺件、取消重选、12 个导入文件的 SHA-256、保存重开、进入标题及连续两次回前台。隔离存档摘要保持一致。ARM64 已编译，未跑真机。 |
| WASM | Emscripten 构建和两项 Node CTest 通过。Chromium 实测 ZIP 缺件与损坏、仅保存后读取配置、两页竞争存档锁、临时存储提示、画布交接后的键盘输入、战场存档与刷新恢复。 |
| macOS 26.3，arm64 | 基于 `0708915`，修复存档测试时间戳和 Python 3.9 校验清单写入后，以 Command Line Tools（Apple Clang 21.0.0、SDK 26.4.1）、CMake 4.5.1 和静态 SDL 3.4.20 构建 Release 应用包。完整 CTest 54/54，含 18 项本地原版资源测试。 |
| macOS 27.2.1，arm64 | Xcode 27.2（27B52）构建 Debug 和 Release，Command Line Tools 配合 Unix Makefiles 独立构建 Release。三套构建的完整 CTest 均为 55/55，各含 18 项原版资源测试。启动器回归覆盖无效输入时放弃、配置大小上限、替换后目录同步失败及移动端导入回滚。 |
| iOS Simulator | Xcode 27.2 构建 arm64 和 x86_64 通用 Debug 应用包。arm64 iPhone 17 Pro 模拟器运行 iOS 27.2（24B8117），实测「文件」选择器取消、缺件回滚、完整导入、保存和放弃修改，冷启动后从设置进入游戏标题。 |
| iPhoneOS | iOS SDK 27.2，arm64 Debug 包已完成编译和链接，最低部署版本 15.0。未签名和安装到真机。 |

macOS 26.3 的 Command Line Tools Release 和 27.2.1 的 Xcode Release 均通过 LaunchServices 冷启动进入设置，工作目录为用户的 `Library/Application Support/fd2sdl/fd2sdl`。终端 `--setup` 保留启动目录。原生窗口验证了缺件提示、系统目录选择器取消和确认、仅保存、重开后启动到标题。隔离存档与输入副本逐字节一致。单窗口截图按显示器 ICC 转回 sRGB 后，63,985 个可见标题像素均落在原版资源模板的容差内。最大通道差在 macOS 26.3 上为 2，在 macOS 27.2.1 上为 3，窗口圆角遮挡 15 个像素。

iOS 模拟器导入的 12 个文件逐一匹配原件的 SHA-256。连续保存后放弃编辑，设置会恢复到最近一次保存的值。放弃一次新导入会移除临时目录，保留已保存的资源。再次导入并保存时，旧目录被清理，隔离存档的 SHA-256 保持一致。冷启动进入标题后，在同一进程连续两次返回主屏幕再切回游戏。三次标题截图还原到 320×200 后，全部 64,000 个像素均与原版资源模板一致。macOS 原生窗口与 iOS 模拟器操作均在 CTest 之外验证。

本轮 Apple 验证使用 SDL 自动化和原版资源模板。DOSBox 运行对照、原机机器码比较及 Windows、Linux、Android 和 Web 的回归未重跑。

## 各平台的启动方式

| 平台 | 玩家如何启动和选择资源 | 首版产物与验收重点 |
|---|---|---|
| Linux | 运行 `fd2sdl`，使用 SDL 设置窗口。通过 SDL3 打开系统目录选择器，也保留输入和粘贴路径，供没有桌面文件选择服务的环境使用。 | Linux 可执行文件。在 WSL2 Ubuntu 中实际打开设置、选择资源、保存、重开并进入标题。 |
| macOS | 从 Finder 打开 `.app`，共用桌面 SDL 设置窗口和系统目录选择器。Finder 启动使用用户可写目录保存配置与存档，命令行启动继续支持显式路径和已有便携配置。 | 可双击的应用包。在 Mac 上分别验证 Finder 冷启动和命令行 `--setup`，检查退出重开后仍能读取配置与存档。 |
| Android | 以 SDL3 的 `SDLActivity` 启动。通过系统文件选择器选取原版目录，由应用读取所选文件并导入私有目录。设置使用触屏版 SDL 界面。 | Gradle 调用根 CMake 构建 `libmain.so`，生成 Debug APK。编译 `arm64-v8a` 和 `x86_64`，在实际可用的设备 ABI 上安装、启动和复测。 |
| iOS | 从主屏幕启动 SDL 应用。通过 UIKit 的 `UIDocumentPickerViewController` 从「文件」选取目录，在系统授权有效期内读取文件并导入应用沙盒。与 Android 共用触屏设置界面。 | Xcode 可构建的 iOS 应用。在 Mac 上先验模拟器的导入、取消、切换前后台和冷启动，再单列真机签名、安装与运行结果。 |
| WASM | 保留现有 HTML 启动页。「开始游戏」按已保存的设置直接启动，首次使用默认值。另提供「启动设置」在同一画布中打开共用设置。资源由网页导入，音频由用户操作启动。 | 继续输出 `web/`。在真实浏览器通过 HTTP 打开，验证 ZIP、设置到标题的交接、刷新恢复和第二标签页的存档占用提示。 |

Android 使用与项目 SDL3 版本匹配的官方 AAR，通过 Prefab 向 CMake 提供同一套头文件和库。Android 的目录 URI 和 iOS 的授权 URL 只交给各自的平台代码。两端都从用户选定目录只读导入，游戏继续用现有文件接口读取普通文件。[SDL3 Android 集成](https://github.com/libsdl-org/SDL/blob/release-3.4.20/docs/README-android.md) · [Android 目录访问](https://developer.android.com/training/data-storage/shared/documents-files) · [Apple 目录访问](https://developer.apple.com/documentation/uikit/providing-access-to-directories)

## 共享行为

- **资源与存档。** 以 `fd2_asset_names` 的 12 个必需文件为准。缺少或为空时列出文件名，允许重选。移动端先把文件复制到新的暂存目录，全部通过检查并确认保存后再切换资源目录。取消、权限失效或复制中断时，旧资源和存档仍可用。配置和 `FD2.SAV` 与导入资源分开存放。桌面继续支持工作目录和 `original_game/` 布局，以及 `FD2SDL_SAVE_PATH` 的覆盖顺序。
- **设置与退出。** 各端共用设置表、输入绑定和配置读写。iOS「仅保存」后留在设置页，「放弃修改」恢复最近保存的配置。其他平台「仅保存」后退出。各端只显示可操作的宿主项，无配置时沿用项目默认节奏与规则。Web 的普通启动和设置入口共用存档锁保护下的配置路径，存储不可用时使用本页模式。桌面保留 `--setup`、`--config` 和 `--no-config`。[配置与操作](../user-guide.md#启动设置)
- **触屏与窗口。** 手机启动页保留可点的「启动游戏」「设置」入口，重开设置无需命令行。根据可用区域排版，支持触摸选择、滚动和返回，检查系统文件选择器取消、前后台恢复及安全区。手机在同一 SDL 窗口内从设置切到游戏，交接时释放试听和设置界面资源，并消费用于启动的最后一次触摸，避免标题误收一次确认。桌面保留现有窗口交接方式。

## 源码目录与构建

以下为实施后的目标布局。平台目录存放实际入口及专用实现，共用的 SDL 页面与规则只维护一份。

| 目标目录 | 迁入或新增的实现 |
|---|---|
| `src/launcher/` | 从 `src/launcher.c`、`launcher.h`、`setup_font.*` 迁入共用设置窗口、字形和交接逻辑。抽出各端都要用的资源检查。 |
| `src/platform/windows/`、`src/platform/linux/` | Windows 的 SDL 入口、宽字符文件操作、控制台退出和 PCM 取证调用。Linux 的桌面启动入口，目录选择与手输共用桌面逻辑。 |
| `src/platform/posix/` | Linux、Apple 和其他适用目标共用的文件与进程操作。将 `host_files.c`、`input.c`、`audio_pcm_capture.c` 中的系统调用移到对应目录，保留共用的资源写保护、输入队列和 PCM 处理。 |
| `src/platform/macos/`、`src/platform/ios/` | 分别放置应用入口、包描述及各自需要的原生桥接。UIKit 文档选择器归 iOS。 |
| `src/platform/android/` | Gradle 工程、Manifest、Activity、资源导入和必要的 JNI 桥接。 |
| `src/platform/web/` | 迁入现有 `src/web/` 的 HTML 与 JS、`main.c` 中的 Emscripten 导出入口，以及 Web 特有的文件同步处理。 |

根 CMake 按**目标系统**选择入口和源文件。桌面链接可执行程序，Apple 生成对应应用包，Android 链接可装入 APK 的共享库，Web 保留现有 `.mjs` 和 `.wasm`。保留 `src/fd2/main.c` 中的公共游戏启动流程，使平台入口和测试都能调用。交叉编译使用宿主 Python 生成冷数据与启动字形，SDL3、系统库和工具链来自目标 SDK。桌面 CTest、Web 的 Node 测试和设备测试分别注册。

迁移时一并更新 CMake 字形生成器扫描的源文件及 `DEPENDS`、直接包含 `launcher.c` 或 `main.c` 的测试、Web 资源复制路径，以及 Windows 发布包的源码白名单。当前白名单会排除 `src/third_party/` 之外的嵌套源码；用打包后的源码和 SDK 做一次离线重建，才能确认新目录随包齐全。平台专用测试驱动归入 `tests/platform/<平台>/`，并同步修改 CTest 和工具引用。[Windows 离线重建](../tools/windows-release.md)

## 实施顺序与编译错误处理

1. **记录迁移前基线。** 在 Windows、WSL Linux 和 Emscripten 各用独立构建目录，从仓库根配置并构建现有版本。核对 CTest 注册清单，分别记录构建、测试和窗口结果。Android、macOS、iOS 当前缺少正式应用入口，列为待实现。
2. **先迁目录，再改界面。** 拆分平台调用与程序入口，保持 Windows、Linux 和 Web 的启动与输出位置。跑三个目标的受影响回归，验证 Windows 包离线重建。这样后续可以区分路径遗漏和新增平台问题。
3. **完成桌面与 Web 启动。** Linux 实现目录选择和手输回退，macOS 准备应用包与 Finder 路径策略。Web 接好共用设置与持久化，保留 ZIP 校验、容量限制、旧存档和标签页锁。在 WSL 和浏览器验收。
4. **完成移动启动。** 先用 Android 在本机验证共用触屏界面、单窗口交接和导入失败恢复，再接 iOS 文件选择器和应用包。Android 先编译两个 ABI，再安装 APK 做设备测试。
5. **按提交交接 Apple 验证。** 本机运行适用的完整保留回归。交接同一实现提交的 SHA、构建命令、资源准备步骤和预期检查点，由用户在 macOS 上构建并测试两个 Apple 目标。收到首条错误后立即修复，提供修复后的 SHA 和最小复跑命令，回到同一目标验证。

**每个目标首次具备入口就编译。** 配置、编译、链接或打包一旦失败，在该阶段保留首条有效诊断、目标架构和复现命令，直接修复后以同一工具链重跑。公共代码的修复同时回归已通过的受影响目标。缺 SDK、模拟器或设备时写明缺项，并继续能执行的构建检查。记录中分别标明「已编译」「已运行」「待验证」。

## 验收与交接

| 执行环境 | 操作与通过条件 |
|---|---|
| 本机 Windows | 从新构建目录运行 `settings`、`launcher_controls`、`launcher_window` 和启动资源回归。用 WGC 核对六页、保存、放弃、进入标题。里程碑结束运行完整保留回归及发布包离线重建。 |
| 本机 WSL2 Ubuntu | 已找到登录 shell 中的 CMake、GCC、Ninja、SDL3、X11/XTest、Xvfb 和 xauth。按现有 Linux 命令启用 `BUILD_TESTING`、`FD2SDL_TEST_ORIGINAL` 和 `FD2SDL_REQUIRE_GUI_TESTS`。用 `ctest -N` 核实名单后，以 `--no-tests=error` 跑回归。在 `native_window` 外补启动器专例，用 Xvfb/XTest 验证手输路径、取消、保存重开和进入标题；系统选择器在有桌面服务的会话另验。[Linux 图形测试](../tools/gui-testing.md) |
| 本机 Android Studio | 已找到 SDK、NDK `28.2.13676358`、CMake `3.31.6`、JBR、ADB 和模拟器。新工程用 Gradle Wrapper 运行 `:app:assembleDebug`，检查 APK 中两种 ABI 的本机库。盘点时 `emulator -list-avds` 为空。实施时先查已授权测试设备，否则通过 SDK Manager 补齐系统镜像并创建测试 AVD。用指定设备序列号安装，验证纯触屏选择目录、拒绝或取消后重试、设置保存、进入标题、切后台及冷启动读回。 |
| 本机浏览器 | 激活 emsdk，在独立 Ninja 目录构建并运行 `web_game_data`、`web_game_save`。用回环 HTTP 服务在真实浏览器检查缺件 ZIP、成功启动、画布输入、配置与存档重载、两标签页竞争和临时存储提示。[Web 构建与预览](../tools/platforms.md#web-构建与本地预览) |
| 用户的 Mac | 同一 SHA 建立独立的 macOS、iOS Simulator 和 iPhoneOS 构建目录。macOS 用 Finder 启动并跑适用 CTest。iOS 用模拟器安装、导入并重开，记录 Xcode、SDK、架构和运行目标。有签名及设备时再验真机；分别登记模拟器、设备构建和真机运行。 |

macOS 构建与 CTest、iOS 模拟器安装和 iPhoneOS 编译的复跑命令见 [Apple 构建步骤](../tools/platforms.md#macos-与-ios)。

各端用同一组场景记录结果：首次启动、缺件后重选、取消后旧配置与存档完好、启动进入标题、重开后读回。设备或浏览器另存运行日志与界面证据。图形用例串行，测试使用隔离存档，保留用户静音设置，原版资源仅作只读输入。若公共入口的调整影响片头或游戏输入时序，再对受影响路径做原版对照。
