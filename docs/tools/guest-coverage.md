# 特殊存档与原版游玩取证

要了解原版实际运行了哪些指令，先跑原版，复核取指记录，再用同一批存档做 SDL 对照。[DOSBox-X 逐帧回放](replay.md#原版显存对照)仍可独立运行。下面的连续取指使用 DOSBox 0.74-3 normal 解释器。两者的模拟器、时钟和证据目录各自独立。

## 2026-12-27 覆盖基线

这次测量使用以 `657eb01` 为起点的工作树。FDPS 修复见 `a8cf907`，取证与重建工具见 `f98fa89`，去掉本机玩家存档依赖的修改见 `63745b9`，按路线复用记录和四条输入修正见 `a0ef625`。原版程序在 WSL 中运行，SDL 在 Windows x64 Release 中运行。下表的字节分母取整个 LE 对象 1。每个地址无论运行多少次只计一次，重叠的指令字节也只计一次。

### 使用历史输入的测量

| 范围 | FD2 | FDPS |
|---|---:|---:|
| 对象 1 大小 | 257,833 字节 | 293,984 字节 |
| 旧测试的局部原指令对照 | 42,194 字节，16.365% | 33,599 字节，11.429% |
| 原版完整进程 | 157,984 字节，61.274% | 169,965 字节，57.814% |
| 两者并集 | 162,357 字节，62.970% | 177,183 字节，60.270% |
| 完整进程的不同取指地址 | 47,111 | 53,672 |
| 合并后的不同取指地址 | 48,345 | 55,748 |
| 合并后命中的 IDA 指令起点 | 48,333 / 76,605 | 55,737 / 89,408 |
| 运行库起点前的 IDA 指令，完整进程 | 38,358 / 45,724，83.890% | 44,999 / 54,658，82.328% |
| 运行库起点前的 IDA 指令，合并 | 39,579 / 45,724，86.561% | 47,057 / 54,658，86.094% |
| 运行库起点后的 IDA 指令，合并 | 28.348% | 24.978% |

**两作的整个对象均未达到 80%。** 分段位置分别是 FD2 的 `watcom_stack_check @0x3702f` 和 FDPS 的 `abs @0x3d364`。这只用于定位未覆盖区域。没有排除任何未证明不可达的代码。

原版有效运行分别为 233 和 191 次，累计模拟时钟约 396 分钟，包含冷启动、菜单和等待。另有 23 次试跑因记录不完整、未命中要求的入口或停在换盘提示而剔除。两作的 85、50 个事件入口及各 30 个胜利入口均有原版取指记录。FD2 的 30 个入场槽指向 28 个不同入口，30 个结果判定槽指向 18 个不同入口，全部命中。额外 5 个未使用槽仅有局部执行证据。FDPS 的事件 2 需人工改写掉落编号。入口覆盖不能证明全部分支或自然通关。

局部对照复核了 FD2 的 60 项和 FDPS 的 48 项。Windows 另有 306 项保留回归通过，无跳过。其中 4 项复用了 DOSBox-X 显存记录。未新增 WGC 实窗验证，也未验证其他平台的移植版。FD2 的 30 个关卡各有一帧与 SDL 全图相同。FDPS 通过了 7 项[倒地事件](../fdps/campaign-outcomes.md#倒地事件)对照。第 5、26、29 关的单位数分别从 29 增至 36、从 37 增至 67、从 13 增至 14。第 5、26 关新增单位的 45、201 个差异字节均落在原版构造函数没有写入的偏移 40 至 48 内。

### 从原版介质重建的测量

从自备介质构造特殊存档，重新实跑 FD2 的 233 条和 FDPS 的 191 条路线，累计模拟时钟约 404 分钟。最终复核时，工具核验并复用了其中 423 条，只补跑最后一条道具路线。`--complete` 验收通过，事件、判定、入场和胜利表的有效入口全部命中。这里的局部对照只用不依赖旧录制的 33 项 FD2 和 4 项 FDPS 检查。

| 范围 | FD2 | FDPS |
|---|---:|---:|
| 原版完整进程 | 158,017 字节，61.287% | 171,025 字节，58.175% |
| 完整进程的不同取指地址 | 47,118 | 53,994 |
| 局部原指令对照 | 36,636 字节，14.209% | 17,217 字节，5.856% |
| 两者并集 | 160,370 字节，62.199% | 174,215 字节，59.260% |
| 运行库起点前的 IDA 指令，完整进程 | 38,365 / 45,724，83.906% | 45,306 / 54,658，82.890% |
| 运行库起点前的 IDA 指令，合并 | 39,004 / 45,724，85.303% | 46,197 / 54,658，84.520% |

只比两次完整进程的地址集合，FD2 重现了首次的全部地址，另命中 7 个。FDPS 有 204 个地址只在首次命中，526 个只在重建后命中。相同路线仍可能出现按键响应和随机结果的差异。应分别保存各次的实际取指集合。

同一批重建存档完成了 37 组 SDL 对照。FD2 的 30 关均找到整帧一致的战场画面，FDPS 的 7 组倒地事件通过了状态核对。复算包也通过了独立校验。Windows 工具回归通过 441 项，另有 5 项 FD2 离屏回放通过。

### 两次测量的并集

把两次已复核的 `*-merged.tsv` 按游戏和地址去重，得到下表。它包含两次原版运行及局部对照的全部实测地址。仅有原版介质时，应使用上一节的结果作为复现参照。

| 范围 | FD2 | FDPS |
|---|---:|---:|
| 不同取指地址 | 48,352 | 55,854 |
| 整个对象 1 | 162,390 / 257,833 字节，62.983% | 177,569 / 293,984 字节，60.401% |
| 运行库起点前的 IDA 指令 | 39,586 / 45,724，86.576% | 47,163 / 54,658，86.287% |

在 Bash 中将 `oldAudit` 和 `newAudit` 分别设为[复核工具](#复核并合并)生成的两个目录。以下命令核对可执行文件身份和重叠地址的指令长度，再复算取指地址数和字节并集。

```bash
python3 -B - "$oldAudit" "$newAudit" <<'PY'
from pathlib import Path
import json, sys

def read(folder, game):
    summary = json.loads((folder / "summary.json").read_bytes())[game]
    lines = (folder / f"{game}-merged.tsv").read_text().splitlines()[1:]
    sizes = {int(a, 16): int(n) for a, n in (line.split() for line in lines)}
    assert len(sizes) == summary["merged"]["instructions"]
    return summary["identity"], sizes

for game in ("fd2", "fdps"):
    identity, old = read(Path(sys.argv[1]), game)
    other, new = read(Path(sys.argv[2]), game)
    assert identity == other and all(old[a] == new[a] for a in old.keys() & new.keys())
    sizes = old | new
    covered = {b for a, n in sizes.items() for b in range(a, a + n)}
    print(game, len(sizes), len(covered), f'{100 * len(covered) / identity["size"]:.3f}%')
PY
```

## 没有历史存档或录制时

即使整个 `build/` 目录丢失，也可以用仓库内的[场景定义](../../tools/guest_coverage/scenarios/)和玩家自备的原版文件重新取证。新跑的结果有独立身份。旧窗口截图、当时的随机数、未初始化的堆字节及进程时间线无法从源码逐字节还原。需要这些证据的旧验证器仍要求[重新采集](gui-testing.md)，不会自动改判通过。

### 1. 准备介质和依赖

从仓库根目录运行。按 [FD2 参照](../formats/original-reference.md)准备 `original_game/`，按 [FDPS 参照](../fdps/reference-identity.json)准备安装目录和 `CD/FDPS1.cue`、`CD/FDPS1.bin`、`CD/FDPS2.cue`、`CD/FDPS2.bin`。此流程不需要玩家的 `FD2.SAV` 或 `FDE.SAV`，请保留现有存档。历史实录模式仍按当时的身份清单核对输入。

示例使用同一台电脑的 PowerShell 和 WSL，`D:/DOS/FDPS` 与 `/mnt/d/DOS/FDPS` 表示同一目录。原版安装文件保持只读。Windows 需要[常规构建环境](README.md#常规回归)和 SDL3。两边均使用 Python 3.12、Capstone 5.0.7 和 Unicorn 2.1.4。Pillow 在 Windows 使用 10.4.0，在 WSL 使用 12.3.0。

WSL 需要 C/C++ 构建工具、curl、dpkg-deb 和 SDL 1.2 兼容运行库。本机验证使用 Ubuntu 24.04 和 `libsdl1.2debian` 1.2.68-2。源码路径不要含空格。[构建脚本](../../tools/guest_coverage/build.sh)在项目构建目录下载并校验固定版本的 DOSBox 源码和 SDL 头文件。离线重建时提前将校验匹配的 `dosbox.tar.gz` 和 `sdl.deb` 放入 `build/test-artifacts/runs/original-pc/sources/`。

### 2. 构造存档并运行原版

```bash
export PYTHONDONTWRITEBYTECODE=1 FDPS_INSTALL=/mnt/d/DOS/FDPS
bash tools/guest_coverage/build.sh
python3 -B tools/guest_coverage/recover.py --check
python3 -B tools/guest_coverage/recover.py
```

`--check` 只在内存中构造输入。去掉该选项后才会取指，结果在 `build/test-artifacts/dosbox-reference/recovered-pc/`。可先用 `--quick` 复测 43 条路线，或用 `--game fdps --case settled-26` 单独检查一条。补齐全量时会复用当前配方、介质、模拟器和文件摘要均相同的成功记录。

若只丢失了部分文件，先查看报错指向的单例目录。保留故障现场，将该目录移到本次运行的独立备份目录，再按上例指定路线补录。更换模拟器时另存整批旧记录。只修改某条路线时，保留其他用例。补录后重新统计和比对。

每条路线分别核对输入定义、生成存档的摘要、按键时序、画面、执行环境和必经入口。兼容 `63745b9` 的整份清单摘要时，仍要从当前介质重建该条存档，并逐项核对实际输入。仅有文件名或旧报告中的成功标志不能复用。

[构造工具](../../tools/guest_coverage/recover.py)通过[原版构造器](../../tools/guest_coverage/templates.py)生成单位。FD2 从 `FDFIELD.DAT` 读取关卡与位置，执行 `0x10c50` 和 `0x112a5`。FDPS 从 `FIELD.VFS`、`FIELD1.VFS` 和 `MISC.VFS` 读取地图、位置、地形及数值表，以固定坐标运行 `0x23830` 和 `0x232b0`。主角按新游戏入口 `0x20e9e` 的调用方式执行 `sub_23BC0 @0x23bc0`，传入角色 0。名册、战场人数、回合、触发格和命令均由输入定义决定，未用区从零初始化。工具重算校验和并使用原版存档格式编码。

| 定义 | 修改方法 |
|---|---|
| `units` | `m5.12` 表示第 5 关模板 12，`hero0` 表示主角。以模板或前面定义的单位为基础，按字段指定差异。背包用槽号索引，`+5` 是已装备的物品 5，`null` 表示空槽 |
| `parties`、`formations` | 分别定义持久名册和出战列表。可继承前面的同类列表并替换指定单位 |
| `routes` | 选择地图、回合、镜头、光标、队伍、盘片和时钟。可改回合槽、地图标志、道具与掉落。关卡编号从 0 开始 |
| `keys`、`require` | 空格分隔命令，`e*3` 连按三次确认，`1500` 等待 1,500 毫秒，`left/75/800` 按住 75 毫秒后松开并等待 800 毫秒。`require` 列出必须取指的 LE 地址 |

恢复验证核对了 9,919 条 FD2 和 9,585 条 FDPS 单位与名册记录。对继续游戏的路线，地图前缀、地图标志和存档头均与原输入一致。单位只比较参与测试的字段，排除空物品槽的物品号、名册里无效的位置和策略、读档重建的缓存及未写入的字节。FDPS 三条玩家记录的队员策略参数和目标字节也从零初始化。另在不含存档的安装副本中构造全部 191 条 FDPS 路线，得到的输入与保留本机存档时逐字节相同。

读档成功后还要核对必经入口。FD2 的 `victory-03` 曾在定位队员后过早按下确认，光标跳到下一名队员。延长定位后的等待，要求执行 `0x231bc` 并检查第 4 关交接。FDPS 的 `arrive-16` 和 `arrive-37` 在向下移动时也曾漏过确认。延长按键和松开后的等待后，分别命中 `0x378a0` 和 `0x38e60`，单位数从 16 增至 26、从 53 增至 71。未命中入口的现场不计入最终覆盖。

FDPS 的 `field-story-a` 曾在输入错位后进入退出菜单。增加开场等待，调整移动、确认和对白翻页的间隔后，原版道具处理 `0x262a0`、对白相关的 `0x205b0` 和 `0x20820` 各命中 5 次。该路线要求三个入口均有记录。完整的逐道具状态对照仍使用[战场条件道具实录](gui-testing.md#战场条件道具)。

### 3. 构建移植版并运行局部对照

PowerShell 下执行以下命令。如果 SDL3 安装在自定义位置，配置时加上 `-DSDL3_DIR`。确保 CMake 选用安装了上述依赖的 Python。

```powershell
$psInstall = 'D:/DOS/FDPS'
$b = 'build/win-media'
cmake -S . -B $b -A x64 -DBUILD_TESTING=ON -DFD2SDL_TEST_ORIGINAL=ON -DFDPSSDL_TEST_ORIGINAL=ON "-DFDPSSDL_ORIGINAL_INSTALL=$psInstall" -DFD_ORIGINAL_COVERAGE_FROM_MEDIA=ON
cmake --build $b --config Release --target fd_original_probes fd2_replay_test --parallel
ctest --test-dir $b -C Release -N -L '^machine-code-media$' --no-tests=error
ctest --test-dir $b -C Release -V -L '^machine-code-media$' --no-tests=error
```

`original_machine_from_media` 使用 `original_coverage.py --from-media`，从原版介质运行 33 项 FD2 和 4 项 FDPS 检查，包括 82 个 FD2 事件回调的状态对照和 FDPS 新增单位写入跟踪。它与依赖历史录制的 108 项套件分开登记。不要把两套的通过数相加。若要复核历史套件，按[旧测试的输入来源](#旧测试的输入来源)补录后运行。

### 4. 复核并比对

把 `$local` 换成上一步 CTest 打印的 `coverage-*` 目录，把 `$audit` 换成 `report.py` 打印的 `audit-*` 目录。逐步检查退出码。下例验收全量原版路线。若只跑了 `--quick`，去掉 `--complete`。`--complete` 要求两作的全部路线和有效入口都有取指记录。局部对照数量单独核对 `$local/summary.json`。需要统计静态指令时先[导出指令表](#从原版-exe-导出指令表)，并在统计和打包两步追加 `--ida $dir`。

```powershell
$local = 'build/test-artifacts/runs/coverage-xxxx'
$guest = 'build/test-artifacts/dosbox-reference/recovered-pc'
python -B tools/guest_coverage/report.py --fdps $psInstall --reference $guest --legacy $local --complete
$audit = 'build/test-artifacts/runs/original-pc/audit-xxxx'
python -B tools/guest_coverage/compare.py $audit --bin "$b/Release" --fdps $psInstall --recovered
```

如需离线复算包，把 `$comparison` 换成上一步打印的 `compare-*` 目录。若统计时提供了 `--ida` 或多份 `--legacy`，打包也要传入相同参数。复核包只包含地址、长度、摘要、比较结果和复算脚本，不含游戏文件、截图或存档。

```powershell
$comparison = 'build/test-artifacts/runs/original-pc/compare-xxxx'
python -B tools/guest_coverage/bundle.py --audit $audit --comparison $comparison --legacy $local --fdps $psInstall --recovered
python -B tools/guest_coverage/bundle.py --verify build/test-artifacts/runs/original-pc/bundle-xxxx/coverage.zip
```

## 从原版 EXE 导出指令表

只统计对象字节和入口时可跳过这一步。要复核 IDA 指令分母，可从两份原始 EXE 生成。按 [IDA 环境](ida.md#环境)准备 IDA Pro 9.5、`$env:IDADIR` 和 `$idaSkill`。在单独的 PowerShell 会话中设置前文的 `$psInstall`。下例用本轮短路径缓存，避免 Windows 下展开路径过长或跨盘写入。退出该会话后，将打印的完整路径赋给统计会话中的 `$dir`。

```powershell
$stamp = python -B -c "from datetime import datetime; print(datetime.now().strftime('%Y%m%d_%H%M%S_%f'))"
$dir = (New-Item -ItemType Directory "build/test-artifacts/runs/ida-domain-$stamp").FullName
Copy-Item -LiteralPath tools/guest_coverage/ida_export.py -Destination $dir
$env:FD_EVIDENCE = $dir
$cache = (New-Item -ItemType Directory "build/test-artifacts/runs/i-$(Get-Random)").FullName
$env:TEMP = $env:TMP = $env:TMPDIR = $cache
$env:UV_CACHE_DIR = "$dir/uv"
foreach ($game in 'fd2','fdps') {
    $env:FD_TARGET = $game
    $src = @{fd2='original_game/FD2.EXE'; fdps="$psInstall/FDPS.EXE"}[$game]
    $before = (Get-FileHash -LiteralPath $src).Hash
    Copy-Item -LiteralPath $src -Destination "$cache/$game.EXE"
    Push-Location $idaSkill
    try {
        uv run python run.py "$dir/ida_export.py" -f "$cache/$game.EXE" *> "$dir/$game.log"
        $status = $LASTEXITCODE
    } finally { Pop-Location }
    $after = (Get-FileHash -LiteralPath $src).Hash
    @{before=$before; after=$after} | ConvertTo-Json | Set-Content "$dir/$game.db.json"
    if ($status -ne 0 -or $before -ne $after -or !(Test-Path "$dir/$game-code.json")) {
        throw "Check $dir/$game.log"
    }
}
$dir
```

本次从 EXE 重建的代码对象逐字节相同，指令起点和长度也与首次导出完全一致。若分析器版本或数据库导致计数变化，应保留新分母，并检查两次的指令列表。

## 使用已有原版录制

已有[原版测试目录](#输入和运行)时，可以直接使用其中的原始存档、按键记录、关卡交接档和最后一击存档。该流程使用 `guest-pc/` 目录。取证、复核、比对和打包时均不要传 `--recovered`。

```bash
export PYTHONDONTWRITEBYTECODE=1
export FDPS_INSTALL=/mnt/d/DOS/FDPS
export FD_DOS_ARCHIVE="$(realpath build/test-artifacts/dosbox-reference)"
export FD_DISPATCH="$(realpath build/test-artifacts/fdps-native-dispatch)"
bash tools/guest_coverage/build.sh
python3 tools/guest_coverage/suite.py
```

工作树可以将上述两个归档变量指向主仓库的只读目录。新证据仍保存在当前工作树。可用 `--game fd2` 或 `--game fdps` 单独补录。仅复查 FDPS 的倒地事件时，分别运行 `python3 tools/guest_coverage/special.py state1` 和 `python3 tools/guest_coverage/special.py state2`。

[取指探针](../../tools/guest_coverage/trace.inc)在正常解释器读取操作码之前记录地址，按 DOSBox 时钟推进，使用子进程的私有套接字送键和读取显存。它不改游戏指令。每次冷启动都在独立副本中加载游戏。原版启动后，工具重新获取选择子和对象基址，按本次地址重定位原始 LE，逐字节核对整个代码对象。每个地址首次取指时还会比对指令字节。地址统一转换为从 `0x10000` 起算的 LE VA。

## 归档输入的局部对照

已有历史存档和录制时，可以复核 FD2 的 60 项和 FDPS 的 48 项局部对照。执行原版例程时不打开窗口，补录缺失的实窗证据才需要窗口采集工具。如果没有历史输入，直接使用[从原版介质重建](#没有历史存档或录制时)的流程。两个套件分别登记，缺少指定输入时会报错。

### 输入和运行

使用能导入 Unicorn 2.1.4 的 Python 3.12。先按[原版资源回归](README.md#fdps-原版资源回归)配置原版目录和两张光盘。下列参数适用于已有的 Windows 构建目录，Bash 下也可用。单配置生成器按实际构建目录调整路径。

```sh
cmake -S . -B build/win -DBUILD_TESTING=ON -DFD2SDL_TEST_ORIGINAL=ON -DFDPSSDL_TEST_ORIGINAL=ON -DFD_ORIGINAL_COVERAGE=ON
cmake --build build/win --config Release --target fd_original_probes --parallel
ctest --test-dir build/win -C Release -N -L '^machine-code$' --no-tests=error
ctest --test-dir build/win -C Release -V -L '^machine-code$' --no-tests=error
```

检查清单中是否有 `original_machine_coverage`。把它打印的 `coverage-*` 目录传给 `report.py --legacy`，即可[合并原版游玩和局部对照](#复核并合并)。机器码测试按[输入清单](../../tools/original_cases.py)查找两类只读资料。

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

新采集的随机结果、目录名或摘要可能与旧版验证器要求不同。先核对该用例的媒体身份、输入与游戏响应。不能把生成的存档改名后当作实录，也不能直接替换摘要。未重建的用例保留为缺失。只需要重测可独立复现的覆盖率时，使用[从原版介质重建](#没有历史存档或录制时)的独立入口。

### 怎样核对结果

每次运行在 `build/test-artifacts/runs/coverage-*` 新建一份记录。先看 `summary.json` 的 `passed` 和 `total`。缺档、摘要不符、未观测到原指令、对照失败都会使测试失败。统计时排除失败用例。按用例名查 `case.json` 的命令和文件摘要、`output.log` 的实际结果及 `trace.json` 的地址、指令长度和脚本摘要。缺失输入时按[图形测试流程](gui-testing.md)补采，不能直接导入往期结论。

同一游戏按 LE object 1 的 relbase VA 统计。采样时核对 EIP 和原版重定位后的指令字节，过滤被测试替身跳过的调用。每个地址只计一次。两作各自统计，不能把相同 VA 合并。

- `baseline_instructions` 和 `baseline_bytes` 来自本次重跑的既有校验器。旧窗口或构造存档可提供输入。没有取指记录的截图、流程说明和旧报告不增加计数。
- `new_instructions` 和 `new_bytes` 是新回调、演出前的调用、逐格和倒地对照在上述并集之外增加的地址和字节。`cases` 中的 `added` 标明分组。单独运行 `--case` 时只统计所选集合。
- `instructions` 为不同指令起始地址数，`code_bytes` 为字节区间的并集大小。`identity.size` 是整个可执行对象的大小，包含对齐和数据。两者相除只能表示对象字节覆盖率。
- `entry_tables` 列出各分派表的槽数、独立入口数和未命中槽号。完整运行要求每个已登记入口都有取指证据。FD2 的 30 个胜负槽共享 18 个入口。FDPS 事件 2 只直接执行入口，30 张地图的触发源中没有找到它。

FD2 从旧触发档复查 86 组关卡与事件绑定。82 组在回调返回时对照，另外 4 组由交锋、宝箱、排程和传送用例核对。`0x51b91` 前 85 槽有实际事件，85–89 号空操作槽在 `unused` 中单列。第 26 关回合 255 的边界用例在超出表范围的调用前停止。入场和过关各有 30 个槽，共用 58 个独立入口。44 个入口核对到调用者返回，其余 14 个执行到[明示的交接点](../../tools/verify_fd2_transitions.py)，在记录中查看 `stop_at`。凯拉斯名单先检查默认修正，再在探针进程内关闭该项与原版比较。

FDPS 在 30 张地图逐格核对两种选格查询，另查回合、落点、[倒地事件](../fdps/campaign-outcomes.md#倒地事件)和胜负入口。第 26 关法术 13 按地图、决斗两种演出及追击次数选取不同实录，用原版指令复算各次存档。磁盘、绘制、等待等替身的范围见各校验器。局部指令对照不证明整关自然游玩或每帧画面一致。

## 选择存档

- FD2 用已有地图的触发格、掉落和回合槽覆盖事件分派。修改回合时保留原有事件号和触发侧。另用手动槽进入城镇和部署，用法术掩码、敌军策略和离场标记测试其他分支。
- FDPS 先核实盘片。相邻触发格按实际移动者选择，友军自行行动。第 25 关的末击档用本关敌军记录构造已部署的第 2 组。孤立事件 2 人工指定掉落编号。酒馆转盘只调整模拟器内部的 DOS 日期。以上条件不证明正常游玩能到达相同状态。
- 标题和菜单选中行使用已有的 [320×200 RGBA 摘要](../../tests/platform/title_replay.py)。继续游戏时核对实际关卡、回合、单位数，以及每个单位的位置、阵营、编号和 HP。手动读档和新游戏单独标记，不用活动槽断言。路线名表示测试意图，实际触发以取指表、状态变化和画面为准。

## 复核并合并

逐例证据在 `build/test-artifacts/dosbox-reference/guest-pc/`。每个目录有 `report.json`、输入存档、截图、进程日志和 `pc.z`。最后一项经 zlib 解压后，每条记录按小端格式 `<IBI` 存放地址、指令长度和取指次数。同一输入直接复用完整且摘要一致的证据。缺少凭据、停在换盘提示、未命中必需入口或进程异常退出时，不采信该次运行。

可在 Windows 运行[独立复核工具](../../tools/guest_coverage/report.py)。先按[归档输入的局部对照](#归档输入的局部对照)运行局部对照。将下面的路径替换成实际输出。多次指定 `--legacy` 时，同名测试只采用最后一次指定的结果。输入、探针或跟踪器摘要变化时，只需重跑受影响的测试。

```powershell
$work = "build/test-artifacts/runs/original-pc"
$legacy = "build/test-artifacts/runs/coverage-xxxx"
python -B tools/guest_coverage/report.py --fdps D:/DOS/FDPS --legacy $legacy --ida $work
```

不传 `--legacy` 时只看原版游玩。可省略 `--ida`。需要静态指令分母时，在[独立 IDA 工作目录](ida.md)中用 IDA Domain 运行 [ida_export.py](../../tools/guest_coverage/ida_export.py)。用 `FD_TARGET` 指定 `fd2` 或 `fdps`，用 `FD_EVIDENCE` 指定输出目录的绝对路径。两款游戏各生成一对 `*-code.bin` 和 `*-code.json`，放到 `--ida` 指定的同一目录。复核时若代码字节与原版不符，重新核实数据库，不沿用该导出。

在工具打印的 `audit-*` 目录查看 `summary.json` 和逐地址 TSV。复核工具重新校验资源、原始存档和改动字节、LE 映射、时间线、逐例文件摘要和实际指令长度。若只有历史文字结论，不能计入覆盖。

| 字段 | 用途 |
|---|---|
| `guest`、`legacy`、`merged` | 完整原版进程、局部原指令对照、两者的地址并集 |
| `object_percent` | 实际命中字节并集除以整个 LE 对象 1 的虚拟大小。保留运行库、数据、填充和所有未证明不可达的代码 |
| `ida` | 静态识别的指令起点覆盖。IDA 合并的 WAIT 和后续 x87 指令必须分别命中 |
| `before_runtime`、`from_runtime` | 按 FD2 的栈检查函数 `0x3702f`、FDPS 的 `abs` 函数 `0x3d364` 分段。仅用于定位缺口，分段边界不能证明后段全是库代码 |
| `tables` | 分派表已执行的不同入口和未命中槽位。共享尾部只计一次，不能据此推断每条分支均已验证 |
| `compact` | 可重现原版取指集合的精简路线。下次补录可传 `suite.py --compact <audit 目录>`，不用于替代各自独立的行为断言 |

## 与 SDL 对照

先构建带原版资源测试的 `fd2_replay_test` 和 `fdps_event_probe`。将 `$audit` 设为复核工具打印的目录。

```powershell
python -B tools/guest_coverage/compare.py $audit --bin build/win/Release --fdps D:/DOS/FDPS
```

FD2 选取 30 关的读档战场。每一步核对回合、光标、交互状态及离屏渲染器。`IDLE` 不投递按键，让正式空等循环推进。SDL 默认观察 288 帧。第 16、29 关另取 96 个间隔 23 毫秒的原版空等帧，记录 `guest_frame` 和 `frame`。只接受整幅 RGBA 恰好相同的帧。这项测试证明两端能显示同一画面，不证明首帧相位和时长相同。

FDPS 在同一存档上核对倒地事件的单位数、地图标志、基础层和细节层校验值。原版实际完成战斗，移植版探针从击倒目标开始。另查目标 HP 和离场位，区分参战双方的战斗变化和事件对其余单位的影响。局部对照 `fdps-fallen` 跟踪原指令写入。仅对本次新增且证实未写入的单位字节，在 `unwritten` 中单列差异。缺少写入证据时严格比对。完整对照结果及失败现场位于 `compare-*/`。
