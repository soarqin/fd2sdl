# 离屏输入回放

改动菜单、输入或战场逻辑时，先跑对应的离屏用例。SDL 端只向本进程的事件队列发键。对照原版时可以直接读取 DOSBox-X 的 VGA 显存和调色板。两端都不需要窗口焦点、桌面截图或系统输入。

| 目的 | CTest 标签 | 何时运行原版 EXE |
|---|---|---|
| 日常 SDL 回归 | `-L '^replay$'` | 不运行。包括已注册的历史标题复核 |
| [用原版显存对照当前 SDL](#原版显存对照) | `-L '^dosbox-replay$'` | 本地缺少匹配记录时自动无窗口采集。每次都重新运行 SDL |
| [只复核历史 WGC 标题录制](#复核本机-dosbox-x-录制) | `-L '^dosbox-reference$'` | 不运行 |

## 运行

从仓库根目录执行。FD2 需要[原版资源](../user-guide.md#游戏资源和启动模式)和 `original_game/START.SAV`。初次配置使用新构建目录。下例只构建回放程序。

Windows PowerShell

```powershell
cmake -S . -B build/windows-replay -A x64 -DBUILD_TESTING=ON -DFD2SDL_TEST_ORIGINAL=ON
cmake --build build/windows-replay --config Release --target fd2_replay_test --parallel
ctest --test-dir build/windows-replay -C Release -N -L '^replay$' --no-tests=error
ctest --test-dir build/windows-replay -C Release -L '^replay$' --output-on-failure --no-tests=error
```

Linux Bash

```bash
cmake -S . -B build/linux-replay -DBUILD_TESTING=ON -DFD2SDL_TEST_ORIGINAL=ON
cmake --build build/linux-replay --target fd2_replay_test --parallel
ctest --test-dir build/linux-replay -N -L '^replay$' --no-tests=error
ctest --test-dir build/linux-replay -L '^replay$' --output-on-failure --no-tests=error
```

FDPS 使用[原版资源测试配置](README.md#fdps-原版资源回归)。启用 `-DFDPSSDL_TEST_ORIGINAL=ON`，指定 `FDPSSDL_ORIGINAL_INSTALL`，构建 `fdps_launcher_test`。只跑标题时安装目录中有 `MISC.VFS` 即可。若两作都启用了原版资源，构建时用 `--target fd2_replay_test fdps_launcher_test`。

在同一构建目录定向复测，把 `-L '^replay$'` 换成 `-R '^fd2_cancel_replay$'` 等完整用例名。加 `--repeat until-fail:3` 可连续跑三轮，遇到失败就停止重复该用例。

## 判据

| 用例 | 输入与检查点 |
|---|---|
| `fd2_title_replay` | 用 `START.SAV` 副本显示三项标题。依次按 ↓、↑、↑、↓、Esc，核对初始画面、回绕和取消后的选中行 |
| `fdps_title_replay` | 从空档标题回绕到末项再回到首项。检查禁用的「继续」不响应 Enter 和空格，Esc 不改变选择 |
| `fd2_wait_replay` | 第 0 关移动后待机，再确认已行动单位。其余三人待机后，检查敌方行动和第 2 回合的 4 个可行动单位 |
| `fd2_attack_replay` | 种子 `0x7a18`，光标自动定位到 (3,22)。攻击造成 21 点伤害，目标余 7 HP。等经验提示关闭后再查看攻击者 |
| `fd2_lethal_replay` | 种子 496，同一路线两击合计 28 点伤害。目标 HP 归零并隐藏 |
| `fd2_cancel_replay` | 移至 (7,21)，从命令菜单撤销并退出选格。单位 0 回到 (7,20)，无人选中，仍有 4 人可行动，未提交动作 |

回放借鉴 [pcrecomp 的输入回放](https://github.com/sp00nznet/pcrecomp/blob/8dc55109ce1fc0e03fd4e2903910a2e1ce5688c7/runtime/replay/replay.h)。这里的帧号从 0 开始，每到一次可读键的游戏状态就推进一帧。驱动保存已绘制的 320×200 RGBA 画面，核对位置后再向 SDL 队列投递按下和松开事件。位置不符就停止发键。`END` 发送退出事件，必须由游戏正常处理。顺序、游戏响应、画面和退出结果分别核对。脚本超时只用于终止卡住的进程。

两作只初始化 SDL 事件系统，软件渲染器直接写入 320×200 的内存表面，不创建窗口。初始化、取帧和退出时都检查视频子系统未启动、渲染器没有关联窗口。成功退出时，`game.log` 中须有一条 `offscreen video=0 window=0`。

FD2 测试从 BIOS 第 1 个 tick、虚拟时间 0 开始，按正式等待请求推进时间，保留原有读键、计时和随机数调用顺序。FDPS 直接绘制标题并走正式输入映射。测试程序使用默认设置，跳过片头，不连接实体手柄。交付程序不编入回放入口。

标题按高亮行核对原版画面的 SHA-256。FD2 首战的基线来自同一组固定时钟的 SDL 回放。每帧先取 SHA-256，再按帧序拼接二进制摘要，计算整段摘要。首战基线只能发现移植版回归。音频、真实等待时长、系统焦点、文件选择器、着色器和窗口输出另按[原生窗口流程](gui-testing.md)验证。

## 原版显存对照

在 Windows x64 上使用 MSVC、Windows SDK、Python 3.10 或更高版本和 Pillow。使用[锁定的 DOSBox-X 2026.10.01 SDL2 版与用户配置](../formats/original-reference.md#dosbox-配置证据)。无需重新编译模拟器。此组独立于 `FD_ENABLE_GUI_TESTS`。不指定 `FD_DOSBOX_X` 就不注册。

下面的 PowerShell 示例假定 FD2 数据位于 `original_game/`，FDPS 安装在 `D:/DOS/FDPS`。将路径改为本机只读输入。若 FD2 在另一工作树，给配置命令加 `-DFD2SDL_REPLAY_ORIGINAL=原版目录`，它仅影响 FD2 离屏回放。

```powershell
$b = 'build/windows-dosbox'
$dos = (Resolve-Path 'build/test-artifacts/tools/dosbox-x-2026.10.01/bin/x64/Release SDL2/dosbox-x.exe').Path
cmake -S . -B $b -A x64 -DBUILD_TESTING=ON -DFD_ENABLE_GUI_TESTS=OFF `
  -DFD2SDL_TEST_ORIGINAL=ON -DFDPSSDL_TEST_ORIGINAL=ON "-DFD_DOSBOX_X=$dos" `
  -DFDPSSDL_ORIGINAL_INSTALL=D:/DOS/FDPS -DFDPSSDL_DOSBOX_CD1_CUE=D:/DOS/FDPS/CD/FDPS1.cue
cmake --build $b --config Release --target fd2_replay_test fdps_launcher_test --parallel
ctest --test-dir $b -C Release -N -L '^dosbox-replay$' --no-tests=error
ctest --test-dir $b -C Release -L '^dosbox-replay$' -V --no-tests=error
```

单独测试一款游戏时只打开该游戏的原版资源选项，构建对应目标。两作均启用时应列出 4 项。要单跑首战，用 `-R '^fd2_physical_dosbox_replay$'` 替换标签筛选。要停止注册，重新配置时传入 `-DFD_DOSBOX_X:FILEPATH=`。

| 用例 | 初始条件和判据 |
|---|---|
| `fd2_title_dosbox_replay` | 用本机 `FD2.SAV` 副本显示三项标题。两端按相同顺序回绕和取消，逐像素比较 6 帧 |
| `fdps_title_empty_dosbox_replay` | 用安装目录副本和 CD1，复制时排除 `FDE.SAV`。比较 10 帧，包含禁用「继续」上的 Enter、空格、Esc 和随后返回首项 |
| `fdps_title_saved_dosbox_replay` | 使用[已登记的存档和 CD1](../fdps/reference-identity.json)，比较 5 帧。CUE 与同目录 BIN 都须匹配 |
| `fd2_physical_dosbox_replay` | 从 `START.SAV` 构造既有的 `physical-full-hit` 存档。原版从标题续玩，SDL 直接读入相同存档。检查选人、零步移动、攻击菜单、目标、经验消息 488 和返回选格 |

### 怎样读帧和投键

[驱动脚本](../../tests/platform/windows/dosbox_replay.py)在 Windows Job 内串行启动隔离副本。它用 [`-silent`](https://github.com/joncampbell123/dosbox-x/blob/b6abbd5980a885f5f310a4088c59a8688d1b116c/src/gui/sdlmain.cpp#L7546-L7553)、`-noconsole`、虚拟音视频驱动和 `nosound=true`，不改用户配置、音量或显示状态。脚本校验回连归属本轮模拟器 PID，检查可见窗口和实际驱动日志。按下与释放扫描码只送到[模拟器的键盘控制器](https://github.com/joncampbell123/dosbox-x/blob/b6abbd5980a885f5f310a4088c59a8688d1b116c/src/hardware/keyboard.cpp#L659-L662)。结束时请求模拟器退出并等待，强制清理不计通过。

[取帧脚本](../../tests/platform/windows/dosbox_vga.py)核对 VGA 模式、页起点、扫描行、调色板和取址方式。在 BIOS 实模式读取 `A000:0000`，在保护模式重新验证平坦数据段。每个 `.vga` 文件依次保存 768 字节的 6 位 RGB 调色板和 64,000 字节的索引。通道按 `(v << 2) | (v >> 4)` 展开。寄存器或调色板在采样前后不一致时丢弃该次采样。标题连续两次取得相同的目标帧才投下一键。超时即停止，不盲发按键。

[首战对照](../../tests/platform/windows/dosbox_physical.py)按原版资源辨认菜单与 FIGANI 姿态。SDL 端用固定种子 `0x7a18`，从确认目标开始保留每次软件渲染提交，直至再次可读键。原版按实际游戏进度采样，采样数会变化。每个辨认出的动作样本和经验提示都须在 SDL 序列中按顺序找到完整相同的 320×200 画面，必须覆盖出招和命中。原版进关会重建副本的 `FD2.TMP`，详见[地图角色帧源和运行期缓存](../formats/data-formats.md)第 3.3 节。存档和原始目录保持不变。此项不验证未采到的动画帧、真实时长、音效或宿主窗口。

### 查看结果和处理失败

- `ctest -V` 输出 `capture` 或 `reuse`。原版记录按资源、存档、模拟器、配置和步骤保存在 `build/test-artifacts/dosbox-reference/guest-vga/`。同一组输入复用记录。无需旧 WGC 资料。
- 每轮在 `build/test-artifacts/runs/replay/` 生成 SDL 的 `game.log` 和 `case.json`。查看 `dosbox_live` 判断本轮是否确实运行了原版。沿 `guest_reference` 查看原版 `report.json`、配置、运行日志、输入回执和显存帧。首战的 `pairs` 列出原版样本与 SDL 提交帧的对应关系。
- 原版身份不符、回连归属不符、截图缺失、画面不匹配或未正常退出都会报错。保留失败目录和原有证据，检查第一个未通过的状态。缺少匹配目录时会新采集，已有目录损坏时停止，不覆盖原件，也不切换到前台。

## 复核本机 DOSBox-X 录制

以下用例另需 Pillow。复用同介质、夹具、模拟器设置及输入的原版记录，保留各目录的 `dosbox.conf`。目录以 `build/test-artifacts/dosbox-reference/` 为基准。复核时读取原版收据和 WGC 截图，不启动模拟器，不使用历史 SDL 截图作期望值。

| 用例 | CMake 选项 | 对应记录 |
|---|---|---|
| `fd2_title_reference_replay` | `FD2SDL_TITLE_REFERENCE`，需显式指定 | `fd2/title-menu/` 的 `comparison.json` 和 6 张 `original-*.png`。本机 `FD2.SAV` 必须匹配收据 |
| `fdps_title_empty_reference_replay` | `FDPSSDL_ORIGINAL_TITLE_EMPTY_RECORDING` | `fdps/title-empty-save/` 的 9 张原版画面。最后两次 ↑ 之间的中间帧只按高亮行复核 |
| `fdps_title_reference_replay` | `FDPSSDL_ORIGINAL_TITLE_SAVE_RECORDING` | `fdps/title-with-save/` 的 5 张原版画面及 `dos/FDE.SAV` |

FDPS 默认从表中目录查找 `SHA256SUMS`，有清单才注册对应记录。用例核对清单、`report.json`、菜单状态、资源和输入回执。以下命令为上面的 FD2 构建添加录制。配置后检查实际用例名，不能把其他用例通过计作缺项通过。

```powershell
cmake -S . -B build/windows-replay -DFD2SDL_TITLE_REFERENCE=build/test-artifacts/dosbox-reference/fd2/title-menu
ctest --test-dir build/windows-replay -C Release -N -L '^dosbox-reference$' --no-tests=error
ctest --test-dir build/windows-replay -C Release -L '^dosbox-reference$' --output-on-failure --no-tests=error
```

缺少历史录制时，可直接做[原版显存对照](#原版显存对照)。若要补采实际窗口输出，按[标题与自然开场对照](gui-testing.md#标题与自然开场对照)或 [FDPS 原版窗口](gui-testing.md#fdps-原版窗口)单独取证。

## 排查失败与添加步骤

每次运行在 `build/test-artifacts/runs/replay/` 下新建目录。打开 `game.log` 找到第一个不符的帧号。对照 `case.json` 中的脚本、资源摘要、种子、程序摘要和已验证帧。成功后脚本删除临时帧与存档副本。失败时保留现场，`000.rgba` 等文件按行存放，每像素 4 字节，无文件头。

战场步骤在 [field_play_scenarios.py](../../tests/platform/field_play_scenarios.py) 中定义。例如 `field/1/5/22/3=UP` 表示第 1 回合、光标 (5,22)、交互状态 3（命令菜单）时按 ↑。`summary` 表示初选简表，`detail` 表示单位资料。简表保留的键仍由下一次选格读取。标题步骤与原版画面摘要见 [title_replay.py](../../tests/platform/title_replay.py)。

增加场景时，先写清游戏响应和取消后的状态，再添加读键点和步骤。以独立原版记录或已核对的 SDL 行为确定基线，注明适用范围。画面变化时先查输入、资源和实际像素差异，不能直接用失败输出更新基线。
