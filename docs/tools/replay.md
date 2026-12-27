# 离屏输入回放

改动菜单、输入或战场逻辑时，先跑对应的离屏用例。SDL 端只向本进程的事件队列发键。对照原版时可以直接读取 DOSBox-X 的 VGA 显存和调色板。两端都不需要窗口焦点、桌面截图或系统输入。

| 目的 | CTest 标签 | 何时运行原版 EXE |
|---|---|---|
| 日常 SDL 回归 | `-L '^replay$'` | 不运行。包括已注册的历史标题复核 |
| [用原版显存对照当前 SDL](#原版显存对照) | `-L '^dosbox-replay$'` | 本地缺少匹配记录时自动无窗口采集。每次都重新运行 SDL |
| [只复核历史 WGC 标题录制](#复核本机-dosbox-x-录制) | `-L '^dosbox-reference$'` | 不运行 |
| [统计原版机器码覆盖](#原版机器码覆盖) | `-L '^machine-code$'` | 每次从两份原版 EXE 装载局部例程，按原指令地址去重 |
| [记录原版完整运行](guest-coverage.md) | `tools/guest_coverage/recover.py` | 从介质生成输入，启动 EXE，记录取指、显存和行动结果 |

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

## 原版机器码覆盖

要同时统计原版游玩和下列局部对照，先按[原版游玩取证](guest-coverage.md)补齐存档路线，再把本节的 `coverage-*` 目录交给 `report.py --legacy`。两类证据分别列出，再按同一游戏的地址合并。

缺少旧录制时，使用[从原版介质重建](guest-coverage.md#没有历史存档或录制时)的流程。它单独登记 `original_machine_from_media`。下列归档模式仍会逐项检查旧输入，缺失时不会自动缩小范围。

要找出旧测试还没走过的分支，先在同一构建目录启用两作原版资源测试、已有录制和 `FD_ORIGINAL_COVERAGE`。保留 `FD_DOSBOX_X` 可同时复核原版显存。完整运行时不指定标签，CTest 会把已注册的离屏、历史录制、显存和机器码对照放进同一份报告。

### 输入和运行

使用能导入 Unicorn 2.1.4 的 Python 3.12。先按[运行](#运行)和 [FDPS 原版窗口](gui-testing.md#fdps-原版窗口)配置原版目录、两张光盘及所需录制。下列参数适用于已有的 Windows 构建目录，Bash 下也可用。单配置生成器按实际构建目录调整路径。

```sh
cmake -S . -B build/win -DBUILD_TESTING=ON -DFD2SDL_TEST_ORIGINAL=ON -DFDPSSDL_TEST_ORIGINAL=ON -DFD_ORIGINAL_COVERAGE=ON
cmake --build build/win --config Release --parallel
ctest --test-dir build/win -C Release -N --no-tests=error
ctest --test-dir build/win -C Release --output-on-failure --no-tests=error --output-junit coverage.xml
```

检查清单中是否有 `original_machine_coverage`，以及本机可用的原版录制用例。机器码测试按[输入清单](../../tools/original_cases.py)查找两类只读资料。

| CMake 参数 | 默认目录 | 用途 |
|---|---|---|
| `FD_ORIGINAL_COVERAGE_REFERENCE` | `build/test-artifacts/dosbox-reference` | `fd2/early-stages`、`fd2/stage-opcodes`、`fdps` 下的原版存档、单位表和录制 |
| `FD_ORIGINAL_COVERAGE_RUNS` | `build/test-artifacts/runs` | `fd2-stages-*`、`fd2-checkpoints` 下的配对记录，`fdps-ai-spell13-*` 下的实跑日志及结果档 |

只复查一条失败路径时可直接指定用例。下例假定原版安装目录为 `original_game/fdps`。资料放在其他位置时，用 `--reference`、`--runs` 分别指定上表的两个目录。

```sh
python -B tools/original_coverage.py --bin build/win/Release --fdps original_game/fdps --case fdps-fallen
```

### 旧测试的输入来源

108 项局部对照依赖的存档和实录分散在下列目录。先根据[用例清单](../../tools/original_cases.py)确认需要的输入，再按表中对应章节补采。每段只补缺档或身份失配的部分。按关卡交接顺序生成后续存档，保留分支名和配对记录。

| 需要的证据 | 从哪里开始 |
|---|---|
| FD2 首战行动和回合档 | [空档开局](gui-testing.md#fd2-空档-start-到首战首次保存)、[首次结束回合](gui-testing.md#首次-end-与第-2-回合档)及后续回合 |
| FD2 事件号、触发前存档与结果 | [逐关事件检查点](gui-testing.md#fd2-逐关事件检查点)、[事件格与调度](gui-testing.md#fd2-事件格与调度核对)、[敌军开箱](gui-testing.md#fd2-敌军开箱与奖励背包分支) |
| FD2 入场、结算与手动分支 | [逐关交接](gui-testing.md#fd2-随机调用和逐关交接)、[分支回放](gui-testing.md#fd2-按关卡和分支回放)、[五箱联动](gui-testing.md#fd2-第-25-关五箱联动) |
| FDPS 初始档、回合和末击档 | [原版开局](gui-testing.md#原版空档开局)、[回合事件](gui-testing.md#fdps-回合事件)、[各关过关条件](../fdps/campaign-outcomes.md)及[第 1 关起的窗口步骤](gui-testing.md#第-1-关最后一击) |
| FDPS 道具、资料和角色成长 | [战场道具](gui-testing.md#战场-mp-回复道具)、[单位资料](gui-testing.md#战场单位资料原版参照)、[村落和施法](gui-testing.md#fdps-村落玩家施法与第-27-关分支) |
| FDPS 第 26 关敌方法术 | [地图与决斗两种演出](gui-testing.md#第-26-关首领的-13-号法术)。保留实跑日志和结果存档，按实际追击次数复算 |

新采集的随机结果、目录名或摘要可能与旧版验证器要求不同。先核对该用例的媒体身份、输入与游戏响应。不能把生成的存档改名后当作实录，也不能直接替换摘要。未重建的用例保留为缺失。只需要重测可独立复现的覆盖率时，使用[从原版介质重建](guest-coverage.md#没有历史存档或录制时)的独立入口。

### 怎样核对结果

每次运行在 `build/test-artifacts/runs/coverage-*` 新建一份记录。先看 `summary.json` 的 `passed` 和 `total`。缺档、摘要不符、未观测到原指令、对照失败都会使测试失败。统计时排除失败用例。按用例名查 `case.json` 的命令和文件摘要、`output.log` 的实际结果及 `trace.json` 的地址、指令长度和脚本摘要。缺失输入时按[图形测试流程](gui-testing.md)补采，不能直接导入往期结论。

同一游戏按 LE object 1 的 relbase VA 统计。采样时核对 EIP 和原版重定位后的指令字节，过滤被测试替身跳过的调用。每个地址只计一次。两作各自统计，不能把相同 VA 合并。

- `baseline_instructions` 和 `baseline_bytes` 来自本次重跑的既有校验器。旧窗口或构造存档可提供输入。没有取指记录的截图、流程说明和旧报告不增加计数。
- `new_instructions` 和 `new_bytes` 是新回调、演出前的调用、逐格和倒地对照在上述并集之外增加的地址和字节。`cases` 中的 `added` 标明分组。单独运行 `--case` 时只统计所选集合。
- `instructions` 为不同指令起始地址数，`code_bytes` 为字节区间的并集大小。`identity.size` 是整个可执行对象的大小，包含对齐和数据。两者相除只能表示对象字节覆盖率。
- `entry_tables` 列出各分派表的槽数、独立入口数和未命中槽号。完整运行要求每个已登记入口都有取指证据。FD2 的 30 个胜负槽共享 18 个入口。FDPS 事件 2 只直接执行入口，30 张地图的触发源中没有找到它。

FD2 从旧触发档复查 86 组关卡与事件绑定。82 组在回调返回时对照，另外 4 组由交锋、宝箱、排程和传送用例核对。`0x51b91` 前 85 槽有实际事件，85–89 号空操作槽在 `unused` 中单列。第 26 关回合 255 的边界用例在超出表范围的调用前停止。入场和过关各有 30 个槽，共用 58 个独立入口。44 个入口核对到调用者返回，其余 14 个执行到[明示的交接点](../../tools/verify_fd2_transitions.py)，在记录中查看 `stop_at`。凯拉斯名单先检查默认修正，再在探针进程内关闭该项与原版比较。

FDPS 在 30 张地图逐格核对两种选格查询，另查回合、落点、[倒地事件](../fdps/campaign-outcomes.md#倒地事件)和胜负入口。第 26 关法术 13 按地图、决斗两种演出及追击次数选取不同实录，用原版指令复算各次存档。磁盘、绘制、等待等替身的范围见各校验器。局部指令对照不证明整关自然游玩或每帧画面一致。

## 排查失败与添加步骤

每次运行在 `build/test-artifacts/runs/replay/` 下新建目录。打开 `game.log` 找到第一个不符的帧号。对照 `case.json` 中的脚本、资源摘要、种子、程序摘要和已验证帧。成功后脚本删除临时帧与存档副本。失败时保留现场，`000.rgba` 等文件按行存放，每像素 4 字节，无文件头。

战场步骤在 [field_play_scenarios.py](../../tests/platform/field_play_scenarios.py) 中定义。例如 `field/1/5/22/3=UP` 表示第 1 回合、光标 (5,22)、交互状态 3（命令菜单）时按 ↑。`summary` 表示初选简表，`detail` 表示单位资料。简表保留的键仍由下一次选格读取。标题步骤与原版画面摘要见 [title_replay.py](../../tests/platform/title_replay.py)。

增加场景时，先写清游戏响应和取消后的状态，再添加读键点和步骤。以独立原版记录或已核对的 SDL 行为确定基线，注明适用范围。画面变化时先查输入、资源和实际像素差异，不能直接用失败输出更新基线。
