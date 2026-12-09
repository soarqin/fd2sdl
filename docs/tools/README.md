# 项目工具速查

以下命令从仓库根目录执行。首次配置使用新的构建目录；不要复用以 `src/` 为源码目录的旧缓存。Windows 实际构建配置必须与 CTest 的 `-C` 一致。[跨平台约定](platforms.md)列出工具链、路径和环境变量的差异。

## 常规回归

默认不开启测试。下列测试构建不需要原版资源，覆盖启动与资源边界、存档、输入、战场提交与拒绝路径、准备流程、音频和冷定义。Python 工具回归也通过 CTest 注册。

Windows（PowerShell，MSVC）：

```powershell
cmake -S . -B build/windows-test -A x64 -DBUILD_TESTING=ON
cmake --build build/windows-test --config Debug --parallel
ctest --test-dir build/windows-test -C Debug --output-on-failure --no-tests=error
```

Linux（Bash）：

```bash
cmake -S . -B build/linux-test -DBUILD_TESTING=ON
cmake --build build/linux-test --parallel
ctest --test-dir build/linux-test --output-on-failure --no-tests=error
```

配置时加 `-DFD2SDL_TEST_ORIGINAL=ON` 可注册依赖原版数据的代表用例：标题和动画、回合与战斗、存取档、准备交接、过场及原版资源读取。需要[运行资源](../user-guide.md#游戏资源和启动模式)和 `original_game/START.SAV`；缺文件时 CTest 报未运行，不记为通过。用 `-L original-resources` 只选这组，用 `-LE original-resources` 排除这组。它们运行的是 SDL，不是 DOSBox 对照。

FD2 的 Linux 窗口烟测需要 X11 和 XTest 开发库及 `xvfb-run`、`xauth`。Windows WGC 工具需要 MSVC、Windows SDK 和 C++/WinRT。用 `ctest --test-dir build/linux-test -N` 或 `ctest --test-dir build/windows-test -C Debug -N` 核对清单。需要将图形依赖缺失视为配置错误时，加 `-DFD2SDL_REQUIRE_GUI_TESTS=ON`。[原生窗口测试](gui-testing.md)

### FDPS 原版资源回归

启用 `FDPSSDL_TEST_ORIGINAL` 后，CTest 注册 `fdps_original_resources`。该用例按参照身份核对安装文件与两盘的 `PACK.VFS`，检查 VFS 目录、安装版 MAP/COD 和存档头，并校验两份 LE 程序。CEL 帧及 SAF 图块比对独立解码校验值。用例按介质读取归档 WAV，并检查安装版及两盘 `FIGHT.VFS` 中由 SAF 帧引用的音效。两类音效的 48 kHz 双声道离线输出均逐帧比对。文件缺失、盘序错误或 SHA-256 不符会使测试失败。[参照身份清单](../fdps/reference-identity.json)

`FDPSSDL_ORIGINAL_INSTALL` 默认为 `original_game/fdps`。`FDPSSDL_ORIGINAL_CD1` 和 `FDPSSDL_ORIGINAL_CD2` 为空时，分别使用安装目录下的 `cd1/` 和 `cd2/`。以下示例指定不同位置的安装和光盘目录，光盘目录须包含已提取的 `PACK.VFS`。[双盘资源准备](../fdps/cd-and-audio.md#从双盘镜像准备资源)

```powershell
$discs = (Resolve-Path build/game-data).Path
cmake -S . -B build/windows-fdps-reference -A x64 -DBUILD_TESTING=ON -DFD_BUILD_FD2=OFF -DFD_BUILD_FDPS=ON -DFDPSSDL_TEST_ORIGINAL=ON -DFDPSSDL_ORIGINAL_INSTALL=D:/DOS/FDPS "-DFDPSSDL_ORIGINAL_CD1=$discs/cd1" "-DFDPSSDL_ORIGINAL_CD2=$discs/cd2"
cmake --build build/windows-fdps-reference --config Release --parallel
ctest --test-dir build/windows-fdps-reference -C Release -N -L original-resources
ctest --test-dir build/windows-fdps-reference -C Release -R '^fdps_original_resources$' --output-on-failure --no-tests=error
```

用例只读访问参照资源。单配置生成器省略 `--config Release` 和 `-C Release`。

FDPS 的窗口画面对照在 Windows 使用原版介质和 DOSBox-X 运行取证。按场景设置对应的录制目录后，用 `ctest --test-dir build/windows-fdps-reference -C Release -N -L graphics` 查看窗口用例。常规测试构建仍可运行无窗口的格式、存档和游戏逻辑回归。[FDPS 原版窗口](gui-testing.md#fdps-原版窗口)

### FDPS 战役预设回归

原版「新游戏」只需要安装文件和双盘资源。`start_save`、自定义商店、事件和数值规则保留给自定义战役和回归夹具。测试使用独立的 `fdpssdl.cfg` 与可写存档副本，`FDPSSDL_SAVE_PATH` 可覆盖配置中的写入路径。[自定义战役配置](../fdps/data-formats.md#独立战役预设)

`fdps_campaign_preset` 通过正式命令行入口检查合成双盘战役。用例覆盖回合和到达格事件、离场演出、战前对白、资源缺失和存档写保护，并验证入场 SAF 的第二帧和结局 AFM 的末帧损坏时的报错及修复后重查。有 FFmpeg 时，用例生成两条测试音轨，核对缺轨、损坏音轨和按盘解码。[战役预检](../fdps/data-formats.md#独立战役预设)

### Web 资源与存档回归

在 [Web 构建](platforms.md#web-构建与本地预览)的配置命令中加 `-DBUILD_TESTING=ON`。启用测试时需要 Node.js 22 或更新版本。`web_game_data` 检查目录资源选择、ZIP 解压和 CRC 校验。`web_game_save` 模拟两个标签页争用存档和存储不可用的情况。浏览器启动器回归覆盖目录和 ZIP 导入、刷新恢复、资源替换和保存失败，以及配置保存、存档锁和进入游戏后的键盘输入。

```text
ctest --test-dir build/wasm -N
ctest --test-dir build/wasm --output-on-failure --no-tests=error
```

单独复测浏览器启动器需要 Playwright CLI 和 Chromium。以下命令在本机回环地址打开独立浏览器，静音执行上述检查。ZIP 和截图保留在本机。

```bash
python tests/platform/web/launcher_browser.py build/wasm/web /path/to/game-data.zip build/browser-launcher
```

## 配置与引导回归

原生 `game_zip` 用合成 ZIP 检查根目录、多层子目录、缺件、重复文件、CRC 校验和忽略包内存档。

CTest 为所有用例设置 `FD2SDL_CONFIG=none`。正常运行和手工测试可用 `--no-config` 隔离本机配置。原版对照工具在 SDL 候选的实际命令行加入该参数，在进程收据的 `settings_identity` 记录 `none`。此时采用默认规则，含第 23 章招募和 30 级经验归零修正。涉及这两条分支的对照需要记录所用规则和对应原版字节。专测启动设置时，收据记录所选文件的解析路径及启动前 SHA-256，首次创建的文件其摘要为 `null`。

从已配置的 Windows 测试构建运行以下命令。`settings` 覆盖配置读写、优先级和指向原资源的目录别名。`input` 检查 BIOS 键值和映射共用的按住状态。`gamepad` 用两只 SDL 虚拟手柄验证热插拔、死区、长按和队列。`pacing` 检查默认及自定义等待和新游戏选项。`launcher_controls` 使用 SDL 虚拟设备检查操作与试听。Windows 的 `launcher_window` 使用 WGC 和后台定向输入，检查六页文字、目录选择与取消、保存和放弃，以及从引导进入游戏。同一时间只运行一个原生图形用例。WSL／Linux 的同名用例在独立 Xvfb 内用 xdotool 和带 XCB 的 Pillow 核对标题画面。装有 Zenity 时还会验证目录选择、取消和保存重开。实体手柄的按键布局与手感须单独记录。

```powershell
ctest --test-dir build/windows-test -C Debug -N
ctest --test-dir build/windows-test -C Debug -R '^(settings|input|gamepad|pacing|launcher_controls|launcher_window)$' --output-on-failure --no-tests=error
```

## 定向命令

| 任务 | 入口 |
|---|---|
| 合成存档：校验和、读回、覆写、坏文件拒绝 | `ctest` 加 `-R '^save_synthetic$'` |
| Python 工具回归 | `python -B -m unittest discover -s tools/tests`（Linux 用 `python3`） |
| 检查 FD2 与共用层的源码规范地址 | `python tools/ida/check_src_addresses.py`（Linux 用 `python3`） |
| 从 FD2.EXE 导出冷表、生成 C 定义及核对原字节 | [冷定义工具](static-data.md) |
| 确认原版资源和模拟器配置身份 | [`original_reference.py`](../../tools/original_reference.py)，见[原版参照规范](../formats/original-reference.md) |
| 导出／调试原版 | [IDA 流程](ida.md)、[DOSBox debugger](dosbox-debug.md) |
| Windows x64 本地打包与离线重建 | [Windows Release](windows-release.md) |

已完成的阶段夹具与原验收记录见[历史证据索引](../history.md)。SDL 自测、局部原码、实际 DOSBox 对照和历史继承分别登记。
