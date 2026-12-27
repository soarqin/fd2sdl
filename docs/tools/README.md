# 项目工具速查

以下命令从仓库根目录执行。首次配置使用新的构建目录；不要复用以 `src/` 为源码目录的旧缓存。Windows 实际构建配置必须与 CTest 的 `-C` 一致。[跨平台约定](platforms.md)列出工具链、路径和环境变量的差异。

## 常规回归

默认不开启测试。启用 `BUILD_TESTING` 后，日常回归不打开桌面窗口。下列命令无需原版资源，覆盖启动与资源边界、存档、输入、战场提交与拒绝路径、准备流程、音频、冷定义和 Python 工具。复用曾启用实窗的构建目录时，给 CTest 加 `-LE '^graphics$'`。

Windows（PowerShell，MSVC）：

```powershell
cmake -S . -B build/windows-test -A x64 -DBUILD_TESTING=ON
cmake --build build/windows-test --config Debug --parallel
ctest --test-dir build/windows-test -C Debug -N
ctest --test-dir build/windows-test -C Debug --output-on-failure --no-tests=error
```

Linux（Bash）：

```bash
cmake -S . -B build/linux-test -DBUILD_TESTING=ON
cmake --build build/linux-test --parallel
ctest --test-dir build/linux-test -N
ctest --test-dir build/linux-test --output-on-failure --no-tests=error
```

配置时加 `-DFD2SDL_TEST_ORIGINAL=ON` 可测试 FD2 标题和动画、回合与战斗、存取档、准备交接及过场。需要[运行资源](../user-guide.md#游戏资源和启动模式)和 `original_game/START.SAV`。缺文件时 CTest 报未运行，不记为通过。用 `-L original-resources` 选择依赖原版资源的用例，或用 `-LE original-resources` 排除它们。FDPS 资源选项见下文。

### 输入和画面

优先运行[离屏输入回放](replay.md)。启用相应游戏的原版资源测试后，`ctest -L '^replay$'` 覆盖两作标题和 FD2 首战的待机、普攻、击倒及撤销。用 `-L '^dosbox-reference$'` 单独复核已注册的标题录制。两组都不启动 DOSBox。

Windows 上对照原版时，按[原版显存对照](replay.md#原版显存对照)指定 `FD_DOSBOX_X`，用 `-L '^dosbox-replay$'` 选择两作标题和 FD2 首战 FULL 普攻。缺少匹配记录时，脚本在无窗口模式下运行原版 EXE，读取显存和调色板。已有记录时只重跑 SDL，按帧复核。

统计[原版机器码覆盖](replay.md#原版机器码覆盖)时，启用两作原版资源测试和 `FD_ORIGINAL_COVERAGE`。用 `-L '^machine-code$'` 单独重跑指令对照，或不指定标签，将已注册的旧用例和新对照一起运行。截图和存档可以复用，指令地址从本次执行中采集。

从原版 EXE 启动并连续记录取指，见[特殊存档与原版游玩取证](guest-coverage.md)。如果旧录制和构建目录都已丢失，先[从原版介质重建输入](guest-coverage.md#没有历史存档或录制时)。配置时启用 `FD_ORIGINAL_COVERAGE_FROM_MEDIA`，用 `-L '^machine-code-media$'` 运行无需历史录制的局部对照。

验证系统事件、文件选择器、着色器或实际窗口时，配置时加 `-DFD_ENABLE_GUI_TESTS=ON`。需将图形依赖缺失视作配置错误时改用 `-DFD2SDL_REQUIRE_GUI_TESTS=ON`，它也会启用实窗。先用 `-N -L '^graphics$'` 核对注册清单。Windows 使用 WGC 和后台定向输入，Linux 使用独立 Xvfb。[原生窗口测试](gui-testing.md)

### FD2 逐关回放

Windows 启用实窗后，通过 `FD2SDL_STAGE_REFERENCES` 指定本机 DOSBox-X 的胜利、入场、重启、战败或[第 25 关五箱](gui-testing.md#fd2-第-25-关五箱联动)记录。用 `ctest --test-dir build/windows-test -C Release -N -L '^fd2-stage$' --no-tests=error` [核对逐关回放清单](gui-testing.md#fd2-按关卡和分支回放)。用 `--item-chain` [追踪两条路线的物品持有人](gui-testing.md#fd2-第-25-至-29-关交接与两种结局)。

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

FDPS 的标题回放只读安装目录中的 `MISC.VFS`，有匹配记录时还会复核原版画面。Windows 实窗对照需要另外启用窗口测试并按场景设置录制目录。用 `ctest --test-dir build/windows-fdps-reference -C Release -N -L graphics` 查看窗口用例。[FDPS 原版窗口](gui-testing.md#fdps-原版窗口)

### FDPS 战役入口回归

`fdps_original_opening_window` 在独立目录中从空档启动。测试配置含有失效的旧战役字段，仍须经过原版标题、113 页序章和首战。标题「继续」、手工槽、战场系统菜单和错盘重试使用真实活动存档与章间存档。各用例用 `FDPSSDL_SAVE_PATH` 指定可写副本。[空档新游戏](gui-testing.md#原版空档开局) · [双盘存档读写](gui-testing.md#双盘存档读写) · [手工读档](gui-testing.md#标题手工读档)

### Web 资源与存档回归

在 [Web 构建](platforms.md#web-构建与本地预览)的配置命令中加 `-DBUILD_TESTING=ON`。启用测试时需要 Node.js 22 或更新版本。`web_game_data` 检查目录资源选择、ZIP 解压和 CRC 校验。`web_game_save` 模拟两个标签页争用存档和存储不可用的情况。浏览器启动器回归覆盖目录和 ZIP 导入、刷新恢复、资源替换和保存失败，以及配置保存、存档锁和进入游戏后的键盘输入。

```text
ctest --test-dir build/wasm -N
ctest --test-dir build/wasm --output-on-failure --no-tests=error
```

单独复测浏览器启动器需要 Playwright CLI 和 Chromium。以下命令在本机回环地址打开独立浏览器，静音执行上述检查。ZIP 和截图保留在本机。

```bash
python tests/platform/web/launcher_browser.py build/wasm/web /path/to/game-data.zip build/test-artifacts/runs/fd2-web
```

FD2SDL 可用 `--fd2-active-save` 加测战场存档。这项检查还需要 Pillow 和[首存双向互读](gui-testing.md#首存双向互读)留下的三份活动档。按第 0 关第 1 回合光标位置依次提供 (6,14)、(5,14)、(4,14) 的存档。每次读档后向左移一格，在空地菜单保存，三份档须来自同一条路径。脚本先核对校验和、角色缓存和其余字节，只把第一份写入独立浏览器。

```bash
python tests/platform/web/launcher_browser.py build/wasm/web /path/to/game-data.zip build/test-artifacts/runs/fd2-web --fd2-active-save /path/to/initial.SAV /path/to/first.SAV /path/to/second.SAV
```

浏览器用标题画面、战场日志和截图确认读档。第一次进入战场时，另一标签页须无法取得同一存档锁。两次保存都检查确认前的原档和确认后 IndexedDB 内整份 `FD2.SAV` 的 SHA-256。两次之间刷新页面，重新取得存档锁，读回第一次的结果。检查通过后可在本次的 `run-*/active-save.json` 核对存档、ZIP、Wasm 和脚本的摘要。

FDPSSDL 使用自备双盘 ZIP。用例检查导入、损坏 ZIP 替换失败后保留上次导入、刷新和新开标签页恢复，以及从设置返回标题。一个标签页运行时，另一个同源标签页无法同时挂载存档。刷新后可重新取得存档锁。用例在设置中将主音量从 100 降至 99，保存并刷新，再降至 98。两次保存均核对 IndexedDB 中 FDPSSDL 专用数据库的配置内容。加上 `--fdps-prologue` 后，用例在标题选择「新游戏」，将第一段对白的完整 640×400 浏览器画面与本机 DOSBox-X 录制逐像素核对。成功时保留标题、匹配的对白画面及摘要。[序章录制方法](gui-testing.md#原版空档开局)

```bash
python tests/platform/web/launcher_browser.py build/wasm/web-fdps build/fdps-game.zip build/test-artifacts/runs/fdps-web --fdps-prologue build/test-artifacts/dosbox-reference/fdps/prologue-dialogue-through-85
```

加上 `--fdps-active-save` 可验证战场活动槽。用例把起始档写入隔离的浏览器，再从标题选择「继续」。两次通过战场菜单写档，中间刷新一次，并核对 IndexedDB 中两份完整存档的 SHA-256。结果目录保留存档摘要、战场及确认画面。

- 使用 `attack/fixture.sav` 时，首战光标依次右移到 (17,16) 和 (18,16)。[原版普攻回归](gui-testing.md#原版首战普攻)
- 使用 `cd2-field/dos/FDE.SAV` 时，两次均从 CD1 标题自动进入 CD2 的关卡 18，光标依次下移到 (10,7) 和 (10,8)。[原版关卡 18 战场](gui-testing.md#原版关卡-18-战场)

```bash
python tests/platform/web/launcher_browser.py build/wasm/web-fdps build/fdps-game.zip build/test-artifacts/runs/fdps-web --fdps-active-save build/test-artifacts/dosbox-reference/fdps/attack/fixture.sav
python tests/platform/web/launcher_browser.py build/wasm/web-fdps build/fdps-game.zip build/test-artifacts/runs/fdps-web --fdps-active-save build/test-artifacts/dosbox-reference/fdps/cd2-field/dos/FDE.SAV
```

## 配置与引导回归

原生 `game_zip` 用合成 ZIP 检查根目录、多层子目录、缺件、重复文件、CRC 校验和忽略包内存档。

CTest 为所有用例设置 `FD2SDL_CONFIG=none`。正常运行和手工测试可用 `--no-config` 隔离本机配置。原版对照工具在 SDL 候选的实际命令行加入该参数，在进程收据的 `settings_identity` 记录 `none`。此时采用默认规则，含第 23 章招募和 30 级经验归零修正。涉及这两条分支的对照需要记录所用规则和对应原版字节。专测启动设置时，收据记录所选文件的解析路径及启动前 SHA-256，首次创建的文件其摘要为 `null`。

从已配置的 Windows 测试构建运行以下命令。`settings` 覆盖配置读写、优先级和指向原资源的目录别名。`input` 检查 BIOS 键值和映射共用的按住状态。`gamepad` 用两只 SDL 虚拟手柄验证热插拔、死区、长按和队列。`pacing` 检查默认及自定义等待和新游戏选项。`launcher_controls` 使用 SDL 虚拟设备检查操作与试听。Windows 的 `launcher_window` 使用 WGC 和后台定向输入，检查六页文字、目录选择与取消、保存和放弃，以及从引导进入游戏。同一时间只运行一个原生图形用例。WSL／Linux 的同名用例在独立 Xvfb 内用 xdotool 和带 XCB 的 Pillow 核对标题画面。装有 Zenity 时还会验证目录选择、取消和保存重开。实体手柄的按键布局与手感须单独记录。

```powershell
ctest --test-dir build/windows-test -C Debug -N
ctest --test-dir build/windows-test -C Debug -R '^(settings|input|gamepad|pacing|launcher_controls)$' --output-on-failure --no-tests=error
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
