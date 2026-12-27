# 原生窗口测试与原版对照

本文仅用于实际窗口、系统事件、设备、着色器和需要补采的原版实录。日常输入和画面回归见[离屏回放](replay.md)，两作标题和 FD2 首战 FULL 普攻用[原版显存对照](replay.md#原版显存对照)，机器码覆盖用[原版介质重建](guest-coverage.md#没有历史存档或录制时)。这三条流程均可在关闭实窗测试时运行。

## 启用实窗测试

桌面构建默认不注册 `graphics` 用例。本文的实窗命令均假定已启用 `BUILD_TESTING` 和 `FD_ENABLE_GUI_TESTS`，并按游戏启用原版资源测试。已有命令中的 `FD2SDL_REQUIRE_GUI_TESTS=ON` 同时启用实窗并检查依赖。用 `ctest -N` 确认具体场景和录制目录，图形依赖齐备也可能缺少某一场景的记录。

Windows PowerShell 示例只运行后台首战，不打开系统目录选择器。

```powershell
cmake -S . -B build/windows-window -A x64 -DBUILD_TESTING=ON -DFD2SDL_TEST_ORIGINAL=ON -DFD2SDL_REQUIRE_GUI_TESTS=ON
cmake --build build/windows-window --config Release --parallel
ctest --test-dir build/windows-window -C Release -N -L '^graphics$' --no-tests=error
ctest --test-dir build/windows-window -C Release -R '^field_play_input$' --output-on-failure --no-tests=error
```

在这个构建目录跑日常回归时，加 `-LE '^graphics$'`。要恢复默认注册，重新配置时同时传入 `-DFD_ENABLE_GUI_TESTS=OFF -DFD2SDL_REQUIRE_GUI_TESTS=OFF`。原生输入或采集失败时保留现场，不激活窗口重试。

## 判据和进程边界

Windows 上的 FDPS 原版画面对照需要 Python 3.10 或更新版本和 Pillow。单独运行启动器窗口测试可使用 Python 3.9 和 Pillow。

- 图形用例串行执行。只使用本轮拥有的窗口和子进程，先请求正常关闭并等待，必要时才强制结束。成功、失败、超时都须清理，不按进程名关闭其他窗口。
- 原版资源和已有存档只读。DOSBox 挂载完整隔离副本；写入产物前解析实际 `original_game/` 目录（含符号链接或 junction），拒绝写进该目录及其子目录。
- 分别记录输入投递、实际游戏响应、尺寸和内容、检查点、保存结果与进程清理。输入发送成功、空白截图、缺少检查点或仅退出码为 0 都不能代替行为判定。不要跨候选拼接端点并称为一轮新通过。

## Linux：X11 和 Xvfb

安装 X11 和 XTest 开发库以及 `xvfb-run`、`xauth`。例如 Debian／Ubuntu 使用 `libx11-dev libxtst-dev xvfb xauth`。输入脚本和 XTest 驱动会检查本地 `DISPLAY` 和 `xvfb-run` 创建的临时 `XAUTHORITY`。缺少隔离环境时停止，不要将脚本指向自己的桌面。用以下命令运行窗口烟测。

```bash
cmake -S . -B build/linux-test -DBUILD_TESTING=ON -DFD2SDL_REQUIRE_GUI_TESTS=ON
cmake --build build/linux-test --parallel
ctest --test-dir build/linux-test -R '^native_window$' --output-on-failure --no-tests=error
```

`native_window` 在独立 Xvfb 中创建 SDL 窗口，检查实际 X11 窗口的渲染像素，用 XTest 投递 Enter 和 Pause，验证正式输入层的 BIOS 键码与退出请求，然后销毁窗口。它不运行战场，也不是完整画面对照。

提供[原版资源](../user-guide.md#游戏资源和启动模式)及 `START.SAV` 后，配置时加 `-DFD2SDL_TEST_ORIGINAL=ON`，用 `ctest --test-dir build/linux-test -R '^field_play_input$' --output-on-failure --no-tests=error` 验证实际 X11 输入。它与离屏回放共用待机、普攻和击倒的种子及战场判据。只通过 CTest 启动独立 Xvfb，不在用户的显示会话中直接运行 XTest 驱动。

验收 Linux 交付包时，还要从解包目录运行两次首战存档检查。准备与 [Web 战场存档检查](README.md#web-资源与存档回归)相同的三份活动档，在有 `original_game/` 的目录执行。下例还需要 `xdotool`、Pillow 和 NumPy。

```bash
xvfb-run -a -s "-noreset -screen 0 1024x768x24" python3 -B tests/platform/linux/active_save.py /path/to/unpacked/fd2sdl . build/test-artifacts/runs/fd2-linux /path/to/initial.SAV /path/to/first.SAV /path/to/second.SAV
```

[检查脚本](../../tests/platform/linux/active_save.py)只在私有 Xvfb 窗口操作。每次先比对三项标题，读档后核实回合和坐标，再从空地菜单保存。第一次进程退出后，第二次从同一输出路径读档。两次都要求确认前存档内容和时间戳不变，退出后整档与参照一致。检查 `active-*/active-save.json` 中的进程退出状态、截图和音频摘要。SDL 磁盘设备录到的 48 kHz 立体声须两个声道都有信号，实体扬声器另验。

## Windows：WGC 和后台输入

使用 MSVC、Windows SDK、C++/WinRT 和可交互桌面。启用 `BUILD_TESTING` 和 `FD_ENABLE_GUI_TESTS` 后才会构建 `fd2_field_play_input_driver` 和 `window_capture_series` 的测试程序。`field_play_input` 还要求 `FD2SDL_TEST_ORIGINAL=ON` 及本地资源。用与构建一致的 `-C Debug` 或 `-C Release` 执行 CTest。

实窗与离屏共用 Windows Job 进程管理代码。`graphics_job` 用独立的 `fd_windows_job` 检查正常退出、失败和超时后的进程清理，不创建窗口。

- SDL 和 DOSBox-X 都使用 Windows Graphics Capture 的目标 HWND 接口。验证客户区尺寸、可用内容和对应业务资源；禁止截取桌面 DC 后裁切，失败不换捕获方式。
- 使用按本轮 PID／HWND 校验过的后台窗口消息。不得激活目标窗口、点击标题栏或退回全局 `SendInput`。后台投递与业务响应分别留证，不把消息收据当作原版键态。
- 保持当前显示状态，核实活动输入桌面和 WGC 实际可用。已在 console 和 session 显示全程 OFF 时通过 SDL 的 `field_play_input`、双端标题对照及双端 FULL 物理攻击的连续帧、音效和存档检查。声明熄屏取证时，从启动前到进程清理完成持续记录两路显示状态通知。
- 静态页用首尾离散帧判断。动态过渡须先确认采集就绪，再发唯一触发键。未采到必要阶段就记录缺证，不放宽像素门或补发按键。

`field_play_input` 以 `SW_SHOWNOACTIVATE` 启动，按场景在 `build/test-artifacts/runs/field-play-input/window-*/` 保存首尾 WGC、后台消息回执、游戏日志和清理结果。它验证交付程序的宿主输入与显示，不能用离屏回放的结果替代。

Windows 的 `launcher_window` 还核对 GLSL 滤镜的实际输出。系统目录选择器可能在关闭时将焦点交还启动器。仅验证配置、导航和试听时优先用 `settings`、`launcher_controls`。2026-12-03 本机两份候选的 GLSL 窗口连续 WGC 均得到全黑帧，补采结束后两路显示通知均为关闭。按[显示需求与恢复](#显示需求与恢复)临时恢复显示后，当时的候选通过滤镜像素、配置写回和无效滤镜回退检查。

### FD2 战败画面缺帧诊断

战败后第一幅图应渐亮，随后切换到第二幅。若已有连续采集在等待第一幅图时超时，先检查进程、输入和原版参照。仅对缺证路线，在独立输出目录用下列方式补采。先设置当前构建的 `$driver` 和 `$game`，将 `$recording` 指向该路线已核验的原版目录，`$out` 指向 `build/test-artifacts/runs/` 下不存在的目录。

```powershell
& $driver run-job 420000 python -B tests/platform/windows/fd2_stage_replay.py --driver $driver --game $game --recording $recording --output $out
$replayStatus = $LASTEXITCODE
if (Test-Path -LiteralPath "$out/finish-series/same-time/samples.jsonl") {
    python -B tools/verify_fd2_defeat_frames.py --game $game --driver $driver $out
    if ($LASTEXITCODE) { throw '战败诊断回执不完整' }
}
if ($replayStatus) { throw "回放仍未通过，查看 $out" }
```

回放器在战败路线的子进程中设置 `FD2SDL_WGC_TRACE_DUPLICATES=1`。窗口驱动把与上一张已保存图像时间戳相同的后续样本另存到 `finish-series/same-time/`，上限 32 张。它们不进入 `frames.jsonl`，也不计入采集就绪和正式帧数。主序列仍要求时间戳严格递增。

仅 SDL 第一幅战败图可在实时采集时使用同时间戳样本。等下一张主帧公布后，按 PID、HWND、客户区和性能计数器核对前后顺序，整张图符合原版要求才继续。回执用 `same_timestamp_as_frame` 指向前一张主帧，另存样本的文件名、序号和摘要。第二幅图仍须在后续主帧出现。采集结束后按完整索引和驱动摘要重新核对。[诊断工具](../../tools/verify_fd2_defeat_frames.py)的 `additional_full_brightness` 列出主帧未达到全亮、同时间戳的样本已达到全亮的记录。离线查到图像不改写原来的超时或差异结果。

### FDPS 原版窗口

在 Windows 上启用 `FDPSSDL_TEST_ORIGINAL`，配置本地原版安装和光盘目录，并为所选场景指定 DOSBox-X 取证目录。取证按场景包含原版 WGC 截图、显存、调色板、存档或操作记录。以 `ctest -C Release -N -L graphics` 核对已注册的窗口用例。Linux 的 FDPS 构建运行无窗口回归。[原版资源配置](README.md#fdps-原版资源回归)

#### 双盘存档读写

`fdps_original_field_save_window` 使用下列 DOSBox-X 记录，默认位于 `build/test-artifacts/dosbox-reference/fdps/`。

| 目录 | CMake 变量 | 对照内容 |
|---|---|---|
| `attack/` | `FDPSSDL_ORIGINAL_ATTACK_RECORDING` | CD1 首战活动存档 |
| `event44-cross-disc-turn3/` | `FDPSSDL_ORIGINAL_FIELD_SAVE_RECORDING` | CD2 第 27 关第 3 回合活动存档和原版写盘缓冲区 |
| `field-save-menu/` | `FDPSSDL_ORIGINAL_FIELD_SAVE_MENU_RECORDING` | 从同一份 CD2 存档实跑采集的战场菜单、系统子菜单和存档确认画面 |
| `stage13-handoff/` | 配置时从同一参照根目录自动识别 | 原版从第 13 关进入第 14 关后的活动档、主角格及右侧空格的完整画面 |

用例从标题选择「继续」，在同一窗口内用原版战场菜单保存、同盘读档、双向换盘与退出。取消、校验失败及关号越界（30）时，检查原有战场与存档是否保留。换盘后核对 CD1 第 14 轨或 CD2 第 05 轨。CD1 核对移动光标后的完整加密存档。有 `stage13-handoff/` 记录时，另从菜单载入第 14 关，核对光标在 (3, 21) 和 (4, 21) 时的两张完整原版画面。CD2 的三个菜单检查点各自要求一张 640×400 WGC 完整画面与原版逐像素相同，写盘后另与原版缓冲区逐字节核对全部 22,987 字节。故障用例只改测试目录里的存档副本。

```powershell
ctest --test-dir build/windows-fdps-reference -C Release -R '^fdps_original_field_save_window$' --output-on-failure --no-tests=error
```

缺少 `field-save-menu/` 时，用与事件 44 记录中 SHA-256 相同的 DOSBox-X 补采。以下命令的 `$driver` 是该构建的 `fd2_field_play_input_driver.exe`，`$emulator`、`$install` 和 `$cd2Cue` 分别指向模拟器、原版安装目录和与 BIN 相邻的 CD2 CUE。采集器校验输入，在隔离副本中实际写档，结束后保存原版帧、按键回执、配置与摘要。已有匹配记录时直接运行 CTest。

```powershell
$reference = 'build/test-artifacts/dosbox-reference/fdps'
& $driver run-job 130000 python -B tests/platform/windows/fdps_record_save_menu.py $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-save-menu"
```

<a id="战场丢弃装备"></a>

#### 战场换装、丢弃与转交

战场丢弃使用同一份第 27 关第 3 回合存档。主角取消一次选择，再丢弃已装备的防具 125，重新打开清单。防御从 536 降至 396。原版采集器核对三次清单与 52 个活动单位，并保留丢弃后的单位表。Windows 用例从同一原档操作，核对实窗和撤回移动后写入的活动档。

清单右侧保留一块地形，打开清单后颜色停止轮换。原版战场记录包含这块地形的十种颜色状态。移植版通过取消并重开清单等到对应状态，再比较完整的 640×400 画面。取消、确认丢弃和重新打开的三个检查点均已匹配，撤回移动后保存的 4,160 字节活动单位数据与原版相同。

战场换装也从这份存档开始。在道具菜单按右打开装备清单，选中第 2 槽的武器 11，替换已装备的武器 98。原版与移植版的攻击均从 743 降到 623，命中从 237 升到 247。再次确认武器 11 时保留装备并播放 `EQUIP.WAV`。选中第 3 槽的物品 194 后确认，职业限制使装备和属性保持原值。两版在打开、选择、装备、重复确认、选择禁用物品、确认禁用物品时的六张实窗画面逐像素匹配。撤回移动后，52 个单位共 4,160 字节相同，三个手工槽保持原值。

转交用例从同一位置选择左项。主角先取消队员 1 的满栏交换，再用已装备的防具 125 换回对方已装备的防具 137。接着把物品 11 交给西侧有空位的队员 2。Windows 完整匹配发送者和接收者背包的七个实窗检查点。原版分别在交换后、转交后、退出单位菜单后保留了全体单位的 4,160 字节。只有最后一次单位快照出现主角的已行动标志。Windows 与 Linux 通过游戏会话入口逐一核对这三个状态。

```powershell
& $driver run-job 150000 python -B tests/platform/windows/fdps_record_save_menu.py --discard $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-discard"
& $driver run-job 180000 python -B tests/platform/windows/fdps_record_save_menu.py --equip $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-equip"
& $driver run-job 210000 python -B tests/platform/windows/fdps_record_save_menu.py --give $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-give"
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_field_(equipment|give|(equip|discard|give)_window)$'
```

#### 战场 MP 回复道具

这一组使用第 27 关第 3 回合的原格式存档。在隔离副本中将队员 1 的第 4 槽物品从 184 换成 183，将主角当前 MP 从 269 改为 268。三名队员依次使用 183、184、185，分别以主角、MP 已满的队员 3 和 MP 上限为零的队员 10 为目标。原版记录的三次浮字依次为 38、93、`MISS`，实际 MP 变化依次为 +1、0、0。随机数随操作时刻变化，移植版各次浮字按该次实际取数核对。

原版采集保存三份各 4,160 字节的活动单位表。会话用例从同一份存档依次核对取消、回复、扣除物品、行动位和光标。机器码对照在播放浮字的调用点核对已压紧的背包，此时使用者仍可行动。浮字返回后原程序才写入行动位。Windows 用例在两端的 640×400 WGC 画面中核对道具动画像素、目标闪白、浮字和返回战场后的地形位置，并核对动画第 0、10 帧的内置样本和战场 CD 曲目。已行动时不能写入活动档。

```powershell
& $driver run-job 240000 python -B tests/platform/windows/fdps_record_field_items.py $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-mp"
uv run --no-project --with unicorn python -B tools/ida/verify_fdps_field_items.py $install "$reference/field-mp/fixture.sav"
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_field_mp(_window)?$'
```

#### 战场永久属性道具

在第 27 关存档的隔离副本中，分别替换六名队员背包里的一个非装备槽，依次放入 214、215、216、217、218、221。前五名使用者对主角用药，第六名对自己使用移动力道具。原版用 `CURE.SAF`，在第 0、3 帧播放内置样本 0，随后显示蓝色浮字。六次增加量依次为 15、15、7、7、7、1。提高 HP 或 MP 上限时当前值不变，提高命中基值时命中与回避同时改变。标题播放 CD1 第 2 轨，战场循环播放 CD2 第 5 轨。窗口报告保留两端实际出现的曲目顺序。

原版每次用药后保留一份 52 人的完整单位表。会话回归逐次比较 4,160 字节，另核对取消时的背包和随机数、浮字期间的消耗及结束后的行动位。Windows 回归从相同存档按键，核对原版资源在两端窗口中的动画、浮字、音源及返回战场后的镜头位置。

```powershell
& $driver run-job 320000 python -B tests/platform/windows/fdps_record_field_items.py --stats $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-stat-items"
uv run --no-project --with unicorn python -B tools/ida/verify_fdps_field_items.py $install "$reference/field-mp/fixture.sav" "$reference/field-stat-items/fixture.sav"
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_field_stat_items(_window)?$'
```

#### 战场道具选区

在第 27 关第 3 回合存档的隔离副本中替换五个背包槽。先选 67 号，在唯一可瞄准的格按确认，再取消回到原槽。随后依次使用 204、208、213、14 号，覆盖空格中心、范围内有敌人和单个敌人格。原版每次保留一份 4,160 字节的全体单位表。67 号取消后全表保持原值，其余四次只改变使用者的行动位。

窗口用例在背包停帧前对齐地图循环色，用原版与 SDL 的整张 640×400 画面核对选区、取消和使用后的光标。机器码用例为五件物品各检查 70 个中心格，核对 350 份敌方目标列表的范围和顺序。

```powershell
& $driver run-job 280000 python -B tests/platform/windows/fdps_record_field_items.py --targeting $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-targeting"
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_field_targeting(_window)?$'
```

#### 战场回复装备

在同一来源存档的独立副本中改三个物品槽和两名队员的当前 HP。28、36、40、74 号处于装备状态，51、52、168 号放在背包中。七次使用各覆盖 1、6、4、1、5、8、11 名队员，包括满血、未满和一次回复便达到上限的目标。原版逐次记录绿色浮字和完整单位表。会话用例按原版顺序对照 36 次取数、每名目标的实际 HP、装备标志和使用者的行动位。

窗口用例按队员槽序叠加原盘 `POSION.SAF` 动画及 `NUMBER.CEL` 浮字，核对所有可见目标的动画、闪白、浮字和操作结束后的镜头。两端分别检查标题 CD1 第 2 轨、战场 CD2 第 5 轨和动画内置采样的播放帧。

下列机器码命令也为 34 件攻击道具生成执行参照。每件各指定两个目标，检查幸存和 HP 扣至零的结果、随机数、背包消耗、特效与地震镜头。玩家实际选格的结果另用背包入口核对。

```powershell
& $driver run-job 350000 python -B tests/platform/windows/fdps_record_field_items.py --reusable $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-reusable"
uv run --no-project --with unicorn python -B tools/ida/verify_fdps_field_items.py $install "$reference/field-mp/fixture.sav" "$reference/field-stat-items/fixture.sav" "$reference/field-targeting/fixture.sav" "$reference/field-reusable/fixture.sav"
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_field_reusable(_window)?$'
```

#### 战场道具的特殊选格

使用第 27 关第 3 回合的存档。队员 1 用 34 号在自己和敌人所在格分别确认，取消后重新打开背包。主角用 12 号在空格 (12,16) 确认，范围内有敌人。原版与移植版各保存 52 名单位的完整记录，并用 WGC 对照选格、取消和复位后的 640×400 画面。

地震期间以固定地形测量每帧的镜头位移。按两次运行各自的随机状态核对 25 对横纵取数，以及相邻绘制之间的一次时钟中断。将移动的画面换算到相同地图坐标后，逐像素比较原版在演出期间保持不变的区域。本存档有 192,916 个这样的像素。地震声取自 `MISC.VFS/EARQU.WAV`。

若 WGC 时间戳有缺口且漏采位移，测试会重读同一份存档。保留每次采集的画面和随机状态，仅合并能够明确对应到第几次抖动的截图。25 次位移都有实窗记录后才通过，画面、行动结果或随机数有差异时立即报错。

```powershell
& $driver run-job 350000 python -B tests/platform/windows/fdps_record_field_items.py --special-aim $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-special-aim"
uv run --no-project --with unicorn python -B tools/ida/verify_fdps_field_items.py $install "$reference/field-mp/fixture.sav" "$reference/field-special-aim/fixture.sav"
cmake -S . -B build/fdps-common-windows
cmake --build build/fdps-common-windows --config Release --target fdpssdl fdps_opening_reference_test
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_field_special_aim(_window)?$'
```

#### 普通射程攻击道具

第 27 关第 3 回合的五份独立存档覆盖 27 件道具。A 组保留原始敌方 HP。11 号先命中 14 号敌人，最后由 88 号击倒，红色浮字可以大于剩余 HP。其他组按需要提高个别敌人的 HP，以便连续使用道具。使用队员 8 的组解除该队员的行动限制。所有改动及原版资源身份均保存在各组的 `report.json`。

原版从背包进入选格，记录作用中心、目标槽顺序、红色浮字、随机状态和每次回场后的 4160 字节单位记录。会话用例在选格至回场期间的原版随机序列中选取能重现全部浮字的相位，逐次核对伤害、背包、倒地和行动位。Windows 两端分别核对实际播放的 SAF 采样和 CD 音轨，并在相同动画编号下比较可见特效、红色浮字及回场镜头。

```powershell
foreach ($group in 'a','b','c','d','e') {
    & $driver run-job 340000 python -B tests/platform/windows/fdps_record_field_items.py "--damage-$group" $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-damage-$group"
    if ($LASTEXITCODE) { break }
}
$fixtures = 'a','b','c','d','e' | ForEach-Object { "$reference/field-damage-$_/fixture.sav" }
uv run --no-project --with unicorn python -B tools/ida/verify_fdps_field_items.py $install "$reference/field-mp/fixture.sav" @fixtures
cmake -S . -B build/fdps-common-windows
cmake --build build/fdps-common-windows --config Release --target fdpssdl fdps_opening_reference_test
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_field_damage_[a-e](_window)?$'
```

#### 战场设置菜单

第 27 关第 3 回合，从空地打开战场菜单并选择右项。依次关闭 CD 音乐、取样音效、战斗演出、地形栏，再恢复 CD 音乐。退出后光标回到战场菜单右项，随后通过活动槽保存。Windows 用例对照 9 个 640×400 整帧，核对 CD2 第 5 轨重新开始播放，并逐字节比较两端生成的 22,987 字节存档。活动槽头的战斗演出、地形栏、CD 音乐、取样音效依次为 0、0、1、0。

```powershell
& $driver run-job 340000 python -B tests/platform/windows/fdps_record_save_menu.py --settings $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-settings"
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_field_settings(_window)?$' --no-tests=error --output-on-failure
```

#### 战场信息页原版参照

从第 27 关第 3 回合的空地打开战场菜单，连续选择两次上项查看信息。原版 `sub_17CA0 @0x17ca0` 把关号、回合、资金、三方在场人数和本关文字表的片段 2、3 写入 `MISC.VFS/WINFAIL.CEL`。面板打开期间地形色带暂停，单位继续动作。Windows 用例等到原版录制的色带再送出确认键，两次打开分别按 Esc 和空格收起。

两次实窗采集合计覆盖 19 步展开和 13 步收起，逐步比较视口中所有可见的面板像素，并在 8 个检查点比较 640×400 整窗。两次均返回自由战场，活动槽的 22,987 字节和写入时间保持原值。两版的音乐来源均为 CD1 第 2 轨和 CD2 第 5 轨。无窗口回归读取全部 30 关的胜败条件，按原版完整像素校验第 27 关的四块面板。

```powershell
& $driver run-job 340000 python -B tests/platform/windows/fdps_record_save_menu.py --information $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-information"
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_field_information(_window)?$' --no-tests=error --output-on-failure
```

#### 战场单位资料原版参照

从第 27 关第 3 回合的活动槽进入战场。空地按 F2 会留在地图。对队员 3 按 F2 可查看十个法术，分为八个和两个两页。对无法术的队员 10 按 Home，关闭物品页即回到战场。另用 Enter 查看敌军，用空格查看受行动限制的队员，并让队员 10 原地待机后再用 Enter 查看。

原版实跑保留 22 个 WGC 检查点。每次关闭资料页都核对原位置的地图、光标、镜头、回合及 52 人的完整单位表。待机后行动标志为 128，再查看资料会保留该标志。输入档和采集副本的 22,987 个字节一致。

指令回放另从第 21 关胜利后的第 22 关首回合存档读取 43 人，包含图像编号 36 至 39 的四种单位。连同第 27 关的 52 人和两处空地，对照 970 组扫描码及重复次数。Enter 和空格在首次读取时分派，F2 和 Home 在按住后的第 1 至第 5 次重复读取时分派。四种特殊图像都会在开框前直接返回。

Windows 的第 27 关用例从原版资料页边缘的水色和基础图块确认地形色带，等到相同逻辑帧时再送入按键。物品与法术页保留当时的地形色带，页边的战场单位继续刷新。查看前后各核对一次光标、镜头、回合、行动标志和整张单位表的 CRC。第 22 关用例在四种特殊单位上分别按 F2、Home、Enter 和空格，再移到空地写出活动槽，逐字节核对 43 人的单位表和三个手工槽。

在资料页停留多久会改变回场后地形和资料栏小像的相对相位。回场检查先确认 SDL 已交还控制且状态与原版相同，再使用原版同一格开窗前、关窗后的两段实窗帧逐像素匹配。报告记录实际匹配的原图文件。

```powershell
& $driver run-job 300000 python -B tests/platform/windows/fdps_record_save_menu.py --unit-inspect $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-unit-inspect"
& $driver run-job 250000 python -B tests/platform/windows/fdps_record_save_menu.py --unit-exclusions $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-unit-exclusions"
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_unit_inspect.py "$install/FDPS.EXE" $reference
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_field_unit_(inspect|exclusions)_window$' --no-tests=error --output-on-failure
```

#### F1 战场全图

用原版第 21 关过关后的 `stage22.SAV` 启动。分别在空地 (11,14) 和友军格 (11,15) 按住 F1。全图标出在场的三个阵营，并在单位标记之后绘制光标。三次开图各核对八种标记亮度和一张完整回场画面。以 20 毫秒的空格或 Tab 收图会保留光标，按住 Esc 150 毫秒则会在回场后选到 (13,16) 的友军。保存后的 3,440 字节单位表及三个手工槽均逐字节核对。

实窗用例从地图北侧的火焰辨认原版开图时的色带，随后以 640×400 整窗像素比对。另用 `FDPS.EXE` 的 `sub_2E160` 重放七级展开、十六拍标记和六级收图。第 22 关使用原档的 43 人，地图 32 直接读取原盘的 26×56 格地形以覆盖高图缩放。每图 29 帧、每帧 64,000 字节，按显示顺序累计 CRC32，分别为 `72ce1f72` 和 `c395c940`。

```powershell
& $driver run-job 180000 python -B tests/platform/windows/fdps_record_save_menu.py --overview $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-overview"
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_field_overview.py $install $reference
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_field_overview(_window)?$' --no-tests=error --output-on-failure
```

#### 玩家开宝箱

第三战的开箱实窗回归使用 `stage1-handoff/stage2.SAV`，原版参照位于 `stage2-player-chest-yes/` 和 `stage2-player-chest-refuse/`。两条路线都让队员 4 在 (7,15) 待机，再确认领取或拒绝。在选择框显示与原版结果页相同的地形色带时投递确认键。两张提问画面和两张结果画面均须与原版 640×400 整窗逐像素一致。确认路线还核对开箱音效在收框前播放、198 号物品入包及对白结束后写入行动标志。拒绝路线核对该标志及原存档的完整字节。

```powershell
ctest --test-dir build/windows-fdps-reference -C Release -R '^fdps_original_player_chest_(yes|refuse|save_(yes|refuse|escape))_window$' --output-on-failure --no-tests=error
```

本机提供 `stage2-player-chest-save-yes/`、`stage2-player-chest-save-refuse/` 或 `stage2-player-chest-save-escape/` 原版录制时，分别注册带存读档的领取、拒绝或 Esc 取消路线。第一次开箱核对 640×400 提问与结果页、行动标志及音效。主角随后移动并待机，逐页核对三页伏兵对白，确认增援后回到原版的光标位置，再结束回合。次回合通过战场菜单保存和读回，核对箱子状态及背包。已经领取的宝箱保持打开，拒绝或取消后的宝箱仍可开启并领取 198 号物品。

`fdps_resume` 另用合成地图检查拒绝后保存和读回、原地待机再次开启、领取后的状态持久化及重复领取拒绝。

#### 敌军开宝箱

从第 18 关自然通关的第 19 关首回合档制作测试副本。将单位 11 放在宝箱南侧一格，保留其原装备、箱号和撤离点，并让其余敌人暂时离场。两端使用同一份输入档。DOSBox-X 从系统菜单结束回合后，单位 11 从 (21, 3) 走到 (21, 2)，打开 3 号箱，把物品 172 放入第三个背包槽，策略改为 7，撤离点仍是 (29, 12)。第 2 回合从 (5, 4) 向下移动一格并保存。

Windows 回归依次匹配敌军到达宝箱和玩家恢复控制时的两张 640×400 原版整窗画面。检查开箱播放一次 `BASEWAV.VFS/CHESS.WAV`，CD 音乐依次来自 CD1 第 2 轨和 CD2 第 6、8、6 轨。通过战场菜单保存后，逐字节比较完整的 22,987 字节存档。无窗口用例另核对撤销行军、开箱单位的 80 字节和地图的 32 个宝箱标志。

```powershell
& $driver run-job 340000 python -B tests/platform/windows/fdps_record_ai_chest.py $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-ai-chest"
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_field_ai_chest(_window)?$' --no-tests=error --output-on-failure
```

#### 第 11、29 关首领的回合

第 11 关的原版参照来自左房首回合档。保留首领的装备、法术与 MP，让一名队员以 1 HP 站在 (6, 7)，主角站在 (7, 10)。从空格打开系统菜单结束回合。首领施放 1 号法术，MP 从 1,200 降至 1,185。队员退场后，首领从 (7, 6) 走到 (7, 9)。Windows 依次比较施法、倒地、交还玩家控制的整幅画面，检查法术和倒地音效的来源，以及 CD1 第 2、15、15、15 轨的播放顺序。第 2 回合通过菜单写出的 22,987 字节须与原版相同。

第 29 关从最终形态的第 10 回合档开始。用例将首领 MP 设为 0，保留已退场的四名敌人和暂时无法行动的主角。从空格手动结束回合后，原版按单位槽 13–16 的顺序复活四人，落点依次为 (5, 12)、(5, 13)、(15, 13)、(15, 14)。每人先由镜头聚焦，整屏闪白后用 `MISC.VFS/POSION.SAF` 播放演出，再恢复全部 HP。实窗用例逐人核对降亮过程和一幅完整的 SAF 画面，检查播放的取样、CD1 第 2 轨和 CD2 第 14、13、14 轨，以及恢复控制后的画面与第 11 回合的完整存档。

组合行动用 `--revival-combo` 从同一原版档生成独立触发档，保留首领的 9,800 MP 和相邻的队员 4。将首领的当前 HP 恢复到存档里的最大值 24,000，确保队员有机会反击时也能完成整个回合。结束回合后核对四次复活、13 号法术、同一首领的追加普攻和恢复控制。第 11 回合开始时，队员 4 的 167 号装备触发回魔。核对回复量、原版镜头位置上的 22 次浮字绘制，以及保存后的 MP。新触发档的原版记录保存到 `field-ai-revival-combo-durable/`。逐帧和存档对照仍在验收。

两个用例均在 Windows 使用 WGC 采集 640×400 游戏窗口。无窗口用例另测取消首轮规划、重新选目标和单位记录的写入时点。原版录制的资源、输入、画面与存档身份保存在各自目录的 `report.json` 和 `SHA256SUMS` 中。首次录制的 `states.save_key` 误存了末帧摘要。两个用例均从 `keys` 的实际按键回执和存档中的光标坐标核实了保存前的下移。

```powershell
& $driver run-job 340000 python -B tests/platform/windows/fdps_record_ai_mode11.py $driver $emulator $install $cd1Cue "$reference/event44-cross-disc-turn3" "$reference/field-ai-mode11"
& $driver run-job 340000 python -B tests/platform/windows/fdps_record_ai_mode11.py --right-room $driver $emulator $install $cd1Cue "$reference/event44-cross-disc-turn3" "$reference/field-ai-mode11-right"
& $driver run-job 340000 python -B tests/platform/windows/fdps_record_ai_mode11.py --revival $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-ai-revival"
& $driver run-job 340000 python -B tests/platform/windows/fdps_record_ai_mode11.py --revival-combo $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-ai-revival-combo-durable"
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_field_ai_(mode11|revival)(_window)?$' --no-tests=error --output-on-failure -j1
```

#### 第 26 关首领的 13 号法术

从第 26 关第 12 回合档保留首领和两名队员。首领原有的唯一法术是 13 号，将 MP 设为 100，两名目标各有 1,600 HP。在 (10, 16) 从空格打开菜单并结束回合。两份输入档仅有战斗动画设置和相应校验和不同。

两次原版实跑都耗尽首领的 100 MP，并通过游戏菜单写出第 13 回合的完整存档。在这两份录制中，地图模式下两人的剩余 HP 为 1,206 和 925，三项状态均为零。决斗模式下两人剩余 1,206 和 938 HP，主角的三个状态计数为 0、1、2。两次录制各自保留整窗画面、按键和 67 名单位的全部 5,360 字节。这些数值是各自随机结果的参照。

```powershell
foreach ($mode in 'map','duel') {
    $destination = Join-Path $reference "field-ai-spell13-$mode"
    if (Test-Path (Join-Path $destination 'SHA256SUMS')) { continue }
    & $driver run-job 210000 python -B tests/platform/windows/fdps_record_ai_mode11.py --spell13 $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" $destination
    if ($LASTEXITCODE) { throw "13 号法术的 $mode 模式取证失败" }
}
```

两种演出可分别用 `fdps_original_field_spell13_map` 和 `fdps_original_field_spell13_duel` 重放双目标结算。每种模式从本次 DOSBox-X 实录的随机数区间取 72 组，覆盖落空、状态刷新、免疫和击倒。Windows 窗口用例另从读档开始操作，按顺序比较三个整窗检查点、CD 与音效，再用游戏菜单保存第 13 回合。用例从游戏日志取出每次施法、攻击与反击的随机数，使用 `FDPS.EXE` 原指令重算两次命中、三项状态、每一击伤害和经验，并比较完整存档的 22,987 个字节。回执中的 `save_replay` 同时记录与独立 DOSBox-X 实跑的原始差异数。复算工具使用 Python 的 Unicorn 包，也可使用本机已有的 uv 离线缓存。

```powershell
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_duel_spells.py $install $reference
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_field_ai_spell13_(map|duel)_window$' --no-tests=error --output-on-failure -j1
```

#### 三项加成与传送

用第 27 关第 3 回合的角色和地图，分别在队员 2 的习得表中加入 20 或 21 号。20 号瞄准 (9, 17)，覆盖槽位 1、2、6。槽位 6 已有防御加成。原版给三人显示攻击加成、两人显示防御加成、三人显示命中加成。21 号从 (12, 18) 选取队友，依次尝试已有队员的格子、不能站立的 (10, 18) 和有效的 (9, 18)。两份原版实录均保留施法后的完整单位表。

早期的 `field-spell20-clock` 和 `field-spell21-clock` 保存了选格与施法后的时钟。`-effect-clock` 补录使用同一输入存档，在投递确认键前及施法中分别读取原版战场的连续内存区。Windows 用例据此在对应的地形和角色动作时钟投递确认键。20 号轮换多个状态图标时，`sub_2CDA0 @0x2cda0` 每推进 25 次小像动作切换图标，`sub_2CCD0 @0x2ccd0` 按防御、攻击、命中、中毒、禁咒的顺序选择图标。每次施放的选格、起手和三轮浮字须在同一份原版实录中按序匹配整窗。报告分别保留各份实录的匹配结果。21 号另查选人、落点、出发和到达四张整窗。

20 号的 `-popup-clock` 实录另在攻击、防御、命中浮字显示时读取原版队列。三轮分别有 9、6、9 个字形，对应角色动作计数 676、696、716。`ATTACK.BIN`、`DEFENSE.BIN`、`ACCURACY.BIN` 保留当时的角色和地形时钟、目标及字形号。逻辑回归从原始文件重新读取这些值，再比对施法后的整份单位表。若窗口用例在选格时等不到原版记录的时钟组合，会查找一张施法前逐像素相同的完整画面，再按两边实际的水面换色周期折算送键间隔。报告保留该帧、周期与送键时差。施法后的五个检查点仍须按序匹配同一份原版实录。

20 号的选格绘制在 DOSBox-X 的 `cycles=fixed 20000` 下校准。`field-spell20-render-clock` 和 `field-spell20-render-clock-b` 是此配置下两次独立施法的实录。`field-spell20-target-raster/target-raster.json` 保存五次连续绘制的原版指令时间。在 (9, 17) 绘制三格范围的 21 张 `CUSOR.CEL` 图块，单次耗时 1.00 至 1.03 毫秒。两次窗口实录中，选区外同一块水面的平均换色周期分别为 227.78 和 228.57 毫秒。旧实录使用 `fixed 60000`，仍可按各自的随机状态核对施法结算。

Windows 用例还会在法术列表等待。原版与移植版在此处都保留水面颜色，队员继续播放待机动作。随后用普通确认键进入选格，按同一次原版施法的水面颜色和小像动作检查完整画面。报告中的 `target_water_period_ms` 记录确认前约 1.9 秒内的平均换色间隔，允许相差一帧 60 Hz 窗口采集时间。

`field-spell20-popup-raster` 在原版每次提交浮字画面后读取时钟和队列。三轮各有 22 帧，相邻两帧约隔 42.8 毫秒。逻辑用例逐帧核对对应目标和字形。窗口用例还会分别比较每轮第 2 至 22 帧的总耗时，结果记录在 `popup_period_ms`。两项指令计时用例均通过正常输入触发施法。

```powershell
foreach ($id in 20,21) {
    $out = Join-Path $reference "field-spell$id-effect-clock"
    if (Test-Path (Join-Path $out 'SHA256SUMS')) { continue }
    & $driver run-job 240000 python -B tests/platform/windows/fdps_record_field_items.py "--spell$id" $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" $out
    if ($LASTEXITCODE) { throw "$id 号法术取证失败" }
}
$popup = Join-Path $reference 'field-spell20-popup-clock'
if (!(Test-Path (Join-Path $popup 'SHA256SUMS'))) {
    & $driver run-job 240000 python -B tests/platform/windows/fdps_record_field_items.py --spell20-popup-clock $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" $popup
    if ($LASTEXITCODE) { throw '20 号法术浮字取证失败' }
}
foreach ($name in 'field-spell20-render-clock','field-spell20-render-clock-b') {
    $out = Join-Path $reference $name
    if (Test-Path (Join-Path $out 'SHA256SUMS')) { continue }
    & $driver run-job 240000 python -B tests/platform/windows/fdps_record_field_items.py --spell20-render-clock $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" $out
    if ($LASTEXITCODE) { throw "$name 取证失败" }
}
foreach ($kind in 'target','popup') {
    $out = Join-Path $reference "field-spell20-$kind-raster"
    if (Test-Path (Join-Path $out 'SHA256SUMS')) { continue }
    & $driver run-job 245000 python -B tests/platform/windows/fdps_record_field_items.py "--spell20-$kind-raster" $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" $out
    if ($LASTEXITCODE) { throw "20 号法术 $kind 计时失败" }
}
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_field_spell(20|21)(-clock|-effect-clock|-popup-clock|-render-clock(-b)?|-(target|popup)-raster|_window)?$' --no-tests=error --output-on-failure -j1
```

#### 裂地术

第 11 关中房和第 27 关队员 5 都会使用 10 号法术。原版 `sub_288F0 @0x288f0` 扣除 45 MP，播放 `MISC.VFS/EARQU.WAV`，为 25 次地图刷新分别取横、纵偏移。镜头复位后，`MISC.VFS/EMG10.SAF` 在所有目标上播放。`sub_28320 @0x28320` 先投命中，再判断五种地震免疫职业。击倒时显示投出的伤害值，HP 最低为 0。

中房用例从同一个首回合档手动结束回合。主角位于范围外，队员 1 剩 1 HP，队员 6 免疫地震。两份原版录制覆盖队员 1 被击倒和法术落空。首领分别追到 (7, 10) 和 (6, 6)，均剩 1,355 MP。Windows 用实际发生的结果选择对应原版录制，对照起手闪光、震屏、落石、交还控制、CD 曲目和第 2 回合的完整存档。无窗口用例逐次检查 25 对偏移、两名目标的随机调用和全部 800 字节单位记录。

玩家用例从第 27 关第 3 回合档开始。队员 5 有 45 MP，位于 (13, 18)，六格范围内只保留两名地震免疫的敌人。在 (6, 18) 确认无效，取消可回到法术清单。重新选择后在 (9, 18) 确认，作用范围仍取自 (13, 18)。原版只扣除施法者的 MP 并写行动位。无窗口用例比对 52 名单位的全部 4,160 字节，另测 44 MP 和范围内无敌人的情况。

11 号「封神裂震」使用同一队员已经学会的法术。专用存档将 MP 设为 95，八格范围内保留四名免疫敌人。在 (4, 18) 确认无效，在 (9, 18) 确认后仍以施法者为中心。原版先将 `MAG11.SAF` 混入冻结的战场，再在清空的背景上播到片尾。地图从白光恢复后才播放 `EARQU.WAV`，震屏 25 次，向四名目标绘制 `EMG10.SAF`。窗口用例按顺序比对实录画面，无窗口用例核对 95 MP、四个 `MISS` 和完整单位记录。

录制时在最后一次确认前保留两秒瞄准画面。Windows 用例用水色、范围外敌军的待机动作和定身单位的位置对齐输入，再比较选格、取消与起手闪光的完整窗口。若本机保留的是早期录制，可用同一条录制命令将输出改为 `field-player-quake-timing`。比较程序核对两份录制的起始存档及施法后单位记录相同后，使用含按键前画面的录制。

```powershell
& $driver run-job 240000 python -B tests/platform/windows/fdps_record_ai_mode11.py --quake $driver $emulator $install $cd1Cue "$reference/event44-cross-disc-turn3" "$reference/field-ai-quake"
& $driver run-job 1200000 python -B tests/platform/windows/fdps_record_ai_mode11.py --quake $driver $emulator $install $cd1Cue "$reference/event44-cross-disc-turn3" "$reference/field-ai-quake-alternate"
& $driver run-job 240000 python -B tests/platform/windows/fdps_record_field_items.py --player-quake $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-player-quake"
& $driver run-job 240000 python -B tests/platform/windows/fdps_record_field_items.py --player-quake11 $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-player-quake11"
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_field_(ai_quake(-alternate)?|player_quake(11)?)(_window)?$' --no-tests=error --output-on-failure -j1
```

#### 镇魂之歌

从第 27 关第 3 回合的原版存档续玩。队员 1 尤利安在 (12, 17)，已学会八个法术。选择最后一项「镇魂之歌」，取消并确认单位数据未变，再选择同一法术，在 (12, 18) 确认。原版先在地图播放 `MISC.VFS/EMG33-1.SAF`，再对 11 人播放 `MISC.VFS/EMG33.SAF`。核对两段动画内的三次音效，法力从 313 降至 258，经验从 60 升至 90，四名伤员回满。其余单位字节保持原值。

无窗口用例从实录中读取随机数和 11 组浮字，按目标顺序重放并比对完整单位记录。Windows 用例对选格、星芒和目标光球分别比较 640×400 整窗。可从同一原档再录一次，将第二次的输出目录命名为 `field-spell33-timing`。窗口用例核对两次原档、施法结果与目标顺序相同后，可使用其中一份实录同时比对星芒和光球。

`field-spell33-clock` 另存确认前与星芒期间的原版时钟。Windows 在法术列表和选格时等待相应的小像动作与水色，再通过游戏窗口确认。选格、中央星芒和目标光球必须依次匹配同一份原版实录。

```powershell
& $driver run-job 240000 python -B tests/platform/windows/fdps_record_field_items.py --spell33 $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-spell33"
$clock = Join-Path $reference 'field-spell33-clock'
if (!(Test-Path (Join-Path $clock 'SHA256SUMS'))) {
    & $driver run-job 240000 python -B tests/platform/windows/fdps_record_field_items.py --spell33-clock $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" $clock
    if ($LASTEXITCODE) { throw '镇魂之歌时钟取证失败' }
}
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_field_spell33(-clock|_window)?$' --no-tests=error --output-on-failure -j1
```

#### 轰神炮

从同一份第 27 关第 3 回合存档选择 (13, 19) 的盖亚。他只学会了「轰神炮」。取消第一次选格，重新选择后将准星移至 (18, 16)。原版依次命中槽位 18 和 27，剩余 HP 分别为 355 和 518。盖亚消耗 75 MP，获得 12 点经验。无窗口用例从原版按键前后的随机数和命中帧时长重放两次伤害，再核对全部 52 名单位的记录。

战斗中，`MISC.VFS/MS29.SAF` 在出招、换敌和最后一名目标受击后连续播放，单独绘制的红云不触发音效。施法姿态、起手和命中音效分别取自 `FIGHT.VFS/MAGIC009.SAF`、`MISC.VFS/MB29.SAF` 和 `MISC.VFS/ML29.SAF`。Windows 用例按游戏时钟投递确认键，对齐第一名敌人受击后的血条长度。依次比较选格、首名敌人受击、第二名敌人的绿甲进入左侧边缘和交接后的 640×400 整窗，并用当次随机数独立核对两次伤害。

```powershell
& $driver run-job 240000 python -B tests/platform/windows/fdps_record_field_items.py --spell29 $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-spell29"
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_field_spell29(_window)?$' --no-tests=error --output-on-failure -j1
```

#### 带背景动画的战斗法术

26–31、34–36、38、39 号在原版的决斗画面中播放独立的背景动画。以第 27 关第 3 回合存档为起点，27、31、34、36 号用原档已习得的法术，其余单目标用例在副本内设置习得位。各副本中的敌人有足够 HP 播完受击动画。录制报告逐项记录改动、按键、施法前后的随机状态、实际伤害及 52 条单位记录。39 号的这份实录保留了耗魔后落空的结果。

31 号另有一份双目标存档。施法者在 (13, 17)，初选焦点在 (16, 17)。把准星移回 (14, 17) 确认，原版由近到远击中槽位 32、14，分别造成 1,059 和 1,124 点伤害，扣除 35 MP。用例按相同顺序重放两个投点，包含准星后方的远敌。26、31、35 号在取消和确认直线选格时都会播放 `MISC.VFS/BASEWAV.VFS/CHESS.WAV`。

下列命令使用前文的驱动、模拟器、安装目录和原版证据目录。重新取证时只生成当地缺少的用例。Windows 实窗用施法者 MP 槽的变化定位原版命中动画的首拍，依次比较选格、起手、命中和收尾的 640×400 整窗。伤害按当次随机状态复算，音效按原盘 SAF 帧记录的来源和顺序核对。

```powershell
foreach ($spell in '26','27','28','30','31','31-ray','34','35','36','38','39') {
    $destination = Join-Path $reference "field-spell$spell"
    if (Test-Path (Join-Path $destination 'SHA256SUMS')) { continue }
    & $driver run-job 240000 python -B tests/platform/windows/fdps_record_field_items.py "--spell$spell" $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" $destination
    if ($LASTEXITCODE) { throw "法术 $spell 的原版取证失败" }
}
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_field_spell(2[6-9]|30|31(-ray)?|3[3-689])(_window)?$' --no-tests=error --output-on-failure -j1
uv run --no-project --with unicorn python -B tools/ida/verify_fdps_duel_spells.py $install $reference
```

#### 地震和直线道具

以第 27 关第 3 回合的独立存档，从背包依次使用 198、203、190、199、99 号。前两件地震道具分别命中两人和一人。190 号向西命中五人，199 号向北命中四人，99 号向西命中三人。参照存档提高可能倒地的敌人的 HP，保留每次的完整伤害。199 号的两名远端目标在镜头外，通过 HP 差值和随机序列核对。会话用例在原版伤害取数相位重放，每次行动后逐字节比对 52 名单位的 4160 字节记录。

Windows 实窗用例使用相同的存档和按键。以原版截图中的固定地形测量两段地震，分别核对 25 次位移、稳定区域的实际像素、复位后的浮字以及 `MISC.VFS/EARQU.WAV`。190 号对照 `EMG00.SAF` 的可见像素和音源，199、99 号直接显示红色伤害数字。五次均核对回场镜头、光盘音轨及行动后的保存限制。

```powershell
& $driver run-job 340000 python -B tests/platform/windows/fdps_record_field_items.py --quake-rays $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-quake-rays"
uv run --no-project --with unicorn python -B tools/ida/verify_fdps_field_items.py $install "$reference/field-mp/fixture.sav" "$reference/field-quake-rays/fixture.sav"
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_field_quake_rays(_window)?$' --no-tests=error --output-on-failure
```

#### 战场条件道具

从第 27 关第 3 回合制作三份存档。A 组依次由三名身份不符的队员使用 164、173、187 号，再由队员 7 使用 164 号、队员 6 使用 187 号。B 组让队员 7 使用 173 号，并让队员 6 在缺少 163 号材料时使用 187 号。C 组把材料放到所选道具前一格，与 A 组的后一格互为对照。

原版在首张对白显示时记录单位表，8 次操作均保留用前的 52 条记录。每次收框后再取整表，同原程序机器码和移植版会话逐字节核对。窗口测试从背包选择目标，在地形色带与原版一致时确认。16 张对白页和 8 次回到战场均比对 640×400 的完整窗口帧。173 号成功时第二页自动收起，测试在上一页按原版队员步态送出翻页键。

首次采集 B 组后，可在同一存档中用不同步态翻页，补录最后一页的完整窗口帧。脚本从第一份记录读取输入时的地图，补采保存在其 `auto-page-*` 子目录。回归同时校验两份记录的原盘来源、存档、使用后的单位表和图像摘要。

```powershell
foreach ($group in 'a','b','c') {
    & $driver run-job 340000 python -B tests/platform/windows/fdps_record_field_items.py "--story-$group" $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/field-story-$group"
    if ($LASTEXITCODE) { throw "field-story-$group failed" }
}
$base = "$reference/field-story-b"
$record = Get-Content -Raw "$base/report.json" | ConvertFrom-Json
$pages = @($record.states.'item173-543'.frames.'item173-543-page1'.PSObject.Properties.Value)
foreach ($image in $pages[0,2,5]) {
    $name = [IO.Path]::GetFileNameWithoutExtension($image)
    & $driver run-job 240000 python -B tests/platform/windows/fdps_record_field_items.py --auto-page "$base/$image" $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$base/auto-page-$name"
    if ($LASTEXITCODE) { throw "auto-page-$name failed" }
}
uv run --no-project --with unicorn python -B tools/ida/verify_fdps_field_items.py $install "$reference/field-mp/fixture.sav" "$reference/field-story-a/fixture.sav" "$reference/field-story-b/fixture.sav" "$reference/field-story-c/fixture.sav"
cmake -S . -B build/fdps-common-windows
cmake --build build/fdps-common-windows --config Release --target fdpssdl fdps_opening_reference_test
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_field_story_[abc](_window)?$'
```

#### 首村酒馆

用 CD2 从标题读入手工槽 3，回到第 1 关村庄。按右选中酒馆，确认进入，首次显示通用片段 512。选择交谈后，按确认逐页读完 `FDETXT02.TXT` 的片段 6，随后显示片段 513。按 Esc 回到酒馆招牌，再次进入会重新显示欢迎语。原版采集核对酒馆背景、原字库的逐页文本、11 个按序窗口检查点及操作前后活动档的 SHA-256。

同一存档另有 18 个服务检查点。玩家在酒馆保存至槽 1，按 Esc 返回，先后取消读档和退出游戏，再从槽 1 读回酒馆招牌。回归核对手工槽的时间戳字段、校验和及完整存档，读回的队伍有 1 人，持有 507 元，关号为 1。

Windows 移植版的两条路线均已通过整窗对照。时间戳随实际保存时刻改变，用例先核对四个日期时间字段和其余存档字节，再把本次写出的档交给隔离的原版读取，核对保存后及两次打开读档槽时的完整画面。背景音乐使用 CD2 的第 02、03 轨，光标和读写槽分别核对安装归档中的 `BEEP.WAV` 和 `SURE.WAV`。

如果首次原版录制未出现对应的边框和菜单颜色组合，用例会用同一份带时间戳的存档重进酒馆，打开保存和读档选单，直至取得相同整窗。补录按存档 SHA-256 存放在 `village-tavern-saved-slots` 下，可复核同一次移植版采集。

确认退出的路线有 14 个窗口检查点。进入交谈后松开按键，三页文本各等待 100 个游戏时钟，随后回到酒馆命令。向左绕到退出并确认，出现片段 497。第 1 关从 CD2 退出会先显示换盘提示。原版在切至 CD1 后按确认，显示等待文字，播放 CD1 第 14 轨后关闭。移植版使用相同存档和操作，逐项核对整窗、音源、存档保持及正常退出码。

第四条路线从同一酒馆选择读档槽 2，直接进入第 27 关。10 个整窗检查点覆盖选槽、`ICON27.DAT` 第一个对白指令和 `FDETXT28.TXT` 的片段 9。原版与移植版均使用 CD2 的第 02、03、05 轨。读回的 12 名队员和 34,954 元与原版槽头一致，原存档保持原样。

特殊日期用例从事件 44 存档的副本读入手工槽 3。准备工具释放领队背包的最后两格，将该槽的事件标志清零。DOSBox-X 在客体内设定 1998-01-28，并回读日期。原版经过两页说明后播放 `MISC.VFS/BONUS-1.SAF`，按空格让转盘减速。用例核对领奖提示、告别、保存到槽 1 和同日再次进店，共 17 个整窗检查点。日期测试程序向同一游戏入口提供原版存档的日期和时分，因此两端的存档可以逐字节比对。

`--all-stops` 从同一份存档重复正常进店和按键，收录十种停帧各自的领奖与告别整窗。再次执行会复用已有录制。上半屏用于识别是否已经录到这个停帧，窗口验收比对全部 640×400 像素。CD2 使用第 02、03 轨，转盘声来自每个动画帧引用的 SAF 内置样本 0。

原版指令另用槽 2 的五名队员验证满包、背包中间有空位和关号 23 的边界。逐一改变八个背包格的占用组合，核对 1,024 份完整名册和资金，另查十个停帧各自选出的提示语。

读档界面的边框随游戏时钟变化，八种菜单色只在选单内轮换。补录用同一份存档在村庄停留不同时间，再进酒馆依次选槽 1、2。四次进店后，每个槽都取得了 42 张不同的原版整窗画面。原先未匹配的两段移植版录制，在松键后都找到了 14 张逐像素相同的画面。本地缺少这组录制时，第 27 关酒馆用例会在启动移植版前自动补录。

```powershell
& $driver run-job 175000 python -B tests/platform/windows/fdps_record_save_menu.py --tavern $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/village-tavern"
& $driver run-job 200000 python -B tests/platform/windows/fdps_record_save_menu.py --tavern-services $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/village-tavern-services"
& $driver run-job 175000 python -B tests/platform/windows/fdps_record_save_menu.py --tavern-quit $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/village-tavern-quit" $cd1Cue
& $driver run-job 155000 python -B tests/platform/windows/fdps_record_save_menu.py --tavern-late $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/village-tavern-late"
& $driver run-job 265000 python -B tests/platform/windows/fdps_record_save_menu.py --tavern-slot-phases $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/village-tavern-slot-phases"
& $driver run-job 4780000 python -B tests/platform/windows/fdps_record_tavern_bonus.py --all-stops $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/village-tavern-bonus"
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_tavern_bonus.py "$install/FDPS.EXE" "$reference/village-tavern-bonus"
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_tavern' --no-tests=error --output-on-failure
```

#### 首村教堂的队员资料和转交

两端都从标题读手工槽 3。两名队员中，一人习得九个法术，另一人背包为空且未学法术。先在教堂查看两人的资料，再取消一次转交，重新选药草送给另一人，最后到酒馆写入槽 1。共核对 35 个 640×400 整窗检查点、CD2 第 2 和第 3 轨、菜单音效及完整存档。原版客体日期设为 1998-01-27，SDL 日期测试程序使用原版存档的日期和时分。补录存档菜单动画时用同一份未写入或写入后的存档，重新打开原版菜单采集完整窗口。

```powershell
& $driver run-job 400000 python -B tests/platform/windows/fdps_reference_church_services.py $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/village-church-services"
cmake -S . -B build/fdps-common-windows
cmake --build build/fdps-common-windows --config Release --target fdps_tavern_clock_test fd2_field_play_input_driver
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_church-services_window$' --no-tests=error --output-on-failure
```

#### 队员资料的小像动画

使用上一节的 `CHURCH.SAV` 从标题读取槽 3。领队有九个法术，可以核对物品页、两页法术和返回名单的顺序。在选人画面先读取游戏时钟与 Watcom 随机状态，随后通过窗口按键选择队员。DOSBox-X 在 `sub_170C0 @0x170f4` 读取原版 `rand` 的返回值，SDL 从同一处逻辑记录抽数前后的状态。两端均由游戏时钟自然推进随机数。

原版两次命中时的返回值为 20400 和 5200。第一条路线在页底转身时按右键，第二条路线等小像走回上方、影子独自显示一拍并恢复站立后再按。两条路线都继续翻过两页法术，再返回名单。窗口回归逐像素比较相同姿态的 640×400 实际 WGC 画面，核对翻页、两次开关面板的音效来源和输入档字节。另用原版 x86 指令逐拍绘制两名队员的三种脚步姿态，核对 516 幅完整索引画面，包括上下倒置时的透明像素。

```powershell
& $driver run-job 420000 python -B tests/platform/windows/fdps_reference_inspect_jump.py --record $driver $emulator $install $cd2Cue "$reference/village-church-services" "$reference/village-inspect-jump"
uv run --offline --no-project --with unicorn --with pillow python -B tools/ida/verify_fdps_inspect_portrait.py $install "$reference/village-inspect-jump"
cmake -S . -B build/fdps-common-windows
cmake --build build/fdps-common-windows --config Release --target fdpssdl fd2_field_play_input_driver
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_inspect_jump_window$' --no-tests=error --output-on-failure
```

#### 教堂转职的成长提示

成功和拒绝两条路线共用首村手工槽 3。准备工具只把领队从 4 级升到 20 级，并重算存档校验和。两端跳过片头、从标题读档，走进教堂选择转职，最后到酒馆写入槽 1。DOSBox-X 使用隔离副本，SDL 日期测试程序使用原版存档记录的日期和时分。

成功路线在确认后持续采集 640×400 整窗，直到教堂命令菜单再次出现。用原版字库识别移动、攻击／防御／命中、HP／MP 三页和随后「无人可转职」的提示。每页须匹配至少四张不同的原版整窗帧，覆盖等待图标的四种姿态。原版三页的可见时长均约 3.9 至 4.0 秒，换页的收框、开框约需 0.23 至 0.33 秒。用 WGC 相邻帧夹住各次出现和消失的时刻，再对照两端可见时长与换页时间，允许一个 40 毫秒游戏时钟周期的差距。首胜后的教堂用例另外用 A、空格和 Esc 主动翻过三页。

取消路线先从候选名单按 Esc，重新进名单，在转职确认框选「否」，再从名单返回。两条路线分别与原版核对完整存档。成功时按原版表独立校验六项增量和新职业；取消时用输入槽核对名册、资金和所有其他有效字段。

四条道具路线保留领队的装备和 507 元，仅调整等级与药草所在的背包格。三种道具同时存在时领队使用 219 号转为职业 3。只有 224、225 号时优先选 224 号，领队得到与普通转职相同的职业 1，两个道具都保留。只有 225 号时转为职业 2，消耗最靠前的一件。第四条把第三格标空，在第四格放 225 号、末格放 219 号。原版只检查前七格，所以领队转为职业 2。每条路线都从标题开始，核对成长文字、等待时序、动画声源与酒馆写入的整份存档。

职业 1、3 的转职光效使用 `MISC.VFS/MAGIC0GG.SAF`，第 1、14、28 帧引用样本 0、1、2。职业 2 使用 `MISC.VFS/MAGIC0BB.SAF`，最后一个样本位于第 32 帧。首尾两个有声帧各持续两拍，回归核对实际播放的五次样本顺序。

```powershell
& $driver run-job 260000 python -B tests/platform/windows/fdps_reference_church_services.py --promotion $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/village-church-growth"
& $driver run-job 260000 python -B tests/platform/windows/fdps_reference_church_services.py --decline $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/village-church-decline"
foreach ($case in 'rank219','rank224','rank225','rankgap') {
    & $driver run-job 260000 python -B tests/platform/windows/fdps_reference_church_services.py "--$case" $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/village-church-$case"
    if ($LASTEXITCODE -ne 0) { throw "原版录制失败 $case" }
}
cmake -S . -B build/fdps-common-windows
cmake --build build/fdps-common-windows --config Release --target fdpssdl fdps_tavern_clock_test fd2_field_play_input_driver fdps_opening_reference_test
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_church(_window|-(growth|decline|rank219|rank224|rank225|rankgap)_window|_.*_save)$' --no-tests=error --output-on-failure
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_church_ranks.py "$install/FDPS.EXE" "$reference/village-church-growth"
```

五条 `_save` 回归也可在 Linux 运行，逐字节检查转职后原版槽 1 的 80 字节队员记录。最后一条命令从槽 2 取九名原版队员，只在内存中重排背包、调整等级和图标，执行原版候选名单指令。3,072 组名册覆盖八格的全部占用组合、三种道具的六种先后顺序，以及已转职或等级不足的队员。检查 27,648 次队员资格和 28 种角色与转职槽组合。

#### 武器店和隐藏商店

换装用例从首村手工槽 3 出发，在武器店换武器，经隐藏入口换防具，最后到酒馆写入槽 1。原版和 SDL 均须通过完整窗口比较，保留两件新装备、507 元及相同的存档字节。检查还包括职业不符、消耗品、重复装备、空包提示自动返回、背包光标循环与取消。音效按实际播放的 `BEEP.WAV`、`OPWIN1.WAV`、`EQUIP.WAV` 和 `SURE.WAV` 核对。

隐藏入口用例只把手工槽 3 的关号改为 4，并更新校验和。先输入首村按键，再输入 `S O S O A R`。第二个 S 重新开始匹配，末键 R 才移到隐藏招牌。进店及返回后核对存档。两条路线分别使用各自的原版介质、输入和 WGC 记录。

```powershell
cmake --build build/fdps-common-windows --config Release --target fdpssdl fdps_tavern_clock_test fd2_field_play_input_driver
& $driver run-job 450000 python -B tests/platform/windows/fdps_reference_church_services.py --shop-equip $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/village-shop-equip"
& $driver run-job 225000 python -B tests/platform/windows/fdps_reference_church_services.py --hidden-keys $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/village-hidden-keys"
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_(shop-equip|hidden-keys)_window$' --output-on-failure --no-tests=error
```

隐藏入口的 24 行按键表可用下列命令直接核对原版指令。每个可能的输入进度都尝试扫描码 1 至 126，覆盖 20 行有效入口与 4 行空表。营业清单测试独立解码 `FIELD.VFS` 的 30 份商品表和 `MISC.VFS` 的价格，与游戏实际读取的 90 组结果逐项比较。

```powershell
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_village_keys.py "$install/FDPS.EXE"
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_village_stock$' -V --no-tests=error
```

#### 商店交易边界

交易用例从首村手工槽 3 开始。领队的八格背包已满，第二名队员背包为空，全队有 29 元。先尝试买 30 元的药草、卖出空背包里的物品、把药草交给背包已满的队员。再进武器店分别保留旧剑、同意折价但无力补差、拒绝退款，最后接受用 115 号防具换购 113 号防具。原版的 65 个检查点包含提示按键关闭、自动消失、光标返回、进酒馆和保存。两端均核对 CD2 第 2、3 轨和菜单、道具窗口、收款及保存音效来源。

两次折价失败都会在原报价下面显示提示。确认前用 WGC 等待原版记录中相同的按钮动画帧，再向当前窗口发键。确认后的按钮保持原相位，提示图标继续活动。每个检查点比较完整的 640×400 窗口。另将解密后的结果与起始存档独立核对，最后比较两端写入的全部 22,987 字节。

教堂的独立用例直接读取同一来源的原版手工槽，队伍只有等级 4 的领队。选择转职后等待自动返回，再次选择后按 A 返回，最后离开教堂。录制结束时核对存档与输入文件一致。

```powershell
& $driver run-job 480000 python -B tests/platform/windows/fdps_reference_church_services.py --shop-trade $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/village-shop-trade"
& $driver run-job 180000 python -B tests/platform/windows/fdps_reference_church_services.py --no-ranks $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/village-church-no-ranks"
cmake -S . -B build/fdps-common-windows
cmake --build build/fdps-common-windows --config Release --target fdpssdl fdps_tavern_clock_test fd2_field_play_input_driver
ctest --test-dir build/fdps-common-windows -C Release -R '^fdps_original_(shop-trade|church-no-ranks)_window$' --output-on-failure --no-tests=error
```

#### 标题手工读档

`fdps_original_manual_load_window` 使用上述首战存档覆盖三个空槽，使用同一份事件 44 存档覆盖三个有内容的槽。原版插入 CD2，从标题选择「读档」，选中槽 1、向上绕到槽 3 并确认。用例核对两张槽位画面和村庄中领队及「entrance」招牌都已出现的画面，各须命中一张完整的 640×400 原版 WGC 帧。出村后检查进入 `ICON01.DAT`，另一次从槽 2 读回第 27 关并直接开始 `ICON27.DAT`。空槽、Esc 返回、打开槽位后文件损坏也在同一用例内验证。

原版连续帧位于 `FDPSSDL_ORIGINAL_MANUAL_LOAD_RECORDING`，默认目录为 `manual-load/`；取消读档后选中「读档」的原版标题图位于 `FDPSSDL_ORIGINAL_TITLE_SAVE_RECORDING`，默认为 `title-with-save/`。缺少连续帧时，沿用上一节的驱动、模拟器和介质参数补采，然后重新配置构建目录以注册用例。

```powershell
& $driver run-job 130000 python -B tests/platform/windows/fdps_record_save_menu.py --title-slots $driver $emulator $install $cd2Cue "$reference/event44-cross-disc-turn3" "$reference/manual-load"
cmake -S . -B build/windows-fdps-reference
ctest --test-dir build/windows-fdps-reference -C Release -R '^fdps_original_manual_load_window$' --output-on-failure --no-tests=error
```

`fdps_original_manual_chapter_window` 从同一份槽 3 存档走出村庄，依次核对 `ICON01.DAT` 的 12 页对白、章末第一次换盘提示、错盘确认后的再次提示，以及换入 CD1 后的战场、向右一格的光标和菜单。原版在提示处按 Esc 也会验盘。采集器通过本次 DOSBox-X 窗口的「DOS → Swap CD drive」切换第二份镜像，并核对实际播放的音轨。SDL 测试先把 CD2 的 `PACK.VFS` 复制到隔离盘目录，第一次验盘后再换入 CD1 的副本。

`FDPSSDL_ORIGINAL_MANUAL_CHAPTER_RECORDING` 默认指向 `manual-chapter-disc/`。收框会停在地图当时的单位步态，采集器在原版重复错盘确认，保留不同步态的完整窗口帧。已有单次记录时，将补采输出设为其 `retry-phases/` 子目录；回归同时校验两份记录的存档、程序、音轨和逐帧摘要。补采时将 `$cd1Cue` 设为与 CD1 BIN 相邻的 CUE 文件。

```powershell
& $driver run-job 500000 python -B tests/platform/windows/fdps_record_chapter_disc.py $driver $emulator $install $cd2Cue $cd1Cue "$reference/event44-cross-disc-turn3" "$reference/manual-load" "$reference/manual-chapter-disc"
cmake -S . -B build/windows-fdps-reference
ctest --test-dir build/windows-fdps-reference -C Release -R '^fdps_original_manual_chapter_window$' --output-on-failure --no-tests=error
```

2026-12-10 的 Windows x64 Release（程序 SHA-256 前 12 位 `abc67c5ec12d`）通过了该用例的 19 个整帧检查点。在同一构建上，空档开局、标题手工槽、活动存档换入 CD2 和战场系统菜单双向存读档四项窗口回归也全部通过。

#### 原版首关战败

将 `FDPSSDL_ORIGINAL_DEFEAT_RECORDING` 指向 `build/test-artifacts/dosbox-reference/fdps/first-battle-defeat/`，复用同一份原版归档和第 2 回合的活动存档。`fdps_original_defeat_window` 按键跳过厂标和影片，从标题进入「继续」，让领队待机并触发同盟中毒倒地。Windows 用 WGC 核对完整的两页对白、31 帧战败动画、16 帧淡出、战败等待和返回标题。测试同时核对帧的顺序、原样存档字节，以及 CD1 第 14 轨、`EXPLO.SAF` 第 0 个取样、`FD1.AUD` 和 CD1 第 02 轨的播放来源。

`fdps_original_defeat_presentation` 使用同一份原版记录检查战败底图与上述 47 帧的完整显存色号。原版会在收框后的最后一次战场绘制中按时钟选取单位步态，再冻结画面。`alternate-background/` 和 `idle-background/` 保存同一存档与按键顺序在另外两种步态下的原版实跑证据。窗口用例复用 `loss-path-series/` 中两页对白的不同箭头和步态画面，逐像素对照整张截图。战败演出从首帧确定所用记录，再跟同一次原版实跑的 47 帧按顺序逐帧核对。

```powershell
$recording = (Resolve-Path build/test-artifacts/dosbox-reference/fdps/first-battle-defeat).Path
cmake -S . -B build/windows-fdps-reference -DFDPSSDL_TEST_ORIGINAL=ON `
  "-DFDPSSDL_ORIGINAL_DEFEAT_RECORDING=$recording"
ctest --test-dir build/windows-fdps-reference -C Release `
  -R '^fdps_original_defeat_(presentation|window)$' --output-on-failure --no-tests=error
```

`fdps_opening_reference_test --defeat-prelude` 读取同一次 DOSBox-X 运行记录中的镜头、光标、地形与单位动画计数。按记录的状态绘制 115 帧，逐一比较所有 64,000 个显存色号。用例覆盖中毒、伤害浮字、倒地、爆炸、对白开框、两页文字和中间清屏、收框及战败动画前的底图。

```powershell
& "$bin/fdps_opening_reference_test.exe" D:/DOS/FDPS build/game-data/cd1 `
  --defeat-prelude build/reference-saves/defeat.sav build/reference-graphics/defeat-prelude
```

#### 原版首战普攻

启用 `FDPSSDL_TEST_ORIGINAL` 并设置 `FDPSSDL_ORIGINAL_ATTACK_RECORDING` 后，Windows 的 `fdps_physical_attack_window` 使用本地原版 CD1、安装资源和首战特制存档。用例跳过厂标和片头，通过「继续」进入首战，检查选敌画面、取消和重选、普攻演出、双方 HP 和行动后保存限制。选敌和攻防检查以原版 DOSBox-X 的 640×400 WGC 截图为参照，逐像素匹配整帧。测试还核对攻击样本的来源及清屏前的停播顺序。留存原版参照身份、候选窗口截图、输入收据、游戏响应和存档校验。

录制目录来自原版的首战单次击杀场景。保留 `fixture.sav`、成功的 `report.json`、`title-wgc.png`、`attack-target-wgc.bmp`、`target-series/` 和 `fight-series/`。特制存档从首战活动快照复制，目标移至 `(16,15)` 并保留 1 HP，另留一名可行动己方单位以观察行动后的保存限制。录制与测试只读访问原版资源，测试用的可写副本和 WGC 产物位于构建目录。

```powershell
$recording = (Resolve-Path build/test-artifacts/dosbox-reference/fdps/attack).Path
cmake -S . -B build/windows-fdps-reference -DFDPSSDL_TEST_ORIGINAL=ON `
  "-DFDPSSDL_ORIGINAL_ATTACK_RECORDING=$recording"
ctest --test-dir build/windows-fdps-reference -C Release -R '^fdps_physical_attack_window$' --output-on-failure --no-tests=error
```

`fdps_physical_attack_window` 仅在配置了原版录制目录时注册。`fdps_short_attack_window` 将同一存档副本的战斗演出开关设为零，核对玩家主动普攻仍播放原版战斗画面和采样。`fdps_physical_attack` 无窗口用例检查地形修正、随机取值顺序、结算失败后的重试、反击条件和存档读回。

#### 原版空档开局

`fdps_original_opening_window` 使用原版安装和 CD1，从没有 `FDE.SAV` 的目录开始。按键跳过片头后，核对标题和序章第 1、10、50、85 页的 640×400 WGC 画面。第 113 页确认前开始连续采集，直到首战第 1 回合可操作，检查全程窗口尺寸和最终战场画面。用例再通过战场菜单主动保存，核对光标、镜头和 23 条单位记录中由原程序初始化的字段。首战状态栏按原盘图块、首个单位记录及其 HP 重建三帧小像，再逐像素比较整帧。音频检查 CD1 播放顺序和 22 次 SAF 采样来源。

将 `FDPSSDL_ORIGINAL_OPENING_RECORDING` 指向本机 `build/test-artifacts/dosbox-reference/fdps/empty-new-game/`。用例按 `SHA256SUMS` 校验文件，再用原版调色板核对显存索引和对应的 WGC 截图。比较失败时保留该检查点的连续画面和取时记录。

`FDPSSDL_ORIGINAL_OPENING_PAGES` 指向本机的原版序章连续采集目录。新构建默认选用 `prologue-dialogue-through-85/`，只有旧记录时沿用 `prologue-dialogue-phases/`。录制器从空档新游戏开始，用原盘字库和剧本核对前 85 页的每次翻页，保留第 1、10、50、85 页的完整 WGC 帧。第 61 至 64 页的台词相同，还须观察上一页文字消失。旧记录只有第 1、10 页，第 50、85 页使用 `empty-new-game/` 的原版单帧。在已有构建中补采后，可用 `-DFDPSSDL_ORIGINAL_OPENING_PAGES=<新目录>` 重新配置。

```powershell
& $driver run-job 660000 python -B tests/platform/windows/fdps_record_dialogue_pages.py --prologue $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/prologue-dialogue-through-85"
```

#### 原版首关过关与第二关开场

`fdps_original_first_victory_window` 复用 `build/test-artifacts/dosbox-reference/fdps/first-victory-and-transition/` 下的本机 DOSBox-X 证据。目录包含 `fixture.sav`、`report.json`、`SHA256SUMS` 和窗口截图。测试使用原版安装和双盘资源，按键跳过片头，从首关最后一击前的特制存档进入战场。

窗口用例核对最后一击及结算、全部 61 页胜利对白、村庄、道具商店和第二关首段对白。每个检查点都要求完整的 640×400 窗口帧逐像素一致，报告记录实际匹配的原版和移植版截图。测试同时核对输入顺序、存档字节、6 次 CD 播放和攻击及退场音效的来源。

`FDPSSDL_ORIGINAL_FIRST_VICTORY_PAGES` 优先采用本机的 `first-victory-dialogue-all-pages/`。录制器通过原版字形确认全部 61 页，每页保留不同动画姿态的完整窗口帧、按键回执和来源摘要。首胜用例用同一页的原版整帧逐像素对照，避免等候单一姿态时错过原版自动翻页。已有的三页录制 `first-victory-dialogue-phases/` 仍可读取。使用已有构建目录时，可在 CMake 中显式指定新记录的路径。

```powershell
& $driver run-job 540000 python -B tests/platform/windows/fdps_record_dialogue_pages.py --all-victory-pages $driver $emulator $install $cd1Cue "$reference/first-victory-and-transition" "$reference/first-victory-dialogue-all-pages"
```

#### 第 1 关最后一击

用原版第 10 回合存档生成专用副本，保留主角正上方的最后一敌。原版录制涵盖最后一击前的战场操作和 `WIN01.DAT` 的 21 页对白。Windows 用例 `fdps_original_stage1_victory_window` 按同一顺序打出最后一击，对照 25 张整帧，再出村进入第 2 关并保存。生成专用档的方法见[触发条件与存档](../fdps/campaign-outcomes.md#七个共用胜负入口的原版指令对照)。

```powershell
$stageOne = (Resolve-Path 'build/test-artifacts/fdps-native-dispatch/stage1-last-strike/FDE.SAV').Path
& $driver run-job 330000 python -B tests/platform/windows/fdps_record_stage1_victory.py $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage-two-event" $stageOne "$reference/stage1-victory-dialogue"
& $driver run-job 430000 python -B tests/platform/windows/fdps_record_stage1_victory.py --handoff $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage-two-event" $stageOne "$reference/stage1-handoff"
```

第二条命令从同档继续出村，按 `ICON02.DAT` 的字形识别 20 页章序，记录战场光标右移前后的画面，并从系统菜单保存 `stage2.SAV`。生成后重新配置构建目录，窗口用例会读取 `FDPSSDL_ORIGINAL_STAGE1_HANDOFF_RECORDING`，比较这些整帧、六次 CD 播放来源和新档字段。

新机器可以只运行第二条命令。有两份记录时，用例先核对原程序、介质、模拟器设置和起始存档，再从同页的原版帧中匹配动画姿态。整条路线共 48 个检查点，包含 4 个战场操作、21 页胜利对白、村庄、20 页章序和两个战场光标位置。

#### 第 2 关最后一击

从第 1 关自然过关的结果档生成[第 2 关专用副本](../fdps/campaign-outcomes.md#第-2-关胜利前的对白)。将光标从 (26, 16) 移到 (7, 10) 的单位 2，原地向上攻击首领。用第 13 段的原盘字形确认两页战场对白，再采集胜利剧情。角色 1 入队后，原版在第 3 关首回合通过系统菜单保存。

```powershell
$stageTwo = (Resolve-Path 'build/test-artifacts/fdps-native-dispatch/stage2-last-strike/unit2.SAV').Path
& $driver run-job 330000 python -B tests/platform/windows/fdps_record_stage1_victory.py $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage1-handoff" $stageTwo "$reference/stage2-victory-dialogue"
& $driver run-job 330000 python -B tests/platform/windows/fdps_record_stage1_victory.py --next-strike-palette "$reference/stage2-victory-dialogue" $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage1-handoff" $stageTwo "$reference/stage2-strike-adjacent"
& $driver run-job 460000 python -B tests/platform/windows/fdps_record_stage1_victory.py --handoff $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage1-handoff" $stageTwo "$reference/stage2-handoff"
```

录制器按输入先后保存 49 个窗口检查点。从选人到第 3 关光标右移，原版依次播放 CD1 物理轨 02、14、09、03、13、08、10、14。移植版窗口用例为 `fdps_original_stage2_victory_window`。原盘逻辑用例 `fdps_original_stage2_result` 检查主角与首领各自在场、离场的四种组合、胜利前的等待、剧本和下一章的入队顺序。

原版会在最后一击期间停止地形调色，两页战场对白沿用当时的颜色。录制器保留出招前半秒的原版整帧及按键投递时刻。`--next-strike-palette` 使用同一存档，在右上方宝石下一次变色时攻击，补采相邻颜色下的原版对白。窗口用例根据宝石变色发送攻击确认键，再对照 640×400 全部像素。补采记录须与原录制的介质、程序、模拟器设置、目标和剧本一致。

#### 第 3 关最后一击

从上一关原版写出的 `stage2-handoff/stage3.SAV` 生成[第 3 关专用存档](../fdps/campaign-outcomes.md#第-3-关的友军败北条件)。标题续玩时地形栏回到左侧，光标仍在 (6, 14)。左移一格选中主角，原地向上攻击单位 18。第 4 关首回合经系统菜单保存后，用例核对三个手工槽。

```powershell
$stageThree = (Resolve-Path 'build/test-artifacts/fdps-native-dispatch/stage3-last-strike/FDE.SAV').Path
& $driver run-job 515000 python -B tests/platform/windows/fdps_record_stage1_victory.py --handoff $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage2-handoff" $stageThree "$reference/stage3-handoff"
```

原版录制保留 765 张 WGC 整帧，CD1 物理轨依次为 02、14、08、05、03、06、14、05。移植版逻辑用例为 `fdps_original_stage3_result`。Windows 窗口用例 `fdps_original_stage3_victory_window` 的 60 个检查点均匹配原版整帧，8 次播放来源一致。[存档及音效对照](../fdps/campaign-outcomes.md#第-3-关的友军败北条件)

#### 第 4 关最后一击

用 `--last-strike 4` 从 `stage3-handoff/stage4.SAV` 生成专用档。在标题续玩，左移选择主角，原地向上攻击单位 16。原版录制保留 16 个检查点、302 张 WGC 整帧，音乐按顺序使用 CD1 物理轨 02、05、20、03、20、05。[存档与判定](../fdps/campaign-outcomes.md#第-4-关的原版胜负判定)

```powershell
$stageFour = (Resolve-Path 'build/test-artifacts/fdps-native-dispatch/stage4-last-strike/FDE.SAV').Path
& $driver run-job 515000 python -B tests/platform/windows/fdps_record_stage1_victory.py --handoff $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage3-handoff" $stageFour "$reference/stage4-handoff"
```

逻辑用例 `fdps_original_stage4_result` 核对胜负优先级和友军行动锁定。窗口用例 `fdps_original_stage4_victory_window` 逐页核对过关及章序，在第 5 关保存后移动光标，通过系统菜单读回，核对整帧及下一次右移的落点。

#### 第 5 关最后一击

从 `stage4-handoff/stage5.SAV` 用 `--last-strike 5` 准备专用存档。原版经过 12 页胜利对白、村庄和 24 页章序。第 6 关章卡退场并显示地形栏后，右移到空地，经系统菜单保存。录制器用事件 9 的原版地形栏识别可操作的战场。[第 5 关存档与角色数据](../fdps/campaign-outcomes.md#第-5-关的过场角色和第-6-关入队)

```powershell
$stageFive = (Resolve-Path 'build/test-artifacts/fdps-native-dispatch/stage5-last-strike/FDE.SAV').Path
& $driver run-job 515000 python -B tests/platform/windows/fdps_record_stage1_victory.py --handoff --scene-actor $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage4-handoff" $stageFive "$reference/stage5-handoff"
```

`--scene-actor` 在胜利剧情末页读取本轮模拟器的地图 46 活动单位。主角升级路线留存 598 张完整 WGC 帧。逻辑用例为 `fdps_original_stage5_result` 和 `fdps_original_map46_actors`。

窗口用例 `fdps_original_stage5_victory_window` 使用同一支队伍的队员 2 打出最后一击。这次获得的 33 点经验保留在当前等级，两版可以直接比较下一关的 HP 和新档。以下命令生成专用档和本机的原版参照。在 Windows 构建目录重新配置后即可运行该窗口用例。可用 `FDPSSDL_ORIGINAL_STAGE5_MEMBER_VICTORY_SAVE` 和 `FDPSSDL_ORIGINAL_STAGE5_MEMBER_HANDOFF_RECORDING` 指定这两处路径。

```powershell
$member = Join-Path (Split-Path $stageFive) 'unit2.SAV'
python -B tools/ida/verify_fdps_common_victories.py $install $reference --last-strike 5 $member --attacker 2
& $driver run-job 515000 python -B tests/platform/windows/fdps_record_stage1_victory.py --handoff $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage4-handoff" $member "$reference/stage5-member-handoff"
```

#### 第 6 关最后一击

用第 2 回合的[原版专用存档](../fdps/campaign-outcomes.md#七个共用胜负入口的原版指令对照)替换上例的输入。以下命令用两份原版取证校验标题、战场地形栏、光盘和安装文件，再从光标左侧选中主角，向上攻击单位 4。

```powershell
$stageSix = (Resolve-Path 'build/test-artifacts/fdps-native-dispatch/stage6-last-strike/FDE.SAV').Path
& $driver run-job 430000 python -B tests/platform/windows/fdps_record_stage1_victory.py --handoff $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/turn-event-9" $stageSix "$reference/stage6-handoff"
```

记录包含 `WIN06.DAT` 的 17 页对白、村庄、`ICON07.DAT` 的 32 页章序和第 7 关首回合存档。DOSBox-X 播放 CD1 物理轨 02、10、16、03、18、10、15。第 18 轨在地图 48 的对白期间循环，原版光驱日志会再次登记该轨。重新配置 Windows 构建目录后可运行 `fdps_original_stage6_victory_window`。它使用同一存档比较各页整帧、音频来源、战场光标和系统菜单写出的存档。

录制时会在胜利第一页停留 2.2 秒，保留等待箭头在内的不同整帧。若已有的章间记录仅含该页第一帧，可去掉上例的 `--handoff`，并将输出目录改为 `stage6-victory-dialogue`。窗口用例会核对两次录制的盘、原程序、模拟器和存档身份，再使用同一页的额外取样。

#### 第 7 关最后一名友军撤离

使用原版事件 13 的第 3 回合存档准备专用副本。在标题续玩后，向右移动光标并选行军。单位 15 走到出口，两段对白依次触发计数和赠礼。胜利对白仍在等键时，录制器读取活动单位、撤离计数和当前结果。出村后的第 8 关章序在第 20 页等键处切换 WGC 会话。相同台词连续出现时，先核对前一页已收起，再识别新页。[存档、胜负条件与奖励](../fdps/campaign-outcomes.md#第-7-关的救援判定)

```powershell
$rescue = 'build/test-artifacts/fdps-native-dispatch/stage7-objective/FDE.SAV'
python -B tools/ida/verify_fdps_common_victories.py $install $reference --stage7-rescue $rescue
& $driver run-job 475000 python -B tests/platform/windows/fdps_record_stage7_rescue.py $driver $emulator $install $cd1Cue $reference $rescue "$reference/stage7-rescue"
```

重新配置构建目录后，`fdps_original_stage7_rescue_departure` 从这份存档行军并送出最后一名友军。用例在赠礼对白结束后核对原版活动单位的 1,600 字节，包括接收者的武器、防具和新物品所在的格子。`fdps_original_stage7_result` 用第 3、4 回合的 1,152 组条件验证胜负写入时点。

地图 55 的角色 155 是过场模板。补录在 `ICON08.DAT` 第 11 页停下，保存当时两个活动单位的 160 字节。移植版用同一份救援存档比较该页的已初始化字段。实窗用例继续走到第 8 关，向右移一格并保存，核对对白、CD 曲目、音效和存档。

```powershell
& $driver run-job 475000 python -B tests/platform/windows/fdps_record_stage7_rescue.py $driver $emulator $install $cd1Cue $reference $rescue "$reference/stage7-scene55" --scene-actors
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_(stage7_(result|rescue_departure|rescue_window)|map55_actors)$'
```

#### 第 8 关最后一击

原版从第 7 关救援结果档准备最后一击。主角击倒单位 8 后，走完 7 页胜利对白、村庄及第 9 关的 77 页章序。长章序每 14 页在等键处切换 WGC 会话。第 9 关首回合左移至 (2, 3)，该格与主角起点都是高台。地形栏的字形与原版事件 15 第 3 回合同一格的窗口记录相符。[判定与结果档](../fdps/campaign-outcomes.md#第-8-关的两名受保护队员)

```powershell
$stageEight = 'build/test-artifacts/fdps-native-dispatch/stage8-last-strike/FDE.SAV'
python -B tools/ida/verify_fdps_common_victories.py $install $reference --last-strike 8 $stageEight
& $driver run-job 740000 python -B tests/platform/windows/fdps_record_stage1_victory.py --handoff $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage7-rescue" $stageEight "$reference/stage8-handoff"
```

重新配置后，`fdps_original_stage8_victory_window` 在同一窗口按键打出最后一击，核对全部 91 个检查点、攻击与退场音效、7 次 CD1 播放，以及第 9 关的活动存档和手工槽。非窗口用例 `fdps_original_stage8_result` 另核对两名队员的败北优先级、胜利剧本与部署结果。

#### 第 9 关出口

从第 8 关原版结果档准备最后一步撤离。Windows 和 DOSBox-X 在同一存档选中主角，下移到 (3, 23) 并待机。42 个检查点覆盖八名敌人退场前的操作、14 页胜利对白、村庄、20 页章序及第 10 关首回合。另核对退场和剧情音效来源、八次 CD1 播放，以及实际写出的活动存档。[胜负条件与结果档](../fdps/campaign-outcomes.md#第-9-关的出口)

```powershell
$exitSave = 'build/test-artifacts/fdps-native-dispatch/stage9-exit/FDE.SAV'
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_common_victories.py $install $reference --stage9-exit $exitSave
& $driver run-job 440000 python -B tests/platform/windows/fdps_record_stage9_exit.py $driver $emulator $install $cd1Cue $reference $exitSave "$reference/stage9-handoff"
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error -R '^fdps_original_stage9_(result|victory_window)$' --output-on-failure
```

#### 第 10 关最后一击与房间选择

用上一关原版新写的存档准备最后一击。原版从村庄进入地图 52 后，可单独在首段对白读取全部 19 个过场单位。完整录制在两次提问处按键，核对实际进入的房间、第一回合保存的对手以及光标位置。三条路线分别用 `--room 1`、`--room 2`、`--room 3`，各录入独立目录。[对白与部署组](../fdps/campaign-outcomes.md#第-10-关的保护目标和第-11-关房间选择)

```powershell
$strike = 'build/test-artifacts/fdps-native-dispatch/stage10-last-strike/FDE.SAV'
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_common_victories.py $install $reference --last-strike 10 $strike
& $driver run-job 440000 python -B tests/platform/windows/fdps_record_stage1_victory.py --scene-actor $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage9-handoff" $strike "$reference/stage10-scene52"
foreach ($room in 1, 2, 3) {
    $name = if ($room -eq 1) { 'stage10-handoff' } else { "stage10-handoff-room$room" }
    & $driver run-job 490000 python -B tests/platform/windows/fdps_record_stage1_victory.py --handoff --room $room $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage9-handoff" $strike "$reference/$name"
    if ($LASTEXITCODE) { throw "第 $room 条房间路线录制失败" }
}
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_(stage10_(result|victory_window|room[23]_window)|map52_actors)$'
```

重新配置 Windows 构建后，三个窗口用例分别从同一份最后一击存档开始。房间询问必须同时匹配文字、绿色对话框、头像和选项，比较取自两个窗口的整帧。每条路线都在第 11 关首回合保存，随后在同一窗口读回并移动光标。

#### 第 11 关最后一击

从左房的原版第 11 关结果档准备最后一击。主角在 (7, 9)，目标在其正上方。八个道具槽已满，等原版显示替换选项后按 Esc，核对放弃掉落的对白。原盘的 `WIN11.DAT` 在地图 53 显示 6 页胜利对白，离村后的 `ICON12.DAT` 有 14 页。录制器等待地形栏和主角小像出现，再右移一格保存。Windows 的 30 个整帧检查点逐像素匹配。中房和右房的逻辑对照使用各自的原版存档。[原版胜负入口](../fdps/campaign-outcomes.md#第-11-关的最后一敌)

```powershell
$strike = 'build/test-artifacts/fdps-native-dispatch/stage11-last-strike/FDE.SAV'
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_common_victories.py $install $reference --room 1 --last-strike 11 $strike
& $driver run-job 450000 python -B tests/platform/windows/fdps_record_stage1_victory.py --handoff $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage10-handoff" $strike "$reference/stage11-handoff"
```

重新配置后运行 `fdps_original_stage11_result` 和 `fdps_original_stage11_victory_window`。两者分别核对胜负与部署，以及从最后一击到下关保存的实际输入、画面和播放源。

#### 第 12 关最后一击

使用第 11 关左房路线写出的原版首回合档。主角路线可复核升级时钟。使用队员 2 时，主角与该队员都保持原等级。两条路线均经村庄播放完整的 49 页章序，在第 13 关首回合保存。长剧情的窗口采集在原版等键页之间分段，每段均保留按键投递和游戏响应的时间。[逐关结果与存档](../fdps/campaign-outcomes.md#第-12-关的最后一敌)

```powershell
$strike = 'build/test-artifacts/fdps-native-dispatch/stage12-last-strike/unit2.SAV'
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_common_victories.py $install $reference --last-strike 12 $strike --attacker 2
& $driver run-job 720000 python -B tests/platform/windows/fdps_record_stage1_victory.py --handoff $driver $emulator $install $cue "$reference/empty-new-game" "$reference/stage11-handoff" $strike "$reference/stage12-member-handoff"
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_stage12_(result|victory_window)$'
```

主角升级路线省略 `--attacker 2`，触发档使用独立的 `FDE.SAV`，原版录制目录为 `stage12-handoff`。将对应 SDL 实跑目录传给 `--stage12-growth`，可按其实际种子核对成长数值。

#### 第 13 关原版剧情攻击

从主角路线的第 13 关存档准备最后一击。原版第 14 关章序中，`--handoff --scene-actor` 在物品 99 攻击前后记录活动单位，并完成首回合存档。单独使用 `--scene-actor` 可在不同的输出目录记录从第 4 页翻到第 5 页之间的连续 WGC 帧、原始顺序和相对按键时间。采集器用 `NUMBER.CEL` 和 `FDE.PAL` 识别四位伤害，按原程序的浮字高度表核对顺序，再从物品 99 的威力算出该次随机余数。[攻击前后单位、射程与伤害数字](../fdps/campaign-outcomes.md#第-13-关的最后一敌)

```powershell
$strike = 'build/test-artifacts/fdps-native-dispatch/stage13-last-strike/handoff.SAV'
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_common_victories.py $install $reference --from-handoff --last-strike 13 $strike
& $driver run-job 560000 python -B tests/platform/windows/fdps_record_stage1_victory.py --handoff --scene-actor $driver $emulator $install $cue "$reference/empty-new-game" "$reference/stage12-handoff" $strike "$reference/stage13-handoff"
& $driver run-job 560000 python -B tests/platform/windows/fdps_record_stage1_victory.py --scene-actor $driver $emulator $install $cue "$reference/empty-new-game" "$reference/stage12-handoff" $strike "$reference/stage13-script-turn"
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_common_victories.py $install $reference --stage14-rays
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_(stage13_(result|victory_window)|stage14_rays)$'
```

窗口回归从第 13 关最后一击实跑至第 14 关首回合保存。它按原盘字形读取两版各自显示的伤害，核对闪白调色，并在射线、转身和爆炸三个阶段各匹配原版整帧。存档写出后比较原图、三份手工槽和已初始化的活动字段。MAP 模板新建的单位按部署槽来源识别，允许角色号与名册重复。

将通过该窗口用例的 SDL 运行目录传给 `--stage14-hit`，可以用同一次命中前的随机种子执行原版伤害函数，核对屏幕数字和实际扣血。

#### 第 14 关普通胜利

从原版 `stage13-handoff/stage14.SAV` 准备最后一击。该档处于第 1 回合，未触发决斗。光标左移到 (3, 21) 选主角，原地向上攻击单位 10。逐页核对 `WIN14.DAT` 和 `ICON15.DAT` 的字形。进入第 15 关后向上移到 (21, 32) 的空格，从战场菜单保存。[胜负分支与存档](../fdps/campaign-outcomes.md#第-14-关的普通胜利与决斗分支)

```powershell
$strike = 'build/test-artifacts/fdps-native-dispatch/stage14-last-strike/FDE.SAV'
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_common_victories.py $install $reference --last-strike 14 $strike
& $driver run-job 560000 python -B tests/platform/windows/fdps_record_stage1_victory.py --handoff $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage13-handoff" $strike "$reference/stage14-handoff"
```

#### 第 14 关决斗邀请

将另一份首回合档中的单位 35 移到主角上方并留 1 HP。击倒该单位后，原版事件 21 部署增援，播放 11 页对白，再询问是否接受决斗。两次录制从同一份触发档开始，各用一个新目录。接受路线核对地图标志、决斗双方和返回战场的画面。拒绝路线用 Esc 答复，核对拒绝对白与首张普通胜利画面。

```powershell
$duel = 'build/test-artifacts/fdps-native-dispatch/stage14-duel/FDE.SAV'
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_common_victories.py $install $reference --stage14-duel-trigger $duel
foreach ($answer in 'accept','decline') {
    & $driver run-job 350000 python -B tests/platform/windows/fdps_record_stage1_victory.py --duel-invitation $answer $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage13-handoff" $duel "$reference/stage14-duel-$answer"
    if ($LASTEXITCODE -ne 0) { throw "stage14-duel-$answer failed" }
}
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_common_victories.py $install $reference --stage14-duel-results
```

接受邀请的录制还保留了两名决斗者在场时的 54 条单位记录。下列命令从这些记录生成三份存档，分别核验获奖、满背包和反击落败。落败档给队员配备同类无封锁效果的武器，并调整其防御、回避和剩余生命，使普通反击足以结束决斗。每次录制都在进入 `WIN14.DAT` 后读取单位表，核验经验和道具。

```powershell
$field = 'build/test-artifacts/fdps-native-dispatch/stage14-duel-field'
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_common_victories.py $install $reference --stage14-duel-field $field
foreach ($variant in 'reward','full','loss-counter') {
    $ending = if ($variant -eq 'loss-counter') { 'loss' } else { $variant }
    & $driver run-job 270000 python -B tests/platform/windows/fdps_record_stage1_victory.py --duel-result $ending $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage13-handoff" "$field/$variant/FDE.SAV" "$reference/stage14-duel-result-$variant"
    if ($LASTEXITCODE -ne 0) { throw "stage14-duel-result-$variant failed" }
}
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_stage14_(victory_window|duel(_.*_window)?)$'
```

#### 第 15 关章间存档与第 16 关首回合

使用普通路线的第 14 关结果档生成触发档。原版录制与 SDL 对照均验证选人、攻击、胜利对白、章间存档、下一关对白和两个可操作战场位置。章间按 Esc，随后在第 16 关战场保存。

```powershell
$strike = 'build/test-artifacts/fdps-native-dispatch/stage15-last-strike/from-stage14.SAV'
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_common_victories.py $install $reference --from-handoff --last-strike 15 $strike
& $driver run-job 380000 python -B tests/platform/windows/fdps_record_stage1_victory.py --handoff $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage14-handoff" $strike "$reference/stage15-handoff"
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_stage15_(result|victory_window)$'
```

#### 第 16 关最后一击与第 17 关首回合

原版从第 15 关的结果档生成触发档。队员 7 击倒最后一敌后，经章间手工存档进入第 17 关。按 Esc 保留三份手工槽，在下一关第一个可操作回合向右移动并保存。第二份原版录制在章序末页多等 240 毫秒，延长首回合原地采集，用于对照地图单位和地形栏小像的动画。两次均从同一触发档输入相同按键。

```powershell
$strike = 'build/test-artifacts/fdps-native-dispatch/stage16-last-strike/FDE.SAV'
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_common_victories.py $install $reference --last-strike 16 $strike
& $driver run-job 595000 python -B tests/platform/windows/fdps_record_stage1_victory.py --handoff $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage15-handoff" $strike "$reference/stage16-handoff"
& $driver run-job 595000 python -B tests/platform/windows/fdps_record_stage1_victory.py --handoff --field-phases $driver $emulator $install $cd1Cue "$reference/empty-new-game" "$reference/stage15-handoff" $strike "$reference/stage16-handoff-field-phases"
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_stage16_(result|victory_window)$'
```

#### 第 17 关最后一击与两条胜利路线

使用内部编号 17 的第 13 回合原版存档。在 CD1 上选「继续」，将光标从 (26, 6) 移到 (11, 10) 的单位 9，原地打开攻击菜单，攻击 (8, 6) 的最后一敌。录制器保留选人、选格、攻击菜单、目标和每一页胜利对白的完整 640×400 WGC 帧。普通路线有 19 页，隐藏路线有 26 页。两份台词从第 11 页起出现差别，翻页按原盘剧本和字形逐页确认。[触发存档与生成命令](../fdps/campaign-outcomes.md#第-17-关的存档与两个胜利脚本)

`$specialSave` 为按上述命令生成的专用副本。两次采集分别使用新证据目录，按顺序运行。

```powershell
$turn13 = "$reference/turn-event-25/turn13"
$specialSave = (Resolve-Path 'build/test-artifacts/fdps-native-dispatch/stage17-special/FDE.SAV').Path
& $driver run-job 330000 python -B tests/platform/windows/fdps_record_stage17_victory.py $driver $emulator $install $cd1Cue "$reference/empty-new-game" $turn13 "$turn13/dos/FDE.SAV" "$reference/stage17-victory-ordinary"
& $driver run-job 330000 python -B tests/platform/windows/fdps_record_stage17_victory.py $driver $emulator $install $cd1Cue "$reference/empty-new-game" $turn13 $specialSave "$reference/stage17-victory-special"
```

整段过关的窗口对照还覆盖出村、第 18 关的 6 页章序、放错盘后重试、换入 CD2 和写入首回合存档。录制时追加第二张原盘的 CUE。在选敌处按 Esc 返回命令菜单再选敌，保留菜单打开时实际显示的单位姿态。采集目录包含原版 WGC 帧、按键回执、CD 请求及该路线写出的 `stage18.SAV`。

```powershell
& $driver run-job 550000 python -B tests/platform/windows/fdps_record_stage17_victory.py $driver $emulator $install $cd1Cue "$reference/empty-new-game" $turn13 "$turn13/dos/FDE.SAV" "$reference/stage17-handoff-ordinary" $cd2Cue
& $driver run-job 550000 python -B tests/platform/windows/fdps_record_stage17_victory.py $driver $emulator $install $cd1Cue "$reference/empty-new-game" $turn13 $specialSave "$reference/stage17-handoff-special" $cd2Cue
```

获得对应目录后重新配置 Windows 回归构建。若已有同名取证，保留旧目录，在新目录采集，并用 `FDPSSDL_ORIGINAL_STAGE17_ORDINARY_RECORDING`、`FDPSSDL_ORIGINAL_STAGE17_SPECIAL_RECORDING` 指向各自的新记录。原版资料用例 `fdps_original_stage17_result` 核对胜负、背包、剧本及下一关部署。窗口用例 `fdps_original_stage17_ordinary_window` 和 `fdps_original_stage17_special_window` 从各自的第 13 回合存档开始。原版对同一张错盘重复确认，录下背景小像的不同姿态。SDL 按提示出现、确认、重试及换盘的实际顺序逐一比对整帧。普通路线 36 个、隐藏路线 43 个检查点均已通过。两路均检查 6 次音乐播放、最后一击与退场音效，并分别核对新档和已有原档的完整读写。[第 18 关存档字节](../fdps/data-formats.md#关卡-17-到-18-的自然过关换盘)

#### 第 18 关普通胜利与决斗邀请

普通路线使用第 17 关普通胜利写出的原版档。移至队员 4 的位置，击倒最后一敌，经过村庄及第 19 关章序，在战场向右移一格并保存。DOSBox-X 从 CD2 启动。SDL 从 CD1 标题继续，确认换入 CD2 后读取同一份存档。

```powershell
$dir = 'build/test-artifacts/fdps-native-dispatch/stage18-last-strike'
$verify = 'tools/ida/verify_fdps_common_victories.py'
$record = 'tests/platform/windows/fdps_record_stage1_victory.py'
uv run --offline --no-project --with unicorn python -B $verify $install $reference --stage17-route ordinary --last-strike 18 "$dir/from-ordinary.SAV"
& $driver run-job 550000 python -B $record --handoff $driver $emulator $install $cd2Cue "$reference/empty-new-game" "$reference/stage17-handoff-ordinary" "$dir/from-ordinary.SAV" "$reference/stage18-handoff"
```

决斗邀请分别从第 6 回合的普通来路选择接受、第 1 回合的隐藏来路选择拒绝。第 6 回合档使用事件 27 和 26 的原版增援记录。录制会保存询问时的单位表，接受后另存下一回合的单位表。原版收录成功后重新配置 Windows 构建，即可注册对应的整帧对照。

```powershell
uv run --offline --no-project --with unicorn python -B $verify $install $reference --stage17-route ordinary --stage18-offer --stage18-deployed --last-strike 18 "$dir/deployed-ordinary.SAV"
uv run --offline --no-project --with unicorn python -B $verify $install $reference --stage17-route special --stage18-offer --last-strike 18 "$dir/offer-special.SAV"
& $driver run-job 280000 python -B $record --duel-invitation accept $driver $emulator $install $cd2Cue "$reference/empty-new-game" "$reference/stage17-handoff-ordinary" "$dir/deployed-ordinary.SAV" "$reference/stage18-duel-accept"
& $driver run-job 280000 python -B $record --duel-invitation decline $driver $emulator $install $cd2Cue "$reference/empty-new-game" "$reference/stage17-handoff-special" "$dir/offer-special.SAV" "$reference/stage18-duel-decline"
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_stage18'
```

从接受邀请后的第 7 回合单位表生成两份决斗结算档。胜利档把对手移到队员 4 正上方并设为 1 HP。落败档使敌方能在这次攻击后反击。用原版程序复核双方的离场顺序、背包和名册后，可分别在 DOSBox-X 重放。录制保存结果对白时的单位表，以及进入胜利剧本后的名册。

```powershell
$field = 'build/test-artifacts/fdps-native-dispatch/stage18-duel-field'
uv run --offline --no-project --with unicorn python -B $verify $install $reference --stage18-duel-field $field
foreach ($variant in 'reward','loss-counter') {
    $ending = if ($variant -eq 'loss-counter') { 'loss' } else { 'reward' }
    & $driver run-job 285000 python -B $record --duel-result $ending $driver $emulator $install $cd2Cue "$reference/empty-new-game" "$reference/stage17-handoff-ordinary" "$field/$variant/FDE.SAV" "$reference/stage18-duel-result-$variant"
    if ($LASTEXITCODE -ne 0) { throw "stage18-duel-result-$variant failed" }
}
```

#### 第 19、20 关最后一击与章间交接

两关使用 CD2 和上一关由原版写出的结果档。第 19 关由队员 1 出手，背包已满时按 Esc 放弃物品 222，经过村庄进入第 20 关。第 20 关由队员 2 出手，经过章间存档界面后进入第 21 关。每次收录都要等自己的游戏窗口关闭，再运行下一例。

```powershell
$verify = 'tools/ida/verify_fdps_common_victories.py'
foreach ($stage in 19,20) {
    $previous = $stage - 1
    $strike = "build/test-artifacts/fdps-native-dispatch/stage$stage-last-strike/from-stage$previous.SAV"
    uv run --offline --no-project --with unicorn python -B $verify $install $reference --from-handoff --last-strike $stage $strike
    if ($LASTEXITCODE -ne 0) { throw "Stage $stage fixture failed" }
    $clockArgs = @()
    if ($stage -eq 20) { $clockArgs = @('--terrain-clock') }
    & $driver run-job 550000 python -B $record --handoff @clockArgs $driver $emulator $install $cd2Cue "$reference/empty-new-game" "$reference/stage$previous-handoff" $strike "$reference/stage$stage-handoff"
    if ($LASTEXITCODE -ne 0) { throw "Stage $stage recording failed" }
}
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_stage(19|20)_'
```

若已保留未采集时钟的第 20 关原版记录，可将带 `--terrain-clock` 的同档实跑另存到 `stage20-handoff-terrain`。重新配置后，窗口对照使用这一整份记录。地图 51 和第 21 关各有 12 个单位，原版在各段等键时记录共享色带相位，移植版按此安排选敌确认的实际按键时刻。

#### 第 21 关的赠礼和普通胜利

用第 20 关的原版结果档生成两份最后一击存档。默认由角色 1 取得物品 186，加 `--attacker 2` 则由另一名队员击倒首领。从相同的 CD2 战场分别经过 7 页胜利对白、章间存档和第 22 关首回合。赠礼路线另有 18 页对白。

```powershell
foreach ($variant in 'reward','no-reward') {
    $strike = "build/test-artifacts/fdps-native-dispatch/stage21-last-strike/$variant.SAV"
    $actorArgs = @()
    $capture = "$reference/stage21-handoff"
    if ($variant -eq 'no-reward') {
        $actorArgs = @('--attacker','2')
        $capture += '-no-reward'
    }
    uv run --offline --no-project --with unicorn python -B $verify $install $reference --last-strike 21 $strike @actorArgs
    if ($LASTEXITCODE -ne 0) { throw "Stage 21 $variant fixture failed" }
    & $driver run-job 550000 python -B $record --handoff $driver $emulator $install $cd2Cue "$reference/empty-new-game" "$reference/stage20-handoff" $strike $capture
    if ($LASTEXITCODE -ne 0) { throw "Stage 21 $variant recording failed" }
}
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_stage21'
```

两路最后一击都能获得 99 点经验。用例从原版结果档读取五项升级增量，等到对应的时刻在选敌画面按确认键。随后逐页比较完整窗口，再核对第 22 关存档。用 `verify_fdps_common_victories.py <安装目录> <原版证据目录> --stage21-growth <SDL 运行目录>` 可用原版指令独立复算该次成长，核对活动单位和持久名册。

要记录普通路线胜利对白的地形色带，可沿用同一份 `no-reward.SAV`，给上述录制命令加上 `--terrain-clock`，输出到 `stage21-handoff-no-reward-terrain`。重新配置后，实窗测试使用这份记录的画面、胜利时钟和结果档。旧录制从首段对白中同一块岩壁的颜色识别可用的色带相位。

两路都在同一章间显示原有的三格手工槽。选框与右上角图标的动画可以在不同拍进入页面。测试先核对三格手工槽的全部字节、原版介质、模拟器设置、关号及离开存档页后的输入，再采用这些原版记录中的完整存档页。最后一击、对白、赠礼、章序和结果档各自匹配对应路线。

#### 第 22 关换物与未换物

沿用第 21 关两份已校验的结果档。触发档将首领移到出手队员正上方并把 HP 设为 1，保留其余敌军和保护单位。原版窗口分别核对击倒对白、11 页胜利剧情、村庄、13 页章序和第 23 关首回合存档。使用上文相同的安装目录、CD2、窗口驱动和证据目录。

```powershell
foreach ($variant in 'trade','no-trade') {
    $strike = "build/test-artifacts/fdps-native-dispatch/stage22-last-strike/$variant.SAV"
    $actorArgs = @()
    $previous = "$reference/stage21-handoff"
    $capture = "$reference/stage22-handoff"
    if ($variant -eq 'no-trade') {
        $actorArgs = @('--attacker','4')
        $previous += '-no-reward'
        $capture += '-no-trade'
    }
    uv run --offline --no-project --with unicorn python -B $verify $install $reference --last-strike 22 $strike @actorArgs
    if ($LASTEXITCODE -ne 0) { throw "Stage 22 $variant fixture failed" }
    & $driver run-job 550000 python -B $record --handoff $driver $emulator $install $cd2Cue "$reference/empty-new-game" $previous $strike $capture
    if ($LASTEXITCODE -ne 0) { throw "Stage 22 $variant recording failed" }
}
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_stage22'
```

两路最后一击都获得 99 点经验。窗口对照从原版结果档读取五项成长，在选敌画面按确认键，让游戏完成攻击和升级。队员 4 的武器投定身成功时，持续回合还会消耗一次随机数。用 `verify_fdps_common_victories.py <安装目录> <原版证据目录> --stage22-growth <SDL 运行目录>` 复算该次成长，并核对写入活动单位和名册的数值。

要复现章序的地形颜色，在上面的循环中将录制命令改为以下命令。这会另存一份原版实跑，在胜利末页和下一章第 1、2、4、6、8、12、13 页读取地形相位、镜头像素坐标及视口复制的等待时钟。录制还会保留从进入章序到首段对白出现前的原始 WGC 帧。重新配置后，窗口测试会采用本路线带时钟的完整录制，对照画面、升级和首回合存档。报告的 `terrain_clocks` 给出同一对白页的两版相位，`terrain_entry_world` 记录 SDL 在首段对白前各次视口复制的脚本位置、相位和时钟。`missing` 列出没有匹配到整帧的检查点。

```powershell
& $driver run-job 550000 python -B $record --handoff --terrain-clock $driver $emulator $install $cd2Cue "$reference/empty-new-game" $previous $strike "${capture}-terrain"
```

#### 第 23 关普通胜利与第 25 关战后赠礼

两关均使用原版上一关实跑留下的首回合存档。第 23 关由主角击倒单位 11 并接收物品 185，出村后在第 24 关首回合保存。第 25 关保留普通敌军，最后一名首领退场后，主角在赠礼对白结束时取得物品 98，经章间存档进入第 26 关。

```powershell
$verify = 'tools/ida/verify_fdps_common_victories.py'
foreach ($stage in 23,25) {
    $previous = $stage - 1
    $strike = "build/test-artifacts/fdps-native-dispatch/stage$stage-last-strike/FDE.SAV"
    uv run --offline --no-project --with unicorn python -B $verify $install $reference --last-strike $stage $strike
    & $driver run-job 620000 python -B tests/platform/windows/fdps_record_stage1_victory.py $driver $emulator $install $cd2Cue "$reference/empty-new-game" "$reference/stage$previous-handoff" $strike "$reference/stage$stage-handoff" --handoff
}
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_stage(23|25)_(result|victory_window)$'
```

第 23 关另用 `--stage23-offer` 独立验证原版决斗邀请、结算及战后队伍恢复。第 25 关用 `--stage25-bosses` 验证四名首领、队员 91 的保护条件及八格背包。`--stage23-growth <SDL 运行目录>` 和 `--stage25-growth <SDL 运行目录>` 按该次实跑的随机种子，用原版指令复算五项升级属性并核对名册。

第 23 关决斗使用事件 36 在第 5、7、8、10、13、15 回合实录的增援，以及第 18 关决斗赢得的物品 166。原版询问时记录第 83 个单位及其经验数据来源。接受后保存活动单位表，拒绝后核对 `WIN23.DAT` 的首句。

```powershell
$dir = 'build/test-artifacts/fdps-native-dispatch/stage23-last-strike'
$record = 'tests/platform/windows/fdps_record_stage1_victory.py'
uv run --offline --no-project --with unicorn python -B $verify $install $reference --stage23-deployed --last-strike 23 "$dir/deployed.SAV"
foreach ($answer in 'accept','decline') {
    & $driver run-job 300000 python -B $record --duel-invitation $answer $driver $emulator $install $cd2Cue "$reference/empty-new-game" "$reference/stage22-handoff" "$dir/deployed.SAV" "$reference/stage23-duel-$answer"
}
$field = 'build/test-artifacts/fdps-native-dispatch/stage23-duel-field'
uv run --offline --no-project --with unicorn python -B $verify $install $reference --stage23-duel-field $field
foreach ($row in @(@('reward','reward'),@('loss','loss-counter'))) {
    $result, $name = $row
    & $driver run-job 360000 python -B $record --duel-result $result $driver $emulator $install $cd2Cue "$reference/empty-new-game" "$reference/stage22-handoff" "$field/$name/FDE.SAV" "$reference/stage23-duel-result-$name"
}
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_stage23_duel_'
```

#### 第 24、25 关由队员 5 击倒首领

两份原版首回合存档中，队员 5 都已部署，等级为 23，经验为 6。最后一击后检查经验为 90，并比较下一关画面及存档。第 25 关另检查物品 98 交给主角。两个用例各自从所列原档开始，原有升级路线仍可单独运行。

```powershell
foreach ($stage in 24,25) {
    $strike = "build/test-artifacts/fdps-native-dispatch/stage$stage-last-strike/member5.SAV"
    $previous = if ($stage -eq 24) { "$reference/stage-24-opening" } else { "$reference/stage24-handoff" }
    uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_common_victories.py $install $reference --attacker 5 --last-strike $stage $strike
    if ($LASTEXITCODE -ne 0) { throw "Stage $stage fixture failed" }
    & $driver run-job 630000 python -B tests/platform/windows/fdps_record_stage1_victory.py $driver $emulator $install $cd2Cue "$reference/empty-new-game" $previous $strike "$reference/stage$stage-member-handoff" --handoff
    if ($LASTEXITCODE -ne 0) { throw "Stage $stage recording failed" }
}
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_stage2[45]_member_victory_window$'
```

#### 第 24 关击倒三名首领

从原版第 24 关的首回合存档准备末击场景。保留普通敌军在场，单位 13、14 已离场，队员 1 上方的单位 12 剩余 1 HP。原版录制通过第 24 关窗口与 53 个单位的原版内存同时确认读档成功，随后通过后台按键触发单位 12 的倒地台词。胜利后继续经过村庄、章序和第 25 关首回合。

```powershell
$strike = 'build/test-artifacts/fdps-native-dispatch/stage24-last-strike/FDE.SAV'
uv run --offline --no-project --with unicorn python -B tools/ida/verify_fdps_common_victories.py $install $reference --last-strike 24 $strike
& $driver run-job 630000 python -B tests/platform/windows/fdps_record_stage1_victory.py $driver $emulator $install $cd2Cue "$reference/empty-new-game" "$reference/stage-24-opening" $strike "$reference/stage24-handoff" --handoff
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_stage24_(result|victory_window)$'
```

两版均从普通战场按键触发最后一击。首领台词应保留攻击者脚下的光标。胜利剧情第 41、42 页之间有五次换图，第 25 关章序开场有连续震屏。两处均等待原版字形出现。队员 1 在此战获得 85 点经验，升至 23 级。在 `--stage24-growth <SDL 运行目录>` 模式下，工具以这次移植版实跑的随机种子执行原版五次成长抽取，并检查活动单位及名册的数值。

#### 第 27、28 关最后一击

第 27 关从原版第 3 回合档 `event44-ready/fixture.sav` 出发。第 28 关使用原版刚过第 27 关时实际写出的存档。两关都由最后一敌倒地触发胜利，经过章间存档界面进入下一关。命令沿用前文的 CD2、原版安装目录与窗口驱动。

第 27 关重新录制时，移动选格画面至少采集 8 秒，让地形、移动范围和地形栏小像有更多机会出现相同相位。两端都比较未经修改的 640×400 窗口帧。

```powershell
$previous = "$reference/event44-ready"
foreach ($stage in 27,28) {
    $sourceArgs = @()
    $name = 'FDE.SAV'
    if ($stage -eq 28) {
        $sourceArgs = @('--from-handoff')
        $name = 'from-stage27.SAV'
    }
    $strike = "build/test-artifacts/fdps-native-dispatch/stage$stage-last-strike/$name"
    uv run --offline --no-project --with unicorn python -B $verify $install $reference @sourceArgs --last-strike $stage $strike
    if ($LASTEXITCODE -ne 0) { throw "Stage $stage fixture failed" }
    $capture = "$reference/stage$stage-handoff"
    & $driver run-job 550000 python -B $record --handoff $driver $emulator $install $cd2Cue "$reference/empty-new-game" $previous $strike $capture
    if ($LASTEXITCODE -ne 0) { throw "Stage $stage recording failed" }
    $previous = $capture
}
cmake -S . -B build/fdps-common-windows
ctest --test-dir build/fdps-common-windows -C Release --no-tests=error --output-on-failure -R '^fdps_original_stage(27|28)_'
```

本机 `build/test-artifacts/dosbox-reference/fdps/first-victory-dialogue-clock/tile-reads-page19/` 保存第 19 页的六次原版绘制记录。`report.json` 记载每次绘制的地形与翻页箭头时钟，`.vga` 文件保留显存索引和调色板。两次绘制在地形图层合成期间跨过游戏时钟边界，可用同一份记录排查该页的动态地形差异。

同目录的 `overlay-boundaries-page19/` 保留六次地图绘制、对白叠图、回扫和显存复制的原版计时。单层地图和单位合成约 17.45 毫秒，叠加对白框、箭头与头像后约 39.3 毫秒。`fdps_original_opening` 核对时钟在目标图块绘制前后变化时的原版像素索引。

`fdps_original_allied_victory_window` 复用 `build/test-artifacts/dosbox-reference/fdps/first-battle-victory/` 的第 20 回合原样存档和 DOSBox-X 记录。按键跳过片头，确认待机后由同盟结束首战。用例依次核对倒地、行动收尾和胜利前末帧的地形色推进，然后按末帧提交时的调色板相位从 `water-frames/` 选取对应的原版实拍。末帧和首段胜利对白均按完整 640×400 WGC 帧逐像素比较。通过 `FDPSSDL_ORIGINAL_ALLIED_VICTORY_RECORDING` 指定证据目录。

`fdps_original_first_round_window` 从首战第 4 回合的未修改存档确认待机。用例根据 `resume-banner-handoff/timing.json`，在原版记录的绘制阶段发送上移、选人和确认落点的后台短按，再以 `strike-timing/timing.json` 核对确认待机时的游戏刻和随机状态。连续 WGC 逐像素核对第 5 回合镜头最后一帧及恢复地形栏后的 12 张原版画面，再比较保存的 23 条单位记录及回合交接的 CD1 第 07、14 轨。通过 `FDPSSDL_ORIGINAL_FIRST_ROUND_RECORDING` 指定本地 `build/test-artifacts/dosbox-reference/fdps/first-round-hud/`。原版记录包含存档、显存、调色板、WGC 截图和出手时钟，各自按目录内的 `SHA256SUMS` 校验。

原版同档的 `experience-raster/report.json` 记录反击掉落 500 金币后，提示框停留 2,846.853 毫秒，第一帧经验浮字在游戏刻 624 提交。窗口回归另核对这两个时点，可从结果的 `loot_wait_ms` 和 `experience_frames` 区分提示框延迟与后续镜头偏差。

存在 `clocked-hud-sequence/SHA256SUMS` 时，窗口用例复用该目录中同一次原版运行的 13 张连续画面，并核对该次运行的待机时钟、三次出手的随机状态和回合末单位记录。`fdps_original_first_round_hud` 使用同一次原版实录的存档、取时点和显存，检查地形栏开启后连续 12 次合成的全部像素索引与调色板。用 `FDPSSDL_ORIGINAL_FIRST_ROUND_HUD_RECORDING` 可指定该实录的其他本地位置。

```powershell
$recording = (Resolve-Path build/test-artifacts/dosbox-reference/fdps/first-victory-and-transition).Path
cmake -S . -B build/windows-fdps-reference -DFDPSSDL_TEST_ORIGINAL=ON `
  "-DFDPSSDL_ORIGINAL_FIRST_VICTORY_RECORDING=$recording"
ctest --test-dir build/windows-fdps-reference -C Release -R '^fdps_original_first_victory_window$' --output-on-failure --no-tests=error
```

#### 原版关卡 18 战场

第 18 关起、专测战场或剧情的用例以 `--insert-disc 2` 启动。片头和标题曲目从 CD2 读取，按键跳过片头后从「继续」直接进入存档。关卡 18 换盘、事件 44 跨盘读档等用例从 CD1 开始，核对换盘提示、确认和 CD2 内容。

`fdps_original_cd2_field_window` 读取 DOSBox-X 双盘运行的本地对照记录。用例按键跳过片头，从标题继续关卡 18。先保留 CD1 并按 `Esc` 验证再次提示，随后在测试目录放入 CD2 的 `PACK.VFS` 并按 `Enter`。两次均检查等待文字、约 20 秒的盘号重试间隔及 640×400 的 WGC 帧。换盘成功后对照待机及向右移动一格的完整战场画面，核对 CD2 第 07 轨的文件来源和存档字节。

通过 `FDPSSDL_ORIGINAL_CD2_FIELD_RECORDING` 指定目录。记录包含 `stage18-native-disc-swap` 的 `report.json`、原样 `dos/FDE.SAV`、标题 WGC、两次换盘提示与等待画面的 WGC、对白框升降各帧的显存，以及两处战场各 16 帧显存和对应 WGC 证据。

```powershell
$recording = (Resolve-Path build/reference-graphics/cd2-field).Path
cmake -S . -B build/windows-fdps-reference -DFDPSSDL_TEST_ORIGINAL=ON `
  "-DFDPSSDL_ORIGINAL_CD2_FIELD_RECORDING=$recording"
ctest --test-dir build/windows-fdps-reference -C Release `
  -R '^fdps_original_cd2_field_window$' --output-on-failure --no-tests=error
```

#### 原版最终关战场

`fdps_original_final_field_window` 使用 CD2 的 `PACK.VFS/F30.SAV` 派生的测试存档。将光标定位到相邻的可行动单位，把最终目标的生命值设为 1。两边从标题继续，并用按键跳过厂标和片头。窗口检查读档后、向下七格及回到原位的完整 640×400 WGC 帧，对照镜头、CD2 第 14 轨、光标音效和存档字节。

通过 `FDPSSDL_ORIGINAL_FINAL_FIELD_RECORDING` 指定 `stage29-native-last-strike` 记录目录。目录包含 `report.json`、`dos/FDE.SAV`、三处战场各 60 帧显存与调色板、对应的 `*-raw.bmp` 和最后一击的原版结果。窗口用例在连续采样中寻找完整帧的逐像素配对。`--final-field` 使用同目录的时钟转储逐帧核验 VGA 索引和完整调色板，输出有差异的帧。

```powershell
$recording = (Resolve-Path build/reference-graphics/final-field).Path
cmake -S . -B build/windows-fdps-reference -DFDPSSDL_TEST_ORIGINAL=ON `
  "-DFDPSSDL_ORIGINAL_FINAL_FIELD_RECORDING=$recording"
ctest --test-dir build/windows-fdps-reference -C Release `
  -R '^fdps_original_final_(field_window|victory_script)$' --output-on-failure --no-tests=error
& build/windows-fdps-reference/Release/fdps_opening_reference_test.exe `
  $install $cd2 --final-field "$recording/dos/FDE.SAV" $recording
```

`fdps_original_final_victory_script` 使用同一份 CD2 存档和原版最后一击后的记录，核对关键单位倒地、胜利事件与名册同步的先后顺序。它执行原版 `WIN29.DAT`，核对两次换图、90 页对白、三次闪白、两个 SAF 和三条曲目指令。用例也读取 13 段角色展示文字，并检查 `GOODEND.DAT` 的地图 64、17 页对白和六个 SAF。

通过 `FDPSSDL_ORIGINAL_ENDING_RECORDING` 指定 `native-ending-visible` 的本机取证目录。用例校验 `SHA256SUMS` 中登记的 `report.json`、`fixture.sav` 和原版窗口截图。从标题继续读取存档，按键跳过片头，核对最后一击的目标和生命值、胜利对白的 90 页及对应按键、CD2 曲目、音效来源和存档字节。逐像素核对标题、战场、选敌、攻防、四页已取证的对白和通关首屏，共九个窗口检查点。

```powershell
$recording = (Resolve-Path build/test-artifacts/dosbox-reference/fdps/ending-screen).Path
cmake -S . -B build/windows-fdps-reference -DFDPSSDL_TEST_ORIGINAL=ON `
  "-DFDPSSDL_ORIGINAL_ENDING_RECORDING=$recording"
ctest --test-dir build/windows-fdps-reference -C Release `
  -R '^fdps_original_ending_window$' --output-on-failure --no-tests=error
```

通过 `FDPSSDL_ORIGINAL_COMPLETE_ENDING_RECORDING` 指定本机 `ending-complete` 取证目录，运行 `fdps_original_complete_ending_window`。该记录的 `report.json` 标识为 `stage29-native-last-strike`，范围为 `full-ending`。测试复用 `SHA256SUMS` 登记的原版存档和 WGC 截图，按键跳过启动片头，从最后一击运行到尾声结束并检查进程正常退出。它核对 90 页胜利对白、13 段角色展示、17 页尾声对白、对应的画面和播放源、影片结束后的 30 秒等待，以及存档字节。最后一名演员的字幕出现时，原版连续保存了两帧显存，第一帧也与 DOSBox-X 的 WGC 截图一致。SDL 窗口须逐像素匹配其中一帧，报告记录匹配的帧号。

完整结局和通关首屏用例均在最后一击前启动 WGC，用同一段采集核对攻击和胜利对白首屏。原版在选敌画面提交后读键，再提交最后一帧战场并等时钟。原版取证在随后进入攻防的调用点读取到地形色计数 13。用例在对应帧绘制期间送入按键，分别核对读键时和最后一帧提交后的换色计数。胜利首段对白沿用战场的换色计数。对照后续对白时，先等待采集就绪，再发送翻页确认。

本机采集若错过标题确认时刻，或读档后第一张战场画面比原版早、晚一拍，用例会保留该次回执，从同档重新启动，最多取样三次。选敌和确认攻击按原版时钟送键，之后从两次按键之间的连续录像核对完整选敌画面。完整结局用例还核对第 24 页第一帧绘制时，两名小像之间的时钟跳变。

第 19–23 页共用一次后台按键会话。等待翻页时，小像姿势会改变最后一个单位读时钟的时点。在地图 63 的同一镜头和 13 个单位上，三种姿势分别为 30,753、30,557、30,745 微秒。无窗口回归从移植版实际绘制入口核对这三个时点，翻页用例用它们选择正常按键的时刻。

通关首屏用例可读取同档原版 `ending-complete/page24-phases/` 的 24 次取样。每张 WGC 截图均与当次保存的原版显存和调色板逐像素核对，报告登记第 24 页实际匹配的原图。完整结局用例使用其原有的第 24 页跨拍画面。

末关和首关的 `target-handoff/` 留存攻击菜单关闭后的原版计时。从地图恢复且等待结束到开始绘制选敌镜头，末关 19 条单位记录的取证为约 879 微秒，首关取证为约 1,471 微秒。SDL 日志记录恢复地图的复制时点、等待结束时点和首次选敌绘制时点，可与原版按相同顺序核对。

`fdps_original_final_target_sequence` 复用 `ending-complete/target-frame-clock-sequence/`。先验证连续 16 帧原版显存与 640×400 WGC 截图一致，再从实测的初始相位用 SDL 绘制器核对 16 帧的全部 RGB 像素、步态和图块相位。始末时钟采样约束同一个 PIT 起点。完整结局的窗口用例仍逐像素检查原有 15 个检查点。

`ending-complete/frame-order/` 记录尾声地图 64 第 15 页连续八帧的计时。小像相位 6 和 8 的地图合成未跨定时中断，分别耗时约 22.04 和 22.19 毫秒。地图合成后叠画对白约需 21.55 毫秒，随后等待回扫提交。

原版 `FD.EXE` 在扫描期间复制影片显存。旧取证的 26 张影片截图中有 8 张跨越相邻两帧。`movie-completed/` 留存同一原版播放器和盘片在显存复制完毕时的 34 张 WGC 截图及输入摘要。用例先逐像素核验旧截图对应的完整帧或两帧拼接关系，再与 SDL 影片按序逐像素比较这 34 帧。影片的 25 Hz 游戏时钟和随机状态须在播放前后相同。

同一目录还注册无窗口用例 `fdps_original_final_victory_raster`。它用原版存档和 `WIN29-page-24-0.vga` 核对胜利第 24 页的全部 64,000 个像素索引，覆盖绘制第 2、3 个单位之间跨一拍的情况。地图 63 的首个影子取时由 `page24-raster/` 的四次取证校验，随后的十段小像取时间隔与 `render-clock/` 中的原版实测值逐项比较，误差限为 2 微秒。尾声第 15 页的地图取时按 `frame-order/` 中的原版客体计时校验。窗口用例继续核对原有截图。

```powershell
$recording = (Resolve-Path build/test-artifacts/dosbox-reference/fdps/ending-complete).Path
cmake -S . -B build/windows-fdps-reference -DFDPSSDL_TEST_ORIGINAL=ON `
  "-DFDPSSDL_ORIGINAL_COMPLETE_ENDING_RECORDING=$recording"
ctest --test-dir build/windows-fdps-reference -C Release `
  -R '^fdps_original_complete_ending_window$' --output-on-failure --no-tests=error
```

用 `FDPSSDL_ORIGINAL_FINAL_FIELD_CLOCK_RECORDING` 指定战场绘制时的取证目录。目录包含同一原版存档、12 帧经 WGC 核对的显存和调色板，以及每帧的地形、影子、单位和地形栏小像时钟。`fdps_original_final_field_clock` 用这些时钟驱动正式绘制入口，核对完整显存、调色板和读钟次数。取证须包含在同一帧中推进两次步态的画面。`fdps_original_final_field_window` 继续用实际输入和窗口画面核对读档与滚屏。

通过 `FDPSSDL_ORIGINAL_FINAL_DIALOGUE_RECORDING` 指定同一存档的首段胜利对白取证目录，并运行 `ctest -R '^fdps_original_final_dialogue_transition$' --no-tests=error`。目录包含 `dos/FDE.SAV`、最后一击记录和以 `WIN29-focus-`、`WIN29-panel-`、`WIN29-page-clear-`、`WIN29-close-` 开头的显存、时钟、地形相位转储。回归核对五帧镜头平移、七帧对白框伸展、两帧换页空框和七帧收框，逐帧检查镜头、光标与全部 320×200 像素索引。

最终关桌面运行对照使用同一份本地存档。从最后一击开始，核对胜利标志、角色展示顺序、CD2 曲目和 `END.VID`／`END.AUD` 的读取路径。对照时从镜头平移前采集，记录进入剧情时的地形循环相位。结尾影片开头有 183 帧黑画面，采集需覆盖后续有内容的画面及影片返回后 `GOODEND.DAT` 的实际显示。分别记录逐帧显存检查、运行状态和 640×400 原版窗口对照的结果。

### FDPS 村落、玩家施法与第 27 关分支

这些用例使用原版资源，从标题载入 `fixture.sav` 的可写副本。用例按键跳过片头，第 27 关用例从启动时插入 CD2。取证目录默认位于 `build/test-artifacts/dosbox-reference/fdps/` 下，可通过对应的 CMake 变量指定其他本地位置。目录须包含 `report.json`、`SHA256SUMS` 和用例所需的原版截图与状态转储。

| 目录 | CMake 变量 | 核对内容 |
| --- | --- | --- |
| `village-shops` | `FDPSSDL_ORIGINAL_SHOPS_RECORDING` | 首个村落的道具店和隐藏商店。核对隐藏入口、货表、选人、确认、款项和物品栏，另检查卖出后物品栏的紧缩顺序。 |
| `village-services` | `FDPSSDL_ORIGINAL_VILLAGE_SERVICES_RECORDING` | 首个村落卖出道具、转交给另一名队员和折价购买武器。窗口用例核对两家商店的 12 个 WGC 检查点及音效来源。逻辑用例核对每笔交易前后的两条名册记录和资金。 |
| `church` | `FDPSSDL_ORIGINAL_CHURCH_RECORDING` | 首关胜利后复活队友，再进教堂转职。核对费用、确认画面、转职动画来源和 160 字节名册。 |
| `player-spell` | `FDPSSDL_ORIGINAL_PLAYER_SPELL_RECORDING` | 第 27 关玩家施放法术 0。核对列表、目标格、取消时的 MP、确认后的扣费与资源。无窗口用例从原版命中前的随机状态重放，核对 HP、经验和完整单位记录。 |
| `spell-heal` | `FDPSSDL_ORIGINAL_SPELL_HEAL_RECORDING` | 法术 14 的列表、选格及三帧地图施法。核对 `EMG14.SAF` 的提交顺序、MP、HP 和经验。 |
| `spell-status` | `FDPSSDL_ORIGINAL_SPELL_STATUS_RECORDING` | 法术 17 对免疫目标的结算和地图演出。核对 `EMG17.SAF`、MP、HP、经验和状态。 |
| `spell-off` | `FDPSSDL_ORIGINAL_SPELL_OFF_RECORDING` | 关闭战斗演出后施放法术 0。核对列表、目标和战斗演出，确认仍读取 `ML00.SAF`。 |
| `stage26-bad-ending` | `FDPSSDL_ORIGINAL_BAD_ENDING_RECORDING` | 第 27 关按关键物品判定胜利分支。窗口用例核对坏结局对白、角色顺序、曲目与结局影片来源，并等待正常退出。对白首页以原版显存、调色板和原版色表生成 SDL 所在相位的完整画面，再逐像素核对。 |
| `stage26-good` | `FDPSSDL_ORIGINAL_STAGE26_GOOD_RECORDING` | 第 27 关胜利后执行 `WINGA26.DAT` 的经验奖励、复活和存档。核对第 28 关入场、战场和名册，按各自实际写入的时间核对存档页。 |

```powershell
ctest --test-dir build/windows-fdps-reference -C Release `
  -R '^fdps_original_(village_trades|shops_window|village_services(_window)?|church(_window)?|stage26_result|(stage26_good|bad_ending)_window|player_spell(_window)?|spell_(heal|status|off)(_window)?)$' `
  -j 1 `
  --output-on-failure --no-tests=error
```

`village-services` 在首关残局存档副本中沿用 500 资金，并用 CD2 原版存档的角色 6 记录作为第二个名册成员。两端均通过最后一击和过关对白进入村落，卖出物品 180 后转交另一件同一物品，再用旧武器抵扣 225，以 75 买入标价 300 的武器 2。复用取证前检查 `SHA256SUMS` 和原版资源身份。缺少取证时，用相同的存档、原版介质和按键重新采集。

### FDPS 回合事件

用 `FDPSSDL_ORIGINAL_FINAL_ARRIVAL_RECORDING` 指定 MAP29 事件 47 的本地取证目录 `arrival-event-47/`。`fdps_original_final_arrival` 从同一原版活动存档出发，核对行军落点、增援单位和对白后的状态。Windows 用例 `fdps_original_final_arrival_window` 另用 `paint-timing/` 记录核对 37 帧的镜头坐标、换色及相邻帧的重绘间隔，并用 `spawn-timing/` 记录核对增援耗时。用例预挂 CD2，按键跳过片头，按原版记录的换色相位确认行军。标题、战场、行军确认、两处增援镜头和两页对白共七个 WGC 检查点均须逐像素一致。片头及第 02、14 轨按实际播放来源核验。行军确认和第一处停镜头按原版镜头位置、换色计数及小像和按钮的动画帧核对整张显存索引图、全部 256 色和 WGC 画面。

事件 47 的第一处停镜头在换色阶段 36 分两遍读取 23 个单位槽。`arrival-event-47/first-hold-actor-timing/` 保存经 WGC 核对的原版显存、调色板和 46 次取时。原版从第一个影子到第一个小像约用 1,341 微秒，跨过一次游戏时钟中断的记录约用 1,402 微秒。`fdps_original_final_arrival` 核对普通、半透明、已行动和带状态图标的小像取时间隔。配置时检测到该目录的 `SHA256SUMS`，用例还会用原版时钟重绘中断横跨影子绘制的帧，比较 64,000 个显存索引和全部 256 色。窗口用例继续使用原版 WGC 检查点。

用 `FDPSSDL_ORIGINAL_ARRIVAL_STRATEGY_RECORDINGS` 指定本地 `build/test-artifacts/dosbox-reference/fdps/`。保留 `arrival-event-7/`、`arrival-event-7-latched/`、`arrival-event-45/` 和 `arrival-event-46/` 四份带校验清单的原版记录。各测试使用原版游戏生成的活动存档，仅在存档副本中设置行军起点、光标、镜头及行动状态。事件 7 另用已设置一次性标记的副本确认不会再次修改策略。

`fdps_original_arrival_7`、`fdps_original_arrival_7_latched`、`fdps_original_arrival_45` 和 `fdps_original_arrival_46` 核对行军提交后的所有活动单位字节和 32 字节地图状态。相应的 Windows 窗口用例按键跳过片头，MAP28 预挂 CD2。窗口检查标题、读档战场和行军确认的完整画面，核对一次事件派发、落点及行动位，并比较片头音频和第 02、05 轨的播放来源。

用 `FDPSSDL_ORIGINAL_ARRIVAL_REINFORCEMENT_RECORDINGS` 指定同一证据根目录。用例从 `arrival-event-4/` 和 `arrival-event-16/` 读取原版存档副本、增援前后的单位和地图状态，以及 WGC 画面。事件 4 在 MAP02 的 `(6,9)` 播放一页对白，随后加入第 14 组增援，单位数从 5 增至 9。事件 16 在 MAP09 的 `(0,15)` 直接加入第 10 组增援，单位数从 16 增至 26。两例核对地图状态中的一次性标记，以及再次到达时的状态。窗口用例按键跳过片头，按播放来源核对片头音频和 CD1 的第 02、14 轨或第 02、07 轨。

同一证据根目录中的 `arrival-event-29/` 和 `arrival-event-30/` 对应 MAP20 的两个落点。逻辑用例核对对白前的增援、对白后的地图标记和事件 30 的策略更新，并验证再次到达时不会重复触发。窗口用例预挂 CD2，按键跳过片头，核对标题、读档战场、行军确认、全部对白页和第 02、06 轨的播放来源。

事件目录下的 `march-and-dialogue-timing/` 保存原版确认行军时的色带相位和后续的镜头取时。测试核对存档与原证据的散列，按记录的相位发送确认键，再对照窗口像素。MAP20 的 `spawn-timing/` 另记录从进入事件到首次绘制对白镜头的时间。事件 29 约为 114.79 毫秒，事件 30 约为 111.03 毫秒。

事件 45 的 `palette-timing/` 另记录 15 帧原版行军确认的镜头和取时。镜头纵坐标在恢复操作后由 168 移至 192。确认循环平均约每 71.34 毫秒提交一次视口，地图合成约需 26.5 毫秒。测试还核对打开战场命令菜单时播放的 `MISC.VFS/BASEWAV.VFS/OPWIN.WAV`。

`actor-raster-timing/` 记录六个原版镜头帧的远景、地面、影子和小像绘制边界。首帧在约 32.35 毫秒完成合成，并在约 47.48 毫秒完成显存复制。窗口用例用 `paint-timing/` 核对首帧复制耗时及回扫顺序。

`confirmation-opening-timing/` 保存本机的原版六帧开框、完整空框和写入文字的提交时刻。窗口用例检查空框先于文字提交，并在有该记录时核对各帧相对首帧的时间。目录内的 `SHA256SUMS` 用于校验计时和显存样本。

MAP02 的取证先由原版从手工槽进入战场并写出活动存档，再在隔离副本中指定回合、更新校验和。行军时，单位 0 从 `(25,16)` 移到 `(26,16)`。原版在 `0x14d28` 分派模式 0 的格事件 1，设置活动存档偏移 `0x30b3` 的状态字节，播放片段 18，再调入第 1 组增援。该组将单位数从 5 增至 10。行军随后写入单位的行动标记。

第 3 回合的事件 0 播放片段 19，加入第 2 组增援，再播放片段 20。第 22 回合的事件 5 播放片段 23，加入第 15 组增援后写入战败结果 `1`。原版在 `0x29389` 进入 `MISC.VFS/GAMEOVER.SAF` 演出，确认后回到片头。

将 `FDPSSDL_ORIGINAL_TURN_EVENT_0_RECORDING` 和 `FDPSSDL_ORIGINAL_TURN_EVENT_5_RECORDING` 分别指向本机原版证据的 `turn-event-0/turn3/` 与 `turn-event-5/turn22/`。两份记录的 `arrival/` 保存格事件 1 的读数与 WGC 对照帧。事件 5 的 `defeat-handoff/` 保存战败分派、等待确认画面和片头读取证据。窗口用例 `fdps_original_event0_window` 与 `fdps_original_event5_window` 使用各自的活动存档，按键跳过片头，再对照行军和对白。事件 5 的用例还核验战败画面与片头音源。

事件 5 的本机证据包含 `render-latches/SHA256SUMS` 时，CMake 会注册 `fdps_original_event5_loss_frame`。它复用同一原版存档触发事件 5，按 `LOSS-DRAW-START-*` 和 `LOSS-DRAW-COPIED-*` 中记录的时钟绘制最后一帧战场，再合成 `GAMEOVER.SAF` 首帧。两帧均比较全部像素索引和调色板。窗口用例继续核对实际按键后的画面和演出时序。

用 `FDPSSDL_ORIGINAL_TURN_EVENT_3_RECORDING`、`FDPSSDL_ORIGINAL_TURN_EVENT_26_RECORDING` 和 `FDPSSDL_ORIGINAL_TURN_EVENT_44_RECORDING` 指定相应的 DOSBox-X 记录目录。每个目录包含原版执行事件的 `report.json`、隔离的 `dos/FDE.SAV`，以及调用前后的 `EVENT-BEFORE-ACTORS.BIN` 和 `EVENT-AFTER-ACTORS.BIN`。

`ctest -R '^fdps_original_turn_event_' --no-tests=error` 比较回合、阵营、派发顺序和单位记录，并检查事件只提交一次。新加入单位的 `0x28–0x30` 是原版分配后未初始化的字节，逐字节比较覆盖该单位的其余字段。事件 26 还检查安装归档中的四页对白。桌面测试从同一份存档进入战场，按键跳过片头，经「行军」确认触发事件。WGC 在确认和翻页输入前就绪，测试检查画面所属的对白页，在输入序列结束后逐帧计算差异。窗口测试的画面和音源结果单独记录。

事件 9、14、23、24 和 25 的记录目录由 `FDPSSDL_ORIGINAL_TURN_EVENT_<编号>_RECORDING` 指定。事件 9 使用关卡 6 第 2 回合。事件 14 使用关卡 8 第 15 回合，窗口用例还核对增援后的对白并按键返回战场。事件 23 使用关卡 15 第 5 和第 15 回合，后一份记录放在 `turn15/`。事件 24 使用关卡 16 第 8 和第 9 回合，后一份放在 `turn9/`。事件 25 使用关卡 17 第 4 和第 13 回合，后一份放在 `turn13/`。

为单独触发事件 9、23 和 24，从 DOSBox-X 运行原版保存战场，再在隔离副本中指定触发回合并更新校验和。记录包含事件调用前后的单位表、输入、窗口画面和 CD 播放请求。对应的 `fdps_original_event<编号>_window` 用例比较标题、战场及行军确认画面，并核对事件只触发一次、单位数符合预期。事件 9、23 和 24 的用例还检查从标题到战场的 CD 曲目来源。

用 `FDPSSDL_ORIGINAL_TURN_EVENT_17_RECORDING` 指定 `turn-event-17/` 原版证据目录。MAP10 第 4 回合加入第 5 组，单位数从 26 增至 42。第 7 回合使用已加入第 5 组的活动存档，加入第 4 组后单位数增至 58。原版接着在槽位 52 和 44 各绘制 12 帧，再播放片段 15。`fdps_original_event17_window` 按键跳过片头，对照两个回合的行军确认、增援镜头和对白。

用 `FDPSSDL_ORIGINAL_TURN_EVENT_19_RECORDING` 指定 `turn-event-19/` 原版证据目录。用例从 MAP13 第 5 回合的活动存档进入战场，确认行军后触发第 6 回合增援。`fdps_original_turn_event_19` 核对增援单位记录和对白。`fdps_original_event19_window` 还对照两个镜头的停留帧、对白画面和 CD1 曲目来源。

事件 36 使用 CD2 的 MAP23 活动存档。将六份取证保存在 `FDPSSDL_ORIGINAL_TURN_EVENT_36_RECORDING` 指定目录的 `turn5/`、`turn7/`、`turn8/`、`turn10/`、`turn13/` 和 `turn15/` 中。第 7 回合的存档从第 6 回合开始，行军后在玩家阶段触发。取证还包含首段对白调用时的 `EVENT-DIALOGUE-ACTORS.BIN` 和 `EVENT-FRAGMENT.BIN`。逻辑用例核对对白前后的单位记录与对白页数。Windows 窗口用例 `fdps_original_event36_turn<回合>_window` 按键跳过片头，从 CD2 载入，核对行军、每页对白及 CD2 播放来源。

排查第 5 回合的行军换色时，复用本机参照目录中的 `turn5/palette-timing/world-frames.json`。记录包含 178 次原版战场显存提交和 40 个帧内计时检查点。用同一存档和输入核对回扫、调色板和游戏时钟的先后顺序。

`turn5/palette-timing/raster-workload.json` 记录 DOSBox-X 固定 20,000 cycles 时的原版行军和收框计时，包含完整输入和媒体摘要。六帧收框混色每行约 0.67 ms，全页复制约 1 ms。战场视口的显存复制约 1.33 ms。核对行军提交顺序时，从答复写入算到第一帧战场提交，同时记录收框底图、回扫和两次取时。

`turn5/page-raster-timing/` 保存第 2 页连续八帧的原版取时记录。首格的动态图块在地图调用后约 13 µs 取时，地图绘制完成后约 22.76 ms 完成消息和翻页箭头的叠画，再等待回扫。

`turn5/route-planning-timing/` 记录每个行军单位从开始寻路到首次重绘或原地结束的耗时，共十条。`turn5/dialogue-workspace/` 保存前四页在绘制前后的原版地图工作区，可结合 `indexed/` 区分循环色、动态图块与翻页箭头的相位差异。第 2、4 页左上方的像素来自 M230 的第 492、493 号动态图块。`turn5/page-raster-timing/` 记录第 2 页的八个连续帧。首个动态图块在地图调用后约 13 微秒取时。首帧复制耗时约 48.74 毫秒，随后每四次回扫复制一帧，约 57.06 毫秒。

通过 `FDPSSDL_ORIGINAL_AI_SPELL_{3,26,44}_RECORDING` 指定各事件存档的法术评分取证目录。用例 `fdps_original_ai_spell_*` 读取 `dos/FDE.SAV` 和原版评分时的单位转储，核对分数、选中的法术和中心格。实际施法时，再用原版派发的目标列表核对受影响单位及其顺序。事件 3 和 44 的首个候选分数为 0。事件 26 中，单位 23 选择法术 7，中心格为 `(12,6)`，分数为 28，作用于槽 0、6、8。

用 `FDPSSDL_ORIGINAL_FIELD_SPELL_RECORDING` 指定事件 26 的完整施法取证目录。`fdps_original_field_spell_damage` 使用原版出手前后的单位记录、逐目标参数和随机状态，检查一次扣费、三次结算、取消与行动位。桌面实跑读取同一存档，按键跳过片头，记录范围光标、受击和目标切换的窗口画面，以及战斗选曲和 SAF 采样来源。实跑中如因计时得到不同随机状态，另用相同输入核对伤害和受击画面。

连续施法画面复测另用同一存档的隔离副本，将预期的三个目标的当前 HP 调为 1 并更新校验和。确认两端实际命中相同的三个目标后，按原版显存写入前的完整画面顺序核对两端 WGC。每次记录同时保留窗口采集到的 DAC 换色、跨帧扫描和清屏样本，用于核对进出战斗时的画面状态。

用 `FDPSSDL_ORIGINAL_FIELD_AI_ROUND_RECORDING` 指定关卡 27 事件 44 后的敌方回合记录。目录包含 `dos/FDE.SAV` 和 `ATTACK-00-*` 至 `ATTACK-06-*` 七组转储。`fdps_original_field_ai_round` 按各场记录恢复原版出手前的单位表和随机状态，使用安装归档中的 SAF 时长核对落点、目标、反击时点及结算后的单位表。第 3 回合的窗口画面和实跑存档需连续运行到玩家恢复操作后另行检查。

用 `FDPSSDL_ORIGINAL_FIELD_AI_REWARD_RECORDING` 指定同一场景的反击升级记录。目录包含 `seed.SAV`、`FIRST-DUEL-*`、`EXPERIENCE-*` 和 `LEVEL-*` 转储。`fdps_original_field_ai_reward` 从原版出手时的随机状态重放至升级，核对经验、演出结束后写回的余数和全部活动单位字节。用例按原版记录的绘制时钟对照 15 帧浮字及首帧升级面板的完整显存和调色板。连续播放的画面与时序仍以实际窗口验收。

用 `FDPSSDL_ORIGINAL_MARCH_OPEN_RECORDING` 指定行军开始记录。目录包含 `seed.SAV`、菜单关闭后的 `march-background.vga`、六帧 `march-open-*.vga`、`march-question.vga`、`march-confirmation.vga` 及 `MARCH-CONFIRMATION-*.BIN` 时钟转储。`fdps_original_march_open` 逐帧核对完整显存和调色板，并检查第一幅确认画面只读取一轮地形和单位时钟。

用 `FDPSSDL_ORIGINAL_MARCH_REPLY_RECORDING` 指定行军答复记录。目录包含 `seed.SAV`，以及确认和取消各自的 `*-before.vga` 和 `*-reply.vga`。四帧均须由原版窗口 WGC 验证。`fdps_original_march_reply` 从同一安装目录读取两条答复，核对叠加答复后的完整画面与调色板。

用 `FDPSSDL_ORIGINAL_FIELD_AI_RETURN_RECORDING` 指定前两次普攻结束后的战场记录。目录包含 `dos/FDE.SAV`、`FIRST-RETURN-*` 和 `SECOND-RETURN-*` 的单位、时钟及地形转储，以及两帧经 WGC 核对的 `.vga` 文件。`fdps_original_field_ai_returns` 用同一状态核对行动位、隐藏光标后的战场显存和完整调色板。两端实际演出耗时与第 3 回合存档仍以连续窗口实跑验收。

用 `FDPSSDL_ORIGINAL_EVENT44_READY_RECORDING` 指定原版从 CD1 启动并换至 CD2 读回关卡 27 第 3 回合的取证目录。目录包含 `event44-ready-draw` 的 `report.json`、16 帧战场显存、各帧的绘制时钟转储和 `ready-series/` 中的 WGC 截图。报告须有换盘前后的盘号、确认后的 20 秒等待参数和 CD2 第 05 轨记录。持久取证副本可将原版通过游戏菜单写出的活动存档存为目录内的 `fixture.sav`。旧记录仍可使用 `fixture.path`。两种路径都按原报告中的 SHA-256 核验。

在配置好的 Windows 构建目录运行 `ctest -C Release -R '^fdps_original_event44_ready_window$' --no-tests=error`。测试先用原版记录的绘制时钟比较 16 帧的像素索引和完整调色板，覆盖地形栏小像的三个相位。窗口测试加载原版存档的副本，按键跳过片头，逐像素核对换盘提示、确认画面及换盘后的 16 张战场画面，并检查是否播放 CD2 第 05 轨。光标回到原保存位置后，通过游戏菜单写回活动存档，逐字节比较整个文件。

若取证记录包含 `close_draw`，测试也会检查收起换盘提示时的底图、逐次时钟读取和单位步态计数。该记录须覆盖一次绘制途中发生的时钟变化。

### 显示需求与恢复

F2 输入和准备、G2 战斗、G3 准备和物品、G4 详情和运行流程默认保持显示现状。收据中 `status=preserved`、`requested=false`、`acquired=false` 表示没有申请显示需求，`released=false` 表示无需撤销。启动前的显示快照不能证明全程熄屏。

仅在确需恢复或临时保持显示时，显式选择 `run_f2_prepare_check.py --wake-display` 或 `run_original_battle_animation.py --hold-display`。工具在请求线程调用 `SetThreadExecutionState`，失败时停止，不再模拟鼠标移动。成功、失败或取消后都要核对撤销结果。不得周期轮询或循环唤醒，不修改用户混音器。

若临时需求不足，先记录活动方案 GUID、供电方式和拟改项的原 AC／DC 值。优先复制原方案，只修改当前供电方式下必要的超时，记录临时 GUID 及实际查询值。清理本轮窗口、进程并核验来源后，恢复原方案、删除本轮副本并重新查询。用户已切换到其他方案时保留并报告冲突，不覆盖用户选择。请求线程须在成功、失败或取消后恢复原需求。异常中断后在下轮窗口启动前核实并恢复本任务的遗留设置。

DOSBox-X 的 WAV 按当前原版参照使用 48 kHz。SDL 应用混音与 Windows 进程回环分别按各自的 WAV 格式核验。

### FD2 战斗音效录音与回放

[实窗工具](../../tools/run_original_battle_animation.py)对物理命中、法术 0、治疗 13 各用一份受控活动档。用已核验的 Windows 测试构建、窗口驱动、DOSBox-X 和版本化配置。以下命令在仓库根目录执行。每次选择一个仍待验的场景，已有原版记录时只启动 SDL。目录名中的序号用于标识本机记录，换候选时只改 `$out`。需要 Pillow、NumPy 和 SciPy。

```powershell
$game = 'build/fd2-supplement-stage16-msvc/Release/fd2sdl.exe'
$driver = 'build/fd2-supplement-chest-msvc/Release/fd2_field_play_input_driver.exe'
$dos = 'build/test-artifacts/tools/dosbox-x-2026.10.01/bin/x64/Release SDL2/dosbox-x.exe'
$bootstrap = "$env:LOCALAPPDATA/DOSBox-X/dosbox-x-2026.10.01.conf"
$scenario = 'physical-full-hit' # 另两项为 player-magic0、player-heal13
$reference = "build/test-artifacts/dosbox-reference/fd2/core-animation/$scenario-01"
$out = "build/test-artifacts/runs/fd2-interactions/$scenario-02"
$mode = if (Test-Path -LiteralPath $reference) { '--recording' } else { '--reference-output' }
& $driver run-job 600000 python -B tools/run_original_battle_animation.py --root . --driver $driver `
    --dosbox $dos --bootstrap $bootstrap --sdl $game --scenario $scenario --artifacts $out `
    $mode $reference --sdl-audio-source app-mix --verify-core
if ($LASTEXITCODE) { throw "检查本次回执 $out" }
python -B tools/verify_fd2_battle_recordings.py --game $game "$out/comparison.json"
```

- 首次使用 `--reference-output` 时，按[原版身份检查](../formats/original-reference.md)核对 20 份资源、版本化配置和实际命令，仅将已核资源复制至临时挂载。保留测量档、原始 WGC、录音和回执。失败后检查现有文件，不覆盖原报告。
- `--recording` 核对场景、输入档、按键、窗口进程、连续帧、录音及实测存档。标题前的 ESC 次数可以不同，选续关至保存的按键必须相符。复用时新分析结果留在本次运行目录。
- `--verify-core` 只检查每类动作规定的关键帧和每组音效的代表峰。[录音复核工具](../../tools/verify_fd2_battle_recordings.py)再查已配对画面的完整整数缩放和精确 RGB 值、最终存档、每个预期声音的峰数和顺序。可一次传入多个不同场景的 `comparison.json`。退出 1 时分别看 `exact_pairs`、`same_save` 和 `expected_peaks`。
- 录音比较沿用原始 11,025 Hz 样本的前 661 点，重采样至 48 kHz，逐段找归一化相关峰。相邻起点至少隔半个模板，最低相关系数 0.8，与同一窗口次优候选至少相差 0.05。同字节样本保留所有别名。只报告每份 WAV 内的峰间隔，不能推断运行中的音库指针、按键生效时刻、设备输出或整段演出的时序一致性。

### 标题与自然开场对照

只核对标题菜单的输入与像素时，运行 [`fd2_title_dosbox_replay`](replay.md#原版显存对照)。以下命令另查两个实际窗口的后台按键投递、窗口尺寸和显示结果。

以下是当前目录结构的示例，不是新执行记录。需要匹配的 DOSBox-X、原版资源、MSVC 测试构建和 Python 的 Pillow。确认实际 DOSBox-X EXE 路径；使用新产物目录。以 owned Job 包裹 Python 和子进程树：

```powershell
$driver = './build/windows-test/Debug/fd2_field_play_input_driver.exe'
$game = './build/windows-test/Debug/fd2sdl.exe'
$dosbox = 'C:/Tools/DOSBox-X/dosbox-x.exe'
& $driver run-job 180000 python -B tools/run_original_comparison.py --root . --game $game --driver $driver --dosbox $dosbox --artifacts build/test-artifacts/dosbox-reference/fd2/title-menu
```

`run_original_comparison.py` 核标题菜单方向键和取消，不覆盖新游戏。`run_original_opening.py` 以相同参数执行自然开场，需单独的目录和足够的 Job 时限。`run_original_end_turn.py`、`run_original_load.py` 分别检查回合和活动存取档，使用有正确前置状态的原版 `START.SAV` 或显式只读夹具。先阅读对应脚本的场景与判据，不能把受控夹具换成任意外来存档。历史原版截图和来源资格见[历史证据索引](../history.md)。

对还原了随机成长的参照，`run_original_reward.py --scenario learn` 用原资源逐项核对升级成长与学法术提示。两端分别核对成长范围，各自保留抽取值。此场景的验收止于学法术提示。

### FD2 服务与片尾录音

以下命令用于 Windows。沿用[逐关实窗回放](#fd2-按关卡和分支回放)已核对的构建树和输入。先准备好 `$driver`、`$game`、`$dos`、`$bootstrap` 和 `$build`。示例中的编译配置为 Release。开窗前关闭上一例的进程，按原版、SDL 的顺序串行操作。只在没有同条件参照时采集原版，每次重采另选新目录。遇到采集失败先保留原始回执。

```powershell
$ref = 'build/test-artifacts/dosbox-reference/fd2'
$runs = 'build/test-artifacts/runs'
$run = "$runs/fd2-interactions"
$musicRef = "$ref/settlement-audio"
$musicRun = "$run/settlement-audio"
$window = 'tests/platform/windows/fd2_settlement_window.py'
$replay = 'tests/platform/windows/fd2_stage_replay.py'
$hotel = @('--source',"$runs/fd2-stages-15-19/entry-stage17-entry-02",
    '--archive-case','stage18-entry','--reinforcement',"$ref/stage-opcodes/opcode46-chapter19",
    '--audio-excerpt','hotel')
$credits = @('--source',"$runs/fd2-stages-25-29/entry-stage25-five-01",
    '--archive-case','stage26-five','--audio-excerpt','credits')
foreach ($name in 'settle-stage18-entry-01','settle-stage26-five-01') {
    $route = if ($name -like '*stage18*') { $hotel } else { $credits }
    if (-not (Test-Path -LiteralPath "$musicRef/$name")) {
        & $driver run-job 420000 python -B $window --driver $driver @route --dosbox $dos `
            --bootstrap $bootstrap --output "$musicRef/$name"
        if ($LASTEXITCODE) { throw "原版采集失败 $name" }
    }
    & $driver run-job 420000 python -B $replay --driver $driver --game $game `
        --recording "$musicRef/$name" --output "$musicRun/$name"
    $code = $LASTEXITCODE
    if ($code -notin (0,1) -or -not (Test-Path -LiteralPath "$musicRun/$name/pair.json")) {
        throw "配对未完成 $name"
    }
    $pair = Get-Content "$musicRun/$name/pair.json" -Encoding utf8 -Raw | ConvertFrom-Json
    if (-not $pair.same_result -or $pair.frames.original_only -or $pair.frames.sdl_only) {
        throw "画面顺序或状态不同 $name"
    }
    Write-Output "$name 逐像素对照退出码 $code"
}
```

`hotel` 覆盖第 18 关结算、14 页对白和第 19 关酒店保存。`credits` 从短结局最后一页对白附近开始录音，到第二段字幕结束采集。录音截段有独立的结果名，不能代替完整结局。原版 HOST_W 启停必须绑定到已核实的窗口，SDL 取测试静音前的应用混音。实窗逐像素对照退出 1 时保留失败，只要顺序、状态、录音和回执均完整，仍能单独核对音乐。

教会场景从标题载入同一受控档，经服务菜单回到酒店，保存至首槽。复活成功和两种转职都在确认前等持续 WGC 就绪，核实最后提示进入等待状态，确认退出并返回服务菜单后才停止录音。复活不足一元仅验提示、取消及存档。转职从原表指定范围内逐一重画候选数值，以实际提示确定增量，再按每端的结果推演保存内容。任何一项不唯一、缺失或顺序错误都不能通过。

单查拒绝和取消时，将下方循环的场景换成 `'p3-revive-cancel','p4-promote-cancel'`。先选「否」，重新确认时按 Esc，再从名单返回、出店、进店。复活需保留金钱和退场状态，特殊转职需保留原职业和物品 90。要求酒店写盘时间发生变化、整档仍与输入档相同。两条路线不进入成功演出。复核时显式指定对应的 SDL 候选和已保存的两端回执。

```powershell
$services = @('--reference',$ref,'--runs',$runs,'--dosbox',$dos,'--bootstrap',$bootstrap)
python -B tools/verify_fd2_services.py @services --game $game --church "$run/church" `
    --cancel-only --output "$run/church-cancel-01.json"
if ($LASTEXITCODE) { throw '教会取消复核未完成' }
python -B tools/analyze_fd2_prepare_frames.py --church-cancel "$run/church-cancel-01.json"
```

```powershell
$service = 'tests/platform/windows/fd2_service_window.py'
foreach ($name in 'p3-revive-insufficient','p3-revive','p4-promote-normal','p4-promote-special90') {
    $job = @('run-job',300000,'python','-B',$service,'--driver',$driver,'--scenario',$name)
    if (-not (Test-Path -LiteralPath "$ref/church/$name-01")) {
        & $driver @job --dosbox $dos --bootstrap $bootstrap --output "$ref/church/$name-01"
        if ($LASTEXITCODE) { throw "原版教会采集失败 $name" }
    }
    & $driver @job --game $game --output "$run/church/$name-01"
    if ($LASTEXITCODE) { throw "SDL 教会采集失败 $name" }
}
```

[存档和画面复核](../../tools/verify_fd2_services.py)默认读取各端的 `-01` 目录。重采 SDL 后用 `--sdl-retry p4-promote-normal-02` 这样的参数逐项指明，不自动跳过首轮失败。省略 `--church` 时单独复核 2026-12-08 商店归档，区分原始帧、仅有逻辑图和非整数色块，旧程序按回执中的摘要计。命令退出 0 只表示所列输入、回执和状态检查完成，逐像素差异见 `different`。只有具备相应本地归档时才执行商店命令。

```powershell
$services = @('--reference',$ref,'--runs',$runs,'--dosbox',$dos,'--bootstrap',$bootstrap)
python -B tools/verify_fd2_services.py @services --output "$run/shops-01.json"
python -B tools/verify_fd2_services.py @services --game $game --church "$run/church" `
    --output "$run/church-01.json"
if ($LASTEXITCODE) { throw '教会复核未完成' }
cmake --build $build --config Release --target fd2_bgm_probe
if ($LASTEXITCODE) { throw '音乐探针构建失败' }
$probe = "$build/Release/fd2_bgm_probe.exe"
python -B tools/verify_fd2_settlement_music.py --probe $probe --game $game `
    "$musicRun/settle-stage18-entry-01/pair.json" "$musicRun/settle-stage26-five-01/pair.json"
python -B tools/verify_fd2_settlement_music.py --probe $probe --game $game `
    --church-report "$run/church-01.json"
```

[音乐复核](../../tools/verify_fd2_settlement_music.py)用实际音频后端分别渲染 15 首可用曲目的前 36 秒。酒店与片尾取预定检查点附近的窗口。教会取录音开始后 0.70–2.30 秒和停止前 1.45–0.45 秒。工具比较主要频率随时间的变化，输出所有候选及得分。只有每个窗口的指定曲目都独占首位才退出 0。此项不判断播放时钟、音色、响度、整段波形或扬声器输出。

### FD2 战场道具归档复核

[道具复核工具](../../tools/verify_fd2_item_records.py)只读本地 2026-12-08 的归档。由 `runs/fd2-early-and-items-20261208/verification-summary.json` 定位 35 组配对，核对归档清单、输入投递、原始窗口、夹具和退出后的保存状态。单端的 `probe_cases_passed` 只表示该端完成。工具另用原表重算道具效果，与各端详情页、测量位置和整档核对，最后比较两份存档。只读路线要求退出后旧档未变。原版与历史 SDL 有整帧差异或原图不合格时退出 1，检查 JSON 中每组的 `frames` 和 `missing`。缺任一来源时不得补零或改用其他候选。

```powershell
python -B tools/verify_fd2_item_records.py --artifacts build/test-artifacts --dosbox $dos `
    --output build/test-artifacts/runs/fd2-interactions/items-01.json
python -B tools/analyze_fd2_item_frames.py --items build/test-artifacts/runs/fd2-interactions/items-01.json `
    --output build/test-artifacts/runs/fd2-interactions/items-phases-02.json
```

[画面定位](../../tools/analyze_fd2_item_frames.py)只读已完成的复核报告，保留原始整帧差异和未配对数。两端镜头必须能由地形独立定位到同一位置。范围查色表取各自回执中的编号，各需至少一整格地形支持。角色按原图合成上移六行的站姿、光标、上方菜单和地形板小图。屏幕下缘只见一行时保留全部可能站姿。旧 SDL 撤销命令后缺失的状态板单独列出，不从剩余差异扣除。工具不签核时钟或当前候选。

### FD2 掉落与法术旧档

[旧档复核工具](../../tools/verify_fd2_loot_records.py)核对本地 `battle-magic-and-loot/` 的十组战利品和宝箱以及三组法术列表、伤害和治疗。只读检查原版输入、图像和存档。历史 SDL 侧只剩回执、终值和文件摘要，不能比对整帧。当前 `fd2_event_probe` 走正式活动档读取入口，输出单位记录及绘制侧的图像缓存编号。对照原版 `0x10010` 检查隐藏单位、首次出现顺序和重复编号。两次保存要分别核对整档，旧版差异重算校验和后还必须命中整份密文摘要。

```powershell
cmake --build $build --config Release --target fd2_event_probe
if ($LASTEXITCODE) { throw '事件探针构建失败' }
$probe = "$build/Release/fd2_event_probe.exe"
python -B tools/verify_fd2_loot_records.py --reference $ref --dosbox $dos --probe $probe `
    --output "$run/loot-01.json"
```

### FD2 四槽跨关互读

[四槽窗口](../../tests/platform/windows/fd2_manual_interop_window.py)使用第 4、5、11 关的三份酒店档。先核对原版和 SDL 的结算回执及两个整档的摘要。首轮用对端的槽 0 组合出关号分别为 4、1、5、11 的四个槽。保留第 4 关来源的活动区、槽 1 和各槽未写尾部。这一步是受控组合。后面三轮直接读取对端上轮的末档。

每轮从标题读槽 `i`，进酒店另存到 `(i+1)%4`。取消选槽后从酒店读 `(i+2)%4`，存回 `i`。两次读取时选中关号都只出现一次。两次保存都要重开选槽画面，取消和读档不应改写文件。每次写盘依据 [0x2968d 的写入范围](../../tools/fd2_transition_oracle.py)核对 22,987 字节。四轮覆盖标题和酒店各四个读取位置。

`$game`、`$driver`、`$dos` 和 `$bootstrap` 分别指向待测程序、实窗驱动、DOSBox-X 及其配置。`$replays` 指向已核对的结算配对目录。`$out` 用本轮新目录。只在对应原版参照缺失时采集。如果同名记录失败，保留原件，另设后缀并明确替换数组中那一项。

```powershell
$script = 'tests/platform/windows/fd2_manual_interop_window.py'
$storage = 'build/test-artifacts/dosbox-reference/fd2/manual-interop'
$out = "build/test-artifacts/runs/manual-$([guid]::NewGuid().ToString('N'))"
$dosCases = 0..3 | ForEach-Object { "$storage/slot-$_-1" }
$gameCases = 0..3 | ForEach-Object { "$out/slot-$_-1" }
$pairs = @('--pairs', "$replays/settle-opcode11-chapter4-01/pair.json",
    "$replays/settle-opcode17-chapter5-01/pair.json", "$replays/settle-stage10-entry-01/pair.json")
for ($i=0; $i -lt 4; $i++) {
    $job = @('run-job',170000,'python','-B',$script,'--driver',$driver,'--slot',$i)
    if (-not (Test-Path -LiteralPath $dosCases[$i])) {
        $from = if ($i) { @('--previous',$gameCases[$i-1]) } else { $pairs }
        & $driver @job --dosbox $dos --bootstrap $bootstrap --output $dosCases[$i] @from
        if ($LASTEXITCODE) { throw '原版读回失败' }
    }
    $from = if ($i) { @('--previous',$dosCases[$i-1]) } else { $pairs }
    & $driver @job --game $game --output $gameCases[$i] @from
    if ($LASTEXITCODE) { throw 'SDL 读回失败' }
}
python -B tools/verify_fd2_manual_interop.py --driver $driver --game $game --dosbox $dos @pairs --original @dosCases --sdl @gameCases
if ($LASTEXITCODE) { throw '四槽证据不完整或整帧有未解释的差异' }
```

[独立复核](../../tools/verify_fd2_manual_interop.py)核验对端交接、输入送达、游戏响应、每次读写及原始帧。重放已有原版记录时，复核命令另加 `--recorded-sdl` 和原先第 0、1、2 轮的三个 SDL 目录，使用当时的三份结算配对和原版目录。复核会先确认新旧 SDL 交接档逐字节相同，再核对当时提供给原版的回执。城镇整帧依据进城底图、当前关号及人物步态复原。酒店选槽时若眨眼，先核验两端完整的 80×80 头像，再将对应资源换入原画面核对整帧。原始像素差保留在 `differences` 中。

单独检查退店底图时，在仓库根目录运行 `& "$b/Release/fd2_field_prepare_play_test.exe" --town-background`。它用真实资源核对五个菜单位置、无效关号和重新入城。涉及存档读写或服务循环变动时再按上面的实窗流程核对。

### FD2 标题长按与四槽菜单

[采集器](../../tests/platform/windows/fd2_title_input_window.py)使用 Windows WGC 和同一轮的 PID、HWND。沿用上述 `$ref`、`$run`、`$driver`、`$dos`、`$bootstrap` 和 `$game`。仅活动档取自然首存。仅手工档由本地 `START.SAV` 在内存把活动关号置为 FF 并重新计算校验和，保留两个有效手工槽。两个类型都有时直接取 `START.SAV`。两端都要求启动后默认选中 START，打开 LOAD 后核整张 310×86 选槽面板。原件、隔离档内容和修改时间保持不变。

```powershell
$first = "$ref/early-stages/empty-start-v2/natural-stage0-measured.SAV"
$title = 'tests/platform/windows/fd2_title_input_window.py'
foreach ($mode in 'mixed','active','manual') {
    $job = @('run-job',180000,'python','-B',$title,'--driver',$driver,'--mode',$mode,'--first-save',$first)
    if (-not (Test-Path -LiteralPath "$ref/title-input/$mode-01")) {
        & $driver @job --dosbox $dos --bootstrap $bootstrap --output "$ref/title-input/$mode-01"
        if ($LASTEXITCODE) { throw "原版标题采集失败 $mode" }
    }
    & $driver @job --game $game --output "$run/title-input/$mode-01"
    if ($LASTEXITCODE) { throw "SDL 标题采集失败 $mode" }
}
python -B tools/verify_fd2_title_input.py --reference "$ref/title-input" --sdl "$run/title-input" `
    --game $game --first-save $first --output "$run/title-01.json"
```

[复核工具](../../tools/verify_fd2_title_input.py)分开检查按键投递、松键后至少 600 毫秒的选择保持和游戏画面。要求长按时长由 QPC 回执证实且远离重复阈值，短按在 80–150 毫秒内释放，不含 150 毫秒。重复次数仅供预测最终选项。所有检查点都核实整数放大色块，再逐像素比较 320×200 逻辑整帧。

#### FD2 片头跳过与标题音乐

[采集器](../../tests/platform/windows/fd2_intro_skip_window.py)沿用上面的窗口驱动、原始 `START.SAV` 和版本锁定。两次运行须串行。按真实滚动位置等待闪电和下一处检查点，各端只按一次 Esc。不允许启动时自动跳过或按固定秒数猜测画面。已有匹配原版记录时直接复用，SDL 输出选新的空路径。

```powershell
$skip = 'tests/platform/windows/fd2_intro_skip_window.py'
$job = @('run-job',180000,'python','-B',$skip,'--driver',$driver)
$o = "$ref/title-input/skip-01"
$s = "$run/title-input/skip-01"
if (-not (Test-Path -LiteralPath $o)) {
    & $driver @job --dosbox $dos --bootstrap $bootstrap --output $o
    if ($LASTEXITCODE) { throw '片头原版采集失败' }
}
if (-not (Test-Path -LiteralPath $s)) {
    & $driver @job --game $game --output $s
    if ($LASTEXITCODE) { throw '片头 SDL 采集失败' }
}
$probe = 'build/fd2-supplement-stage16-msvc/Release/fd2_bgm_probe.exe'
python -B tools/verify_fd2_intro_skip.py --original $o --sdl $s --driver $driver --game $game --probe $probe
```

[复核工具](../../tools/verify_fd2_intro_skip.py)核实投递回执、画面顺序和前后存档，另列按键到红屏、标题的时间及红屏到标题间的共同画面。标题静置录音按程序混音的第 0.5 至 5.5 秒与本地曲库比对。曲目排名、整帧相同和时钟是否一致分别报告。

#### FD2 法术选择与事件出口

Windows 测试树 `$b` 启用 `BUILD_TESTING` 和 `FD2SDL_TEST_ORIGINAL`。需要记录分支时在配置阶段追加 `-DFD2SDL_TEST_FLOW_TRACE=ON`。默认关闭，发行构建保持关闭。`$image` 指向已验证的原版 LE 重定位镜像。Python 需要本地 Unicorn 和 Pillow。原版指令在受控参数下执行，游戏进程不读取该镜像。

```powershell
cmake --build $b --config Release --parallel --target fd2_field_magic_commit_test fd2_strike_probe fd2_result_probe
$pattern = '^field_ai_magic_(matrix|immunity)$'
ctest --test-dir $b -C Release -N -R $pattern
ctest --test-dir $b -C Release -R $pattern --no-tests=error --output-on-failure
$probe = "$b/Release/fd2_strike_probe.exe"
python -B tools/verify_fd2_ai_scores.py --image $image --probe $probe
python -B tools/verify_fd2_counter_gates.py --image $image --probe $probe
python -B tools/verify_fd2_results.py --image $image --probe "$b/Release/fd2_result_probe.exe" `
    --roster-interior 1> "$run/roster.json" 2> "$run/roster.log"
python -B tools/audit_fd2_flow_trace.py --log "$run/roster.log"
python -B tools/audit_fd2_action_exits.py --runs $runs --reference $ref
python -B tools/verify_fd2_equipment_records.py --reference "$ref/battle-and-equipment" --dosbox $dos
```

- [AI 评分](../../tools/verify_fd2_ai_scores.py)按目标组分别检查法术和物品。修复后追加 `--failed <首次报告.json>` 只重放同一镜像、同一输入集的差异。法术选择测试可按 `--ai-matrix 9:0 30:0 30:1` 限定法术编号与演出开关。
- [反击资格](../../tools/verify_fd2_counter_gates.py)对照原版 `0x1f0dc` 和生产函数。每组传入原版顺序的两条活动记录。核对 215 个编号、8 个槽、空栏、优先级、坐标和状态，不执行战斗演出。
- [动作出口](../../tools/audit_fd2_action_exits.py)要求保留前三批回调报告、各阶段专项探针和五箱配对。按关号区分同号动作，逐条检查输入摘要、条件、对白和关键提交。报告区分旧档推导、局部探针、配对实窗及前置条件排除的失败出口。核对库存门时也要检查是否存在绕开它的路径或后续写入。该报告不计为实测流程日志。
- [出口清单](../../tools/audit_fd2_flow_trace.py)只接收关卡、公共事件和准备服务中实际执行的分支。预检遍历不计，错误出口另列。`--log` 可多次指定，用于非图形 CTest 的 `-V --output-log` 日志。窗口脚本将游戏输出单独写入 `game.log`。共用实窗逐个传入 `--window <含 report.json 的目录>`，逐关回放传入 `--replays <本轮回放根目录>`。两者均需 `--game <本轮候选>`，先核对候选摘要、配置和正常退出，再按日志归并。不要对同一目录同时指定两种来源。缺记录需查实际触发条件。
- [装备和战斗旧档](../../tools/verify_fd2_equipment_records.py)按实际输入、画面与状态识别场景。保留旧 SDL 身份及截图缺失项，不作当前版本验收。

#### FD2 入场和胜负对白差异汇总

[逐页诊断](../../tools/analyze_fd2_story_frames.py)从实窗配对回溯到触发档。入场先验证前次结算和酒店档，再按实际出阵名单生成对白。传入该次采集的 SDL 程序。可重复传入 `--prior` 指定同一配对的早期报告，每次只复核尚有残差的页。保留首次原始差异。下面以本机第 22 关交接为例。

```powershell
$runs = 'build/test-artifacts/runs'
$run = "$runs/fd2-interactions"
$batch = "$runs/fd2-stages-25-29"
$folder = "$runs/fd2-stages-20-24/settle-stage22-five-01"
$session = Get-Content "$folder/report.json" -Encoding utf8 -Raw | ConvertFrom-Json
$candidate = $session.processes[0].command[0]
if ((Get-FileHash $candidate).Hash -ne $session.exe_sha256) { throw '该版本的程序已变化' }
python -B tools/analyze_fd2_story_frames.py --game $candidate --image $image "$folder/pair.json"
```

[汇总工具](../../tools/summarize_fd2_story_frames.py)读取各批 `pair.json` 和已经取得的诊断报告。早期整批报告在末五关目录，随后按 `story` 和 `entry` 各自的复核顺序合并。拒绝候选不符、先前报告缺失、错页、漏页和重复计入已证实的页。未覆盖的其他帧单列。下列命令只读文件，不启动游戏。

```powershell
$reports = @((Get-ChildItem "$batch/story-frames-*.json" | Sort-Object Name).FullName)
foreach ($group in 'story','entry') {
    foreach ($d in (Get-ChildItem $run -Directory -Filter "$group*" | Sort-Object Name)) {
        if ($d.Name -match "^$group(-[0-9]+)?$") { $reports += (Get-ChildItem $d.FullName -Filter '*.json' | Sort-Object Name).FullName }
    }
}
$summary = python -B tools/summarize_fd2_story_frames.py --runs $runs @reports
if ($LASTEXITCODE -ne 0) { throw '有未解释的对白差异或证据链断裂' }
$summary | ConvertFrom-Json | Select-Object -ExpandProperty sections
```

#### FD2 城镇和战场画面归类

[准备画面检查](../../tools/analyze_fd2_prepare_frames.py)回溯酒店档和手工槽名册。城镇选项要求 312×192 完整图层匹配，酒店和出阵提示的头像要匹配整个 80×80 区域。出阵选人核实图标形态、变更像素和形态变化范围。已保存的 `handoffs.json` 有出阵记录时直接沿用，单独的胜利档仍需检查双方原件和写档。

[战场定位](../../tools/analyze_fd2_field_frames.py)核对存档、镜头、移动范围查色表、地形、角色和焦点小图。初查用 `--output` 指定新的空目录。后续按顺序追加 `--prior`，每次只算尚未解释的帧。配对结果和原始截图保持只读。两个早期目录记录了中止前完整写出的配对。其余进度从下一份报告继续。汇总时 `unresolved` 仍保留旧版差异。`pending` 排除已有新版本证据的结果页。只要还有待查帧，返回值为 1。

- 原版同帧有不同地形相位时，以每行完整的 24 像素区段求交。只接受一次相邻切换，记录可行的分界行。范围颜色按原版 `0x51a97` 的 20 步序列检查。SDL 仍须整幅画面相位一致。
- 原版 `shape_blit_palette_lut_24x24 @0x4e016` 对跳过的目标像素查表。交替写入时，每对中的第一个像素保留底色。若查表引入水色，整帧须有共同的水色相位。第 28 关单格可能同时匹配数张表，保留原始编号，另求完整地形格共同支持的唯一解。
- 421 对话的头像须在两端分别匹配完整 80×80 资源。命令图标的普通和高亮帧分别记录。资源对应只说明像素差异的来源，默认选择、动画时序和原始整帧仍需独立验收。
- [界面图层](../../tools/fd2_field_overlays.py)逐像素核实人物状态、地形板与存档问题。只在证据完整的一端扣除对应图层，另一端仍须核对未遮挡的地图。退框要求整行完整且位置有序，角色切换共用一个分界行。焦点交接也要核对完整图块，保留所有未解释像素。
- 单查退框可运行 `& "$b/Release/fd2_field_play_result_test.exe" --choice-slide`，若确认已通过，只查拒绝与取消用 `--choice-slide-cancel`。检查退出询问的五个滑出位置、问题文字与阴影、按钮和答复残影。常规 `field_play_result` 已包含这三条路径。

```powershell
$run = "$runs/fd2-interactions"
$story = "$run/story-summary-01.json"
$prep = "$run/prepare-frames-01.json"
python -B tools/analyze_fd2_prepare_frames.py --runs $runs --story $story
$mapArgs = @('--image',$image,'--story',$story,'--prepare',$prep)
$priorMap = foreach ($i in 1..8) { '--prior'; "$run/maps-0$i" }
$repairs = @('--menu-repair',"$run/notice/menu-01.json","$run/notice/result-frames-01.json",
             '--menu-repair',"$run/notice-02/menu-02.json","$run/notice-02/result-frames-01.json")
python -B tools/analyze_fd2_field_frames.py @mapArgs @priorMap @repairs --summary-only
```

**检查第 25 关开箱时的菜单。** [实窗检查](../../tools/fd2_chest58_evidence.py)按待机前的行动菜单资源及坐标核对 421 询问、答复前和结果页。避开上方图标被角色盖住的最后六行和下方对白框。SDL 从确认可以答复的连续帧开始，至录像结束，每一帧都要能恢复整数倍率的 320×200 画面，行动菜单不得重新出现。

[默认命令检查](../../tools/verify_fd2_chest_commands.py)只取已有实窗的命令页和下移后的待机页。原版 `0x18d8c` 跳过栈检查与图标展开，在进入 `0x177fc` 前读取禁用表与首选项。用同一张表再进一次模拟下级取消。SDL 探针从原地移动执行到物品菜单，再取消返回。若只检查移动禁法例外与空栏，运行 `& "$b/Release/fd2_field_player_controller_test.exe" --command-opening`。

```powershell
cmake --build $b --config Release --target fd2_event_probe
python -B tools/verify_fd2_chest_commands.py --image $image --probe "$b/Release/fd2_event_probe.exe" `
    --pairs "$runs/fd2-stages-20-24/linked-chests" --source "$ref/stage-opcodes/stage25-58/fixture.sav"
```

[菜单复查工具](../../tools/verify_fd2_chest_menu.py)保留原版及旧版的逐帧结论，另查新版本的配对。先用[联动宝箱采集器](../../tests/platform/windows/fd2_linked_chests_window.py)串行采集本次失败的箱子，输出目录名沿用原版目录名，上层换为本轮目录。两份 `--game` 必须与各自的候选回执一致。以下示例对应本机两次修复。复查报告写入新路径，已存在时直接读原报告。结果页的水面和角色形态另行定位。

```powershell
$old = "$runs/fd2-stages-20-24/linked-chests"
$one = "$run/notice"
$two = "$run/notice-02"
$firstGame = 'build/fd2-supplement-notice-msvc/Release/fd2sdl.exe'
$secondGame = 'build/fd2-supplement-chest-close-msvc/Release/fd2sdl.exe'
python -B tools/verify_fd2_chest_menu.py --before $old --after $one --game $firstGame
python -B tools/verify_fd2_chest_menu.py --before $one --after $two --game $secondGame --failed "$one/menu-01.json"
python -B tools/analyze_fd2_field_frames.py --image $image --menu "$two/menu-02.json"
```

### FD2 空档 START 到首战首次保存

[实窗脚本](../../tests/platform/windows/fd2_opening_window.py)从没有 `FD2.SAV` 的目录启动。两端都允许用 ESC 跳过片头，只能从单项标题选择 START。按原始文本顺序识别 32 → 31 → 0 的 117 次等待，每次只发一次确认。首战聚焦 (7,14)，向左移至 (6,14) 空格，经菜单确认保存。确认前不应出现存档。首次写盘后核对 12 个活动单位、4 名队员、镜头、焦点和四个空槽标记。关闭后检查文件未再变化。

先按[原版身份](../formats/original-reference.md)准备本地 DOSBox-X 和版本化配置。以下假定已有 Windows Release 测试构建，开启了 `BUILD_TESTING`、`FD_BUILD_FD2`、`FD2SDL_TEST_ORIGINAL` 和 `FD2SDL_REQUIRE_GUI_TESTS`。按本机安装调整路径。已有匹配参照时直接核验，首次采集用空路径，保留失败回执。

```powershell
$b = 'build/fd2-supplement-msvc'
$driver = "$b/Release/fd2_field_play_input_driver.exe"
$game = "$b/Release/fd2sdl.exe"
$dosbox = 'build/test-artifacts/tools/dosbox-x-2026.10.01/bin/x64/Release SDL2/dosbox-x.exe'
$bootstrap = "$env:LOCALAPPDATA/DOSBox-X/dosbox-x-2026.10.01.conf"
$ref = 'build/test-artifacts/dosbox-reference/fd2/early-stages/empty-start-v3'
if (-not (Test-Path -LiteralPath $ref)) {
    & $driver run-job 900000 python -B tests/platform/windows/fd2_opening_window.py --driver $driver --dosbox $dosbox --bootstrap $bootstrap --output $ref
    if ($LASTEXITCODE) { throw 'DOSBox-X recording failed' }
}
python -B tools/fd2_opening_evidence.py --reference $ref
if ($LASTEXITCODE) { throw 'Invalid recording' }
cmake -S . -B $b "-DFD2SDL_OPENING_REFERENCE=$((Resolve-Path $ref).Path)"
cmake --build $b --config Release --target fd2sdl fd2_field_play_input_driver
ctest --test-dir $b -C Release -N -R '^fd2_empty_start_window$'
ctest --test-dir $b -C Release -j 1 -R '^fd2_empty_start_window$' --no-tests=error --output-on-failure -V
```

未设置 `FD2SDL_OPENING_REFERENCE` 时不注册此项。测试在 `build/test-artifacts/runs/fd2-opening/` 新建独立目录，控制台打印路径。将该次目录赋给 `$candidate`，可用下列命令重算，无需再启动窗口。

```powershell
python -B tools/fd2_opening_evidence.py --reference $ref --candidate $candidate --game $game
```

`report.json` 的 `collected` 只表示完成采集。复核时读取原始 BMP 和按键回执，剔除过渡期 WGC 诊断记录后须有标题、117 页、首个可操作画面和 7 次操作响应，共 126 个有序检查点。放大块不均匀时保留原帧，仍在同一等待点重采，不额外按键。每帧须无裁切、整数放大，复原后比较全部 320×200 像素。

`fd2_opening_evidence.py` 仍按原始整帧差异返回非零，实窗的 `comparison.json` 用 `ok` 保留这一结果。`fd2_empty_start_window` 再按原版资源逐页重建头像、箭头、角色和水色。每个差异页的名称、不同像素数都要与原始比较一致。只有重建后剩余差异为零且首存检查通过，`regression_passed` 才为真。此项需要 Pillow 和 NumPy。

`comparison.json` 记录首存分区、明文差异和画面差异。分别复算整档校验和。短地图资源之后的未写尾部、未用活动区、未写 meta 和空槽按 SDL 新容器的 `ff` 验证，未用名册按首次启动上下文的零值验证。原版来源不完整的字节保留实测值，详见[存档格式](../formats/data-formats.md)。对白之间的连续动作、时钟、随机数及声音仍须单独验收。

#### 独立核对首次构造

在装有 Unicorn 和 Pillow 的 Python 环境中，沿用上节的变量。用当前介质单独生成 [LE 镜像](../reverse-engineering/le-validation.md)，防止混用早期版本。若只改了判据，可给离线复核命令加 `--json`，把标准输出另存为新报告，保留首跑原件和返回码。

```powershell
$le = "build/test-artifacts/runs/opening-le-$(Get-Date -Format yyyyMMdd-HHmmss)"
python -B tools/rebuild_fd2_analysis.py --exe original_game/FD2.EXE --tools-dir $le --docs-dir "$le/docs"
python -B tools/validate_le_fixups.py --exe original_game/FD2.EXE
python -B tools/verify_fd2_opening_records.py --image "$le/fd2_le_relocated_relbase.bin" --reference $ref --candidate $candidate --game $game
```

[局部指令检查](../../tools/verify_fd2_opening_records.py)以 `a5` 和 `5a` 预填目标，运行 `0x112a5` 的四名玩家构造和 `0x10c50` 的八个敌人模板，核对写入偏移、值和未写字节。栈检查、内存函数、地图标记和图像缓存使用替身。另从首见 ID 顺序、开场移动脚本和隐藏事件校验实存的单位头。只在空档启动的首存中，原版未写字节可保留堆中原值，SDL 对应位置须为零。玩家部署后前 5 字节另核，其余 75 字节须来自本端名册。重读活动档后不再适用新建规则。

#### 首存双向互读

[双向互读脚本](../../tests/platform/windows/fd2_opening_reload.py)复核两端各自的开场采集和首存身份。分别走原版 → SDL → 原版、SDL → 原版 → SDL。每次启动新进程，从标题 CONTINUE 读回，将光标向左移一格，确认前检查旧档内容和修改时间，保存后比对全部 22,987 字节。仅允许光标、按当前 ID 重建的图像缓存编号和独立复算的校验和发生变化。每次有 10 个窗口检查点。此项只验读写与菜单响应，开场整帧差异仍由上一项报告。

```powershell
$reload = 'build/test-artifacts/dosbox-reference/fd2/early-stages/empty-start-reload-v1'
& $driver run-job 480000 python -B tests/platform/windows/fd2_opening_reload.py --game $game --driver $driver --dosbox $dosbox --bootstrap $bootstrap --reference $ref --candidate $candidate --recordings $reload --runs build/test-artifacts/runs/fd2-reload
if ($LASTEXITCODE) { throw 'First-save exchange failed' }
cmake -S . -B $b "-DFD2SDL_OPENING_CANDIDATE=$((Resolve-Path $candidate).Path)" "-DFD2SDL_RELOAD_REFERENCE=$((Resolve-Path $reload).Path)"
ctest --test-dir $b -C Release -N -L '^fd2-reference$'
ctest --test-dir $b -C Release -j 1 -R '^fd2_first_save_interop_window$' --no-tests=error --output-on-failure
```

首次执行为两个原版步骤分别取证。已有目录时只复用匹配的原件，任一输入摘要、原版配置、按键回执或帧不符都会报错。CTest 只重跑 SDL，`interop.json` 的每一步均注明是否回放。更换 SDL 候选后须提供该程序自己的开场采集目录。若新首存不同，需另存这份输入对应的原版记录。

#### Windows 交付程序两次保存

沿用[三份首战活动档](README.md#web-资源与存档回归)。第一次在 (6,14) 读档，左移保存到 (5,14)，完全退出进程。第二次直接从同一个 `FD2.SAV` 读回，再左移保存到 (4,14)。初始档只复制一次。两轮各有 10 个 WGC 检查点。原包和重建版各用独立输出目录，在仓库根目录传入实际的 `$game`、`$driver` 和三份存档路径。

```powershell
$out = "build/test-artifacts/runs/package-save-$([guid]::NewGuid().ToString('N'))"
& $driver run-job 240000 python -B tests/platform/windows/fd2_active_save.py --game $game --driver $driver --output $out --saves $seed $first $second
if ($LASTEXITCODE) { throw "检查交付程序存档回执 $out" }
Get-Content -LiteralPath "$out/active-save.json" -Raw -Encoding utf8
```

[交付程序检查](../../tests/platform/windows/fd2_active_save.py)使用默认配置。确认前校验源档内容与时间戳，进程退出后再次核对落盘文件。每次从存档明文独立检查角色缓存和坐标，同时核对整份密文摘要。

#### 开场整帧差异定位

[逐帧诊断](../../tools/analyze_fd2_opening_frames.py)用原版地图的完整地形格独立定位两端镜头。只有两端都得到同一个唯一位置，才按角色朝向、站姿、光标、地形面板和水色重建变化部分。对白另查头像和续页箭头。用重建结果与 SDL 整幅 320×200 帧再比一次。原版左移到空格时，另验 ID 4 的精灵是否恰好由两个站姿沿唯一行界拼成。若菜单遮住下半身，只能识别出同一头部的多个相位，报告保留全部可能编号。

```powershell
python -B tools/audit_fd2_water.py
python -B tools/analyze_fd2_opening_frames.py --reference $ref --candidate $candidate --game $game
```

`raw_pixels` 为原始不同像素数，`remaining_pixels` 为资源重建后仍有差异的像素数。两项都保留。即使第二项为零，也须另证两端的绘制顺序、触发时刻和持续时间。

#### 首次 END 与第 2 回合档

[首回合脚本](../../tests/platform/windows/fd2_end_turn_window.py)从同一份原版空档开局首存启动两端。用 CONTINUE 恢复，分别以 ESC 和 NO 取消 END，核对旧档内容与修改时间。第三次选择 END，连续 WGC 已在 YES 页就绪后只确认一次。按序检查敌军和玩家阶段标题、三位数 002 横幅、主角光标和左侧空格保存。横幅只接受原版 `FDOTHER[5]` 的 90 或 91 号图块加对应三位数字。

```powershell
$early = 'build/test-artifacts/dosbox-reference/fd2/early-stages'
$end = "$early/end-turn-001-v2"
if (-not (Test-Path -LiteralPath $end)) {
    & $driver run-job 480000 python -B tests/platform/windows/fd2_end_turn_window.py --reference $ref --recording $end --runs build/test-artifacts/runs/fd2-end-turn --driver $driver --game $game --dosbox $dosbox --bootstrap $bootstrap
    if ($LASTEXITCODE) { throw 'First END recording failed' }
}
cmake -S . -B $b "-DFD2SDL_FIRST_END_REFERENCE=$((Resolve-Path $end).Path)"
ctest --test-dir $b -C Release -N -L '^fd2-reference$'
ctest --test-dir $b -C Release -j 1 -R '^fd2_turn2_save_window$' --no-tests=error --output-on-failure
```

注册需同时指定 `FD2SDL_OPENING_REFERENCE` 和 `FD2SDL_FIRST_END_REFERENCE`。CTest 重读原版连续帧，另起 SDL 实窗。对照 7 个可见敌人的移动及整份存档，检查回合数和校验和，要求其他字节不变。SDL 日志另核 AI 处理次序与曲目请求。报告单列画面差异。此项的通过范围限于响应顺序和完整存档，声音与动画另验。

#### 连续 END 和增援

[连续回合脚本](../../tests/platform/windows/fd2_reinforcement_window.py)从上节的 `measured.SAV` 出发，用正常菜单结束第 2 至 6 回合。同一回合的各次等待共用一个 WGC 会话，核对帧到达与按键送达的先后。按原版字形、人物和箭头确认升级、成长增量、药草和 1,000 元掉落，以及片段 7 的退场对白。收到下一回合横幅并确认主角可操作后，找一格整块地形可见的相邻空格存档。检查增援顺序、名册、焦点、成长、资金、物品、未用区和手工槽。发生战败时核对两张结果图，等游戏自动回标题，确认旧档及修改时间不变。无法识别的提示停止采集，保留原始帧和已写出的存档。

片段 7 对应 `field_stage0_ally_side1_event @0x34738`。槽 12 退场时，原程序先把槽 13 的阵营字节（偏移 6）改成 1，再播放片段 7。逐次核对人物和文本偏移 (1,15)、(3,45)、(1,61)、(3,94)，并与前后档中的阵营变化配对。槽 13 的隐藏位与阵营分开检查。

```powershell
$turns = "$early/turns-002-007-v1"
if (-not (Test-Path -LiteralPath $turns)) {
    & $driver run-job 1080000 python -B tests/platform/windows/fd2_reinforcement_window.py --reference $ref --first-end $end --driver $driver --dosbox $dosbox --bootstrap $bootstrap --output $turns
    if ($LASTEXITCODE) { throw 'DOSBox-X turn recording failed' }
}
python -B tools/verify_fd2_reinforcements.py --first-end $end --recording $turns
if ($LASTEXITCODE) { throw 'Invalid DOSBox-X recording' }
$turnRun = "build/test-artifacts/runs/fd2-turns-$(Get-Date -Format yyyyMMdd-HHmmss)"
& $driver run-job 1080000 python -B tests/platform/windows/fd2_reinforcement_window.py --reference $ref --first-end $end --driver $driver --game $game --output $turnRun
if ($LASTEXITCODE) { throw 'SDL turn recording failed' }
python -B tools/verify_fd2_reinforcements.py --first-end $end --recording $turns --candidate $turnRun --game $game
```

[离线复核](../../tools/verify_fd2_reinforcements.py)重读按键与进程回执、原始 WGC、存档和资源，核验每个回合的输入来源。仅配对含义相同的检查点，另列单端出现的提示和后续回合。存档、帧、检查点或结果有差异时，双端复核打印详情并返回非零。该路线未固定随机数，暂不注册为 CTest。两端同档开局仍可能在反击和升级时分支，不能将较长一端的单端流程记为双端通过。

若 SDL 在后续回合中断，可单独复核中断前已保存并返回浏览的回合，再从最后一份已验证的菜单存档重启。以下 `$turnRun` 指中断目录。失败采集没有正常退出后的单帧摘要，复核会重读 BMP 与同期另存的无损 PNG，核对资源和完整连续帧索引。最后一次中断所在回合不纳入已完成部分。重启另记进程及输入档，不能据此推定原进程中的下一次随机结果。

```powershell
python -B tools/verify_fd2_reinforcements.py --first-end $end --recording $turns --candidate $turnRun --game $game --saved-prefix
$restart = "build/test-artifacts/runs/fd2-restart-$(Get-Date -Format yyyyMMdd-HHmmss)"
& $driver run-job 1080000 python -B tests/platform/windows/fd2_reinforcement_window.py --reference $ref --first-end $end --driver $driver --game $game --resume-sdl $turnRun --output $restart
if ($LASTEXITCODE) { throw 'SDL restart failed' }
python -B tools/verify_fd2_reinforcements.py --first-end $end --recording $turns --candidate $turnRun --game $game --saved-prefix --restart $restart
```

`--saved-prefix` 的返回码始终为非零。核对报告中的 `interrupted`、最后已保存回合及 `sdl_restart`。若没有生成完整报告，则复核本身也未通过。

#### 首战取消移动与待机

沿用首次 END 的 `$ref`、`$end`、`$driver`、`$game`、`$b`、`$dosbox`、`$bootstrap`。先验证启动、首存和第 2 回合档。原版取证目录必须是新路径。已有相同输入的有效目录时直接复用。

```powershell
$early = 'build/test-artifacts/dosbox-reference/fd2/early-stages'
$walk = "$early/wait-turn-002-v4"
if (-not (Test-Path -LiteralPath $walk)) {
    & $driver run-job 360000 python -B tests/platform/windows/fd2_reinforcement_window.py --reference $ref --first-end $end --walk --until 3 --driver $driver --dosbox $dosbox --bootstrap $bootstrap --output $walk
    if ($LASTEXITCODE) { throw 'DOSBox-X walk failed' }
}
cmake -S . -B $b "-DFD2SDL_WALK_REFERENCE=$walk" "-DFD2SDL_OPENING_REFERENCE=$ref" "-DFD2SDL_FIRST_END_REFERENCE=$end"
cmake --build $b --config Release --target fd2sdl fd2_field_play_input_driver
ctest --test-dir $b -C Release -N -R '^fd2_walk_cancel_window$'
ctest --test-dir $b -C Release -j 1 -R '^fd2_walk_cancel_window$' --no-tests=error --output-on-failure -V
```

[原版与 SDL 的移动判据](../../tools/fd2_wait_evidence.py)使用光标、整格地形的范围变色、主角精灵和角色状态板四边。主角从 (7,14) 向上试走两格。从指令页按 Esc 后，主角和焦点回到 (7,14)，镜头仍在 (0,11)。重走、待机、左移至空格，存档图标必须为禁用帧 41。按左键仍不能选中。直到下一回合手动确认保存，源档内容和修改时间都必须不变。新档须保留 (7,12) 且行动位清零。

CTest 核对资源响应、输入、顺序和第 3 回合整档。连续 WGC 中缩放块不完整的扫描仍留在原始序列，不能充当有效检查点。另取实跑输出目录作为 `$walkRun` 检查动态整帧。不同帧或存档差异会令下列命令返回非零，保留输出。

```powershell
python -B tools/verify_fd2_reinforcements.py --first-end $end --recording $walk --candidate $walkRun --game $game
```

#### 首战第 3 回合继续移动

先复核上节向北移动并待机的原版档。以这份共同的 `turn-003.SAV` 重启，向右选中主角，从 (7,12) 经过 (8,12) 到 (9,12)。用未被选中光标和状态板遮挡的相邻地形验证范围。待机后左移到空格选 END，检查增援对白、实际战果和下一回合的首次保存。重启后的随机数另计。

```powershell
$east = "$early/wait-turn-003-east-v1"
$eastRun = "build/test-artifacts/runs/fd2-east-$(Get-Date -Format yyyyMMdd-HHmmss)"
$sourceRoute = @('--first-end', $end, '--after-walk', $walk)
$drive = @('--reference', $ref, '--until', '4', '--driver', $driver)
if (-not (Test-Path -LiteralPath $east)) {
    & $driver run-job 420000 python -B tests/platform/windows/fd2_reinforcement_window.py @sourceRoute @drive --dosbox $dosbox --bootstrap $bootstrap --output $east
    if ($LASTEXITCODE) { throw 'DOSBox-X turn 3 walk stopped' }
}
python -B tools/verify_fd2_reinforcements.py @sourceRoute --recording $east
if ($LASTEXITCODE) { throw 'Invalid turn 3 walk' }
& $driver run-job 420000 python -B tests/platform/windows/fd2_reinforcement_window.py @sourceRoute @drive --game $game --output $eastRun
if ($LASTEXITCODE) { throw 'SDL turn 3 walk stopped' }
python -B tools/verify_fd2_reinforcements.py @sourceRoute --recording $east --candidate $eastRun --game $game
python -B tools/verify_fd2_opening_records.py @sourceRoute --image "$le/fd2_le_relocated_relbase.bin" --reference $east --candidate $eastRun --game $game
```

#### 首战第 4 回合续跑

用两次 `--resume-from` 按原顺序复核第 2、3 回合的实跑。每次从上一段的末档和报告摘要查起，只有已经手动存档且正常退出的原版回执才能作为下一段输入。遇到退场或战败时保留分支。未确认状态时停在当前检查点。

```powershell
$chain = @('--first-end', $end, '--resume-from', $walk, '--resume-from', $east)
$play = @('--reference', $ref, '--until', '5', '--driver', $driver)
$fourth = "$early/natural-turns-004-005-v2"
$fourthRun = "build/test-artifacts/runs/fd2-fourth-$(Get-Date -Format yyyyMMdd-HHmmss)"
if (-not (Test-Path -LiteralPath $fourth)) {
    & $driver run-job 660000 python -B tests/platform/windows/fd2_reinforcement_window.py @play @chain --dosbox $dosbox --bootstrap $bootstrap --output $fourth
    if ($LASTEXITCODE) { throw 'DOSBox-X turn 4 stopped' }
}
python -B tools/verify_fd2_reinforcements.py @chain --recording $fourth
if ($LASTEXITCODE) { throw 'Invalid turn 4 evidence' }
& $driver run-job 660000 python -B tests/platform/windows/fd2_reinforcement_window.py @play @chain --game $game --output $fourthRun
if ($LASTEXITCODE) { throw 'SDL turn 4 stopped' }
python -B tools/verify_fd2_reinforcements.py @chain --recording $fourth --candidate $fourthRun --game $game
python -B tools/verify_fd2_opening_records.py @chain --image "$le/fd2_le_relocated_relbase.bin" --reference $fourth --candidate $fourthRun --game $game
```

每次选择邻格手动保存前，优先核整格地形。若下方角色向上伸入六行，则要求原版完整站姿、地形与角色叠加后的全部 576 个像素均匹配，且只有一种角色身份。移入后在 24×42 范围按绘制顺序复核光标和下方角色。保存后反查光标格为空，遮挡者身份和位置与画面一致。边缘卷屏、特殊格和无法确认的图像均不送键。

若两端有不同单位退场，保存时可选的空格也可能不同。报告保留两端实际输入、光标、相机和全部差异。构造对照另用第 4 回合保存前的东移记录确认输入来源，以两种预填值重放组 4 的四个模板。该检查不豁免整档或画面差异。

#### 首战第 5 回合续跑

从上一段原版第 5 回合档直接 END。追加 `--resume-from` 时保留已有录制的顺序。两个程序各自从原版同一份档开始，不写回原目录。先读双端比较输出。仅在两端都已保存第 6 回合时继续核对组 5 的五份新增记录。

```powershell
$toSix = $chain + @('--resume-from', $fourth)
$playSix = @('--reference', $ref, '--until', '6', '--driver', $driver)
$fifth = "$early/natural-turns-005-006-v1"
$fifthRun = "build/test-artifacts/runs/fd2-fifth-$(Get-Date -Format yyyyMMdd-HHmmss)"
if (-not (Test-Path -LiteralPath $fifth)) {
    & $driver run-job 660000 python -B tests/platform/windows/fd2_reinforcement_window.py @playSix @toSix --dosbox $dosbox --bootstrap $bootstrap --output $fifth
    if ($LASTEXITCODE) { throw 'DOSBox-X turn 5 stopped' }
}
python -B tools/verify_fd2_reinforcements.py @toSix --recording $fifth
if ($LASTEXITCODE) { throw 'Invalid turn 5 evidence' }
& $driver run-job 660000 python -B tests/platform/windows/fd2_reinforcement_window.py @playSix @toSix --game $game --output $fifthRun
if ($LASTEXITCODE) { throw 'SDL turn 5 stopped' }
python -B tools/verify_fd2_reinforcements.py @toSix --recording $fifth --candidate $fifthRun --game $game
```

```powershell
python -B tools/verify_fd2_opening_records.py @toSix --image "$le/fd2_le_relocated_relbase.bin" --reference $fifth --candidate $fifthRun --game $game
```

#### 首战第 6 回合续跑

从第 6 回合原版档继续。按实际出现顺序识别组 6 增援、退场、奖励和 GAME OVER。到达第 7 回合时，另核新增四名友军。原版实跑的槽 23 从构造时 36 HP 变为 0，隐藏位从 0 变为 1。构造报告将这两个字段列在 `after_construction`，其他槽位不沿用该条件。

```powershell
$toSeven = $toSix + @('--resume-from', $fifth)
$playSeven = @('--reference', $ref, '--until', '7', '--driver', $driver)
$sixth = "$early/natural-turns-006-007-v1"
$sixthRun = "build/test-artifacts/runs/fd2-sixth-$(Get-Date -Format yyyyMMdd-HHmmss)"
if (-not (Test-Path -LiteralPath $sixth)) {
    & $driver run-job 660000 python -B tests/platform/windows/fd2_reinforcement_window.py @playSeven @toSeven --dosbox $dosbox --bootstrap $bootstrap --output $sixth
    if ($LASTEXITCODE) { throw 'DOSBox-X turn 6 stopped' }
}
python -B tools/verify_fd2_reinforcements.py @toSeven --recording $sixth
if ($LASTEXITCODE) { throw 'Invalid turn 6 evidence' }
& $driver run-job 660000 python -B tests/platform/windows/fd2_reinforcement_window.py @playSeven @toSeven --game $game --output $sixthRun
if ($LASTEXITCODE) { throw 'SDL turn 6 stopped' }
python -B tools/verify_fd2_reinforcements.py @toSeven --recording $sixth --candidate $sixthRun --game $game
if ((Test-Path "$sixth/turn-007.SAV") -and (Test-Path "$sixthRun/turn-007.SAV")) {
    python -B tools/verify_fd2_opening_records.py @toSeven --image "$le/fd2_le_relocated_relbase.bin" --reference $sixth --candidate $sixthRun --game $game
}
```

#### FD2 逐关事件检查点

每关核对入场、每个事件代码的所有可达分支、结束和交接。使用离触发点最近的合法存档，前关交接已覆盖下关入场时沿用同一份证据。先核对本地清单，缺原版回执再按上文的实窗规程取证。相关问题在同关收齐，统一修复后只复测未通过的点。已确认项目留到最终全量复测。

[逐关盘点工具](../../tools/audit_fd2_checkpoints.py)读取地图、调度、事件图及辅助入口。它区分关号相异的同号动作，分别列出选择、错误出口和未连接节点。对旧归档逐份核实清单、原档、资源、模拟器、配置、活动档及前次录像引用。`failures` 记无法解析或校验的归档，`recordings.*.issues` 另列原版失败和身份不全。目录名只供查找。工具退出成功只说明盘点完成。

以下示例用已启用 `FD2SDL_TEST_ORIGINAL` 的 Windows Release 构建目录。首次盘点时执行第一段。已保存清单时直接读取。第二段只适用于尚无该回执的情况，示例选第 25 关动作 61 的两种持钥状态。

```powershell
$b = "build/fd2-supplement-reward-msvc"
$cases = "build/test-artifacts/dosbox-reference/fd2/stage-opcodes"
$batch = "build/test-artifacts/runs/fd2-events-$(Get-Date -Format yyyyMMdd-HHmmss)"
New-Item -ItemType Directory -Path $batch -ErrorAction Stop | Out-Null
python -B tools/audit_fd2_checkpoints.py --references $cases | Set-Content -Encoding utf8 "$batch/inventory.json"
if ($LASTEXITCODE) { throw "请查看清单里的 failures" }
```

```powershell
cmake --build $b --config Release --target fd2_event_probe
if ($LASTEXITCODE) { throw "事件检查工具构建失败" }
python -B tools/verify_fd2_event_checkpoints.py --references $cases --probe "$b/Release/fd2_event_probe.exe" --case opcode61-no-key --case opcode61-with-key | Set-Content -Encoding utf8 "$batch/events.json"
if ($LASTEXITCODE) { throw "查看本批 failures、other_formats、notice_mismatch 和 differences" }
```

[检查脚本](../../tools/verify_fd2_event_checkpoints.py)接受多项 `--case` 或 `--stage`，同时给出时取交集。[检查程序](../../tests/fd2/event_probe.c)从正式读档入口进入事件回调。按原版末击前档的目标、HP、掉落代码和实窗确认信息设置内存前提。只在调度要求的时点推进回合。显示步骤按协议应答，记录对白片段、消息、奖励对象及其顺序。需要随机数时从试验种子 0 开始，记录实际调用次数，不推断原版等待后的随机数。原版和 SDL 的实窗、声音、移动、攻击、落盘以及实际分支条件仍须另核。

有后续存档时逐项比较活动单位、阵营、编号、HP、标志、AI、背包、名册人数、事件位和调度到期回合。回调返回和保存之间可能经过恢复、道具使用和战斗，所有跨时点差异均保留，发生差异以非零码退出。无后续档时只认可明确的保存禁用或胜利检查点，注明缺少同点状态。旧录像的失败记录保留原结论。

合并已有批次只读报告，不启动游戏。比如本机现有三批可直接读取 `inventory-03.json`。取得新证据再用下列命令追加报告路径，并把输出写入新目录。重复用例、错关号或错档会报错，复测同一例时仅选用最新回执并保留旧报告。

```powershell
$prior = "build/test-artifacts/runs/fd2-checkpoints"
$parts = 1..3 | ForEach-Object { "$prior/events-0$_.json" }
python -B tools/audit_fd2_checkpoints.py --references $cases --observations @parts | Set-Content -Encoding utf8 "$batch/combined.json"
if ($LASTEXITCODE) { throw "检查归档和批次输入" }
```

`observations.missing_bindings` 给出未核到的关号和代码，`issues` 给出每条差异的输入档、输出档和字段。`reports` 保留各次程序摘要和最早失败，`receipts` 用于查回对应报告。对过的动作总数不能当作分支覆盖率。

#### FD2 实窗事件归档复核

[归档复核工具](../../tools/verify_fd2_archived_events.py)同时读取原版参照和同一触发档的 SDL 实窗目录。只用报告中的程序摘要，不能把历史结果记在当前候选名下。先看已有汇总。以下命令在仓库根目录执行，不会启动游戏。

```powershell
$runs = 'build/test-artifacts/runs'
$prior = "$runs/fd2-stages-00-04"
$summary = Get-Content "$prior/native-combined.json" -Raw -Encoding utf8 | ConvertFrom-Json
$summary.summary
$summary.issues | ConvertTo-Json -Depth 6
```

缺失回执时，先按[独立核对首次构造](#独立核对首次构造)生成当前介质的重定位镜像并验证修正表。Python 需要 Pillow 和 Unicorn。下面演示如何补一组，以第 2 关为例。指定多个 `--stage` 或 `--case` 可同时检查多关。两种筛选同时出现时取交集。一次运行只接受一种归档格式。

```powershell
$cases = 'build/test-artifacts/dosbox-reference/fd2/stage-opcodes'
$image = "$le/fd2_le_relocated_relbase.bin"
$batch = "$runs/fd2-events-$(Get-Date -Format yyyyMMdd-HHmmss)"
New-Item -ItemType Directory -Path $batch -ErrorAction Stop | Out-Null
$audit = 'tools/verify_fd2_archived_events.py'
$base = @('--references', $cases, '--runs', $runs, '--image', $image)
python -B $audit @base --stage 2 | Set-Content -Encoding utf8 "$batch/events.json"
$code = $LASTEXITCODE
$record = Get-Content "$batch/events.json" -Raw -Encoding utf8 | ConvertFrom-Json
$record.failures
$record.summary
if ($code) { Write-Warning '还有未解释的存档差异、画面差异或证据缺口' }
```

- 默认读取含 `dialogue_pages` 的回执。旧格式另加 `--legacy`，核对独立的启动档和程序表。同一键入序列允许双方使用不同次数的 ESC 跳片头。从标题 UP、ENTER 起，每次按下、抬起、投递对象和响应顺序都必须能核对。对白页、资源消息及后续档分别检查。仅到达胜利首句时不推定结算完成。
- 候选不唯一时用 `--candidate 用例名=SDL目录`。本机动作 12 选 `opcode12-chapter4=$runs/fd2-chapter4-ai-range-replay-20261208/opcode12/sdl`，动作 84 选 `opcode84=$runs/fd2-opcode84-ai-range-replay-20261208`。工具仍核对启动档和程序身份。
- 存档先对齐回合与关号。仅对本次追加的单位，按实际追加顺序以两种初值执行原版 `0x10c50`。若归档明确记载受控 AI 改动，逐条核偏移、单位、组号和前后值。跨次存档只延续双方各自原样保留的未写字节。使用 `--save-gaps 上次报告.json` 只补查未能确认模板的档。不同回合的 HP、退场位、物品变化和同一回合的档案差异分开处理。
- 原始 WGC 帧必须完整且缩放可逆。重名覆盖、缺少原帧、非均匀缩放和单边额外检查点均计入缺口。`normalized_only` 是仍可检查归一化 PNG 的子集。整帧有一个像素不同也保留失败码。
- `--combine` 按顺序接收初次报告和各自的补查。它拒绝重复用例和不匹配的报告、存档摘要或原始差异。复核本机记录可用 `$parts = 1..5 | ForEach-Object { "$prior/native-0$_.json" }`，再执行 `python -B $audit --combine @parts`。旧报告中如有程序或介质身份不明，回到逐关清单查 `recordings.*.issues`。

#### FD2 第 2 至 4 关结算与入场

[结算夹具](../../tools/fd2_stage_settlement.py)从已核实的原版事件归档派生启动副本。只改敌方退场位、必要的空地光标和校验和，报告逐字节列出差异。玩家按 Z、ENTER，确认领队和相邻格移动范围后按 ESC 触发结算。两端分别检查原版资源、每页对白、酒店菜单及重新打开的槽位，再比较整个存档。

| 归档名 | 启动档 | 结算和交接 |
|---|---|---|
| `opcode9-hidden` | 第 2 关 `turn-002.SAV` | 槽 6 隐藏，保留 6 人。第 3 关空槽仍参与脚本 20 的移动 |
| `opcode9-visible` | 第 2 关 `turn-002.SAV` | 槽 6 在场，成员 2 加入。第 3 关 7 人出阵 |
| `opcode11-chapter4` | 第 3 关 `fixture.sav` | 第 4 关 7 人出阵，核对 50 个模板和 42 个活动槽 |
| `opcode17-chapter5` | 第 4 关 `fixture.sav` | 成员 10 加入，第 5 关 8 人出阵 |

以下为复现单段的命令。共用四槽、取消和边界已验证，此处从标题 LOAD 直接读槽 0 出阵。按上一节准备 `$cases`、`$image` 和新的 `$batch`，沿用实窗规程的 `$driver`、`$game`、`$dosbox`、`$bootstrap`。原版和 SDL 必须在本机串行运行。下例读取本机已有的酒店和入场记录。缺记录时按结算、出阵、重启的顺序补齐，失败原件保留，修复后只给失败段换新目录。

```powershell
$early = 'build/test-artifacts/dosbox-reference/fd2/early-stages'
$name = 'opcode9-visible'
$hotel = "$early/settle-$name-01"
$entry = "$early/entry-$name-02"
$record = "$early/restart-$name-01"
$window = 'tests/platform/windows/fd2_settlement_window.py'
$verify = 'tools/fd2_settlement_evidence.py'
$route = @('--source', "$cases/$name", '--archive-case', $name)
if ($record -ne $hotel) { $route += @('--hotel', $hotel, '--image', $image) }
if ($record -ne $hotel -and $record -ne $entry) { $route += @('--entry', $entry) }
$out = Join-Path $batch (Split-Path $record -Leaf)
if (-not (Test-Path -LiteralPath $record)) {
    & $driver run-job 320000 python -B $window --driver $driver @route --dosbox $dosbox --bootstrap $bootstrap --output $record
    if ($LASTEXITCODE) { throw '原版采集未完成，保留失败记录' }
}
python -B $verify @route --recording $record | Out-Null
if ($LASTEXITCODE) { throw '原版参照未通过检查' }
& $driver run-job 320000 python -B $window --driver $driver @route --game $game --output $out
if ($LASTEXITCODE) { throw 'SDL 采集未完成，保留失败记录' }
python -B $verify @route --recording $record --candidate $out --game $game | Set-Content -Encoding utf8 "$out/pair.json"
if ($LASTEXITCODE) { Write-Warning "查看 $out/pair.json 中的原始差异" }
```

取结算段时设置 `$record = $hotel`，取入场段时设置 `$record = $entry`。第 3 关的两种入场存放在后缀 `02`，第 4、5 关在 `01`。原版活动档作为双方共同的重启输入。第 5 关读档后左侧有人，改在上方空格保存，其他三例向左。逐字节核对光标坐标、图像缓存和其余未变数据。光标下缘被遮挡时，先用原版资源叠加下格角色再匹配，整帧差异仍保留。

三段结果齐全后用下列命令只读汇总。程序核对双方实窗报告、候选和模拟器摘要，逐段校验上一段输出与下一段共同输入。首回合活动档分别列出资源尾部、新单位未写范围、校验和及未解释差异，酒店和重启档保留整档比较。任一画面或字节有差异时退出码为 1，报告仍可查阅。

```powershell
$pairs = (Get-ChildItem -Path "$prior/*/pair.json").FullName
python -B tools/fd2_stage_settlement.py @pairs
```

#### FD2 第 5 至 9 关结算与入场

沿用[第 2 至 4 关的实窗命令](#fd2-第-2-至-4-关结算与入场)，用下表设置 `$name`。这批从第 5 关的两种胜利时点开始，分别验 8 份酒店档、8 份出阵档和 8 次重启。相同画面但上游输入不同的分支各有独立记录。只对缺证、失败或有新回归依据的段落启动实窗。

| `$name` | 原版输入 | 结算条件 |
|---|---|---|
| `opcode23-early-chapter6`、`opcode23-late-chapter6` | 各自的 `turn-007.SAV`、`turn-016.SAV` | 动作 23 已发生，槽 8 退场，槽 33 的两种身份和状态分别核对。追加成员 13 |
| `opcode25-gate-closed-chapter7` | `fixture.sav` | 事件字节 17 为 0，走片段 5 |
| `opcode26-25-linked-chapter7` | `turn-011.SAV` | 字节 17 为 1，槽 43 存活。走片段 4，成员 12 加入 |
| `opcode26-25-linked-chapter7-casualty` | 上一行同一份原版档 | 只在启动副本里额外令槽 43 退场并清零 HP，走片段 5 |
| `opcode29-chapter8` | `turn-009.SAV` | 片段 3、4，成员 5 加入 |
| `opcode30-31-linked-chapter9` | `turn-005.SAV` | 两次调度已结束。按组 4 补入对话角色，核对片段 4 |
| `opcode32-chapter10` | `fixture.sav` | 片段 4、5。成员 11、6 依次加入。另测槽 50 和 51 分别退场 |

下例替换上一节的路径和参数，随后从 `$out = Join-Path` 那行继续。已有记录可直接执行最后一行比较命令。首次在另一台机器运行时须按顺序补录所需的原版参照。第 9 关结算的 `01` 保留着第 25 页的失败原件，修正头像覆盖顺序后用了 `02`。入场与重启沿用各自的编号。

```powershell
$batch = 'build/test-artifacts/runs/fd2-stages-05-09'
$early = 'build/test-artifacts/dosbox-reference/fd2/early-stages'
$name = 'opcode32-chapter10'
$caseName = $name -replace '-casualty$', ''
$version = if ($name -eq 'opcode32-chapter10') { '02' } else { '01' }
$hotel = "$early/settle-$name-$version"
$entry = "$early/entry-$name-01"
$record = "$early/restart-$name-01"
$route = @('--source', "$cases/$caseName", '--archive-case', $name)
if ($record -ne $hotel) { $route += @('--hotel', $hotel, '--image', $image) }
if ($record -ne $hotel -and $record -ne $entry) { $route += @('--entry', $entry) }
```

第 9 关战败独立于酒店链。取上例相同的 `$name`，将 `$slot` 分别设为 50、51。保留敌方和另一名保护对象。从选中领队到战败第二画面用连续 WGC。等待标题重新出现后检查存档与输入相同。仅凭首张战败图不能判通过。

```powershell
$slot = 50
$record = "$early/defeat-slot$slot-01"
$route = @('--source', "$cases/$name", '--archive-case', $name, '--defeat-slot', $slot)
```

#### FD2 事件格与调度核对

使用前文的 [LE 镜像与事件输入](#fd2-逐关事件检查点)。以下命令重建证据，换机或丢失证据时按缺口选择。已有匹配证据只读报告。原版指令执行使用 Unicorn，图像检查使用 Pillow。不要修改源存档或将新结果写入旧目录。

```powershell
$b = 'build/fd2-supplement-reward-msvc'
$prior = 'build/test-artifacts/runs/fd2-stages-00-04'
$batch = 'build/test-artifacts/runs/fd2-stages-05-09'
$cases = 'build/test-artifacts/dosbox-reference/fd2/stage-opcodes'
cmake --build $b --config Release --target fd2_event_probe fd2_strike_probe --parallel 4
if ($LASTEXITCODE) { throw '检查程序构建失败' }
$probe = "$b/Release/fd2_event_probe.exe"
$queries = @('--probe', $probe, '--image', $image)
python -B tools/verify_fd2_event_cells.py @queries
python -B tools/verify_fd2_event_schedule.py @queries --references $cases
python -B tools/verify_fd2_event_chests.py @queries --references $cases
$hotels = @("$batch/settle-opcode23-early-chapter6-01/pair.json", "$batch/settle-opcode23-late-chapter6-01/pair.json")
$gates = "$batch/gates-02.json"
if (-not (Test-Path -LiteralPath $gates)) {
    $raw = python -B tools/verify_fd2_event_gates.py @queries --references $cases --hotel-pair @hotels
    if ($LASTEXITCODE) { throw '新队员、触发方或增援不符' }
    $raw | Set-Content $gates -Encoding utf8
}
$pairs = (Get-ChildItem "$batch/*-opcode*/pair.json").FullName
python -B tools/fd2_stage_settlement.py --gates $gates @pairs
foreach ($stage in 8,9,12) {
    python -B tools/verify_fd2_event_hp.py --stage $stage --references $cases --image $image --pairs "$prior/native-02.json" --probe "$b/Release/fd2_strike_probe.exe"
    if ($LASTEXITCODE) { throw "第 $stage 关 HP 对照失败" }
}
```

- [事件格](../../tools/verify_fd2_event_cells.py)比较沿途和停留两种查询，未命中时保留之前的待处理值。特殊格编号从 0 起，普通查询从 1 起。[回合表](../../tools/verify_fd2_event_schedule.py)按关卡、回合、阶段、槽号核对派发顺序。只记录回调入口，另用第 26 关原版第 3 回合档在内存中设为第 255 回合，单测动作 65 和重复调用。后面的空槽不调用。
- [五箱联动](../../tools/verify_fd2_event_chests.py)从有介质回执的第 25 关原版输入档开始，分别检查领取五种物品和满包拒绝。核对提示、等待、物品、完成位和整张地图。选择之前的取消与读档后重踏由 [field_chest](../../tests/fd2/field_chest_test.c) 覆盖。仍须区分原版实窗、局部指令和 SDL 自动化。
- [新成员和增援](../../tools/verify_fd2_event_gates.py)独立验证第 5 关新建记录、第 6 关敌方经过和第 7 关中途读档后四次增援。按模板和对应组核实构造未写字节。只对第一件装备为 FF 的模板另核对记录偏移 13，保留原始差异。
- [HP 对照](../../tools/verify_fd2_event_hp.py)从两端首次分歧取属性和地形，穷举局部运算的 65,536 个种子。命中组合只能说明数值有依据，无法从最终 HP 确定当场种子、攻击者与出手次数。

#### FD2 第 10 至 14 关结算与入场

沿用[单段实窗命令](#fd2-第-2-至-4-关结算与入场)。先使用第 9 关交接时留存的原版第 10 关活动档。第 11、12 关分别从已触发动作 37、7 的回合档开始。后续的 `$source` 指向上一段入场的配对目录，工具从 `pair.json` 验证两端结果，实际载入原版存档。新出阵跳过未用槽，读活动档时按全部槽重建图像缓存。两次都检查实际写入顺序。

| `$name` | `$source` 相对位置 | 检查点 |
|---|---|---|
| `stage10-entry` | 上一批 `entry-opcode32-chapter10-01` | 胜利后成员 14 入队，进入第 11 关 |
| `opcode37-chapter12` | 原版事件归档同名目录 | 第 7 回合，槽 14 存活时成员 17 入队，另测其退场 |
| `opcode7-chapter13` | 原版事件归档同名目录 | 第 10 回合，胜利后成员 3 入队。另测两组保护对象分别及同时退场 |
| `stage13-entry`、`stage13-entry-absent` | 本批 `entry-opcode7-chapter13-01` | 后者只在测试副本中移除成员 12，压紧名册和出阵记录，空出末席。分别走第 14 关片段 0–2、3–5 |
| `stage14-entry`、`stage14-entry-absent` | 本批 `entry-stage13-entry-01`、`entry-stage13-entry-absent-01` | 逐条对应上一行。分别走片段 12、13，追加成员 15，再进第 15 关。另测槽 64 退场 |

下例选缺席分支的重启。按表替换 `$name` 和 `$source`，先设置 `$record` 为酒店，再改为入场，最后才使用重启路径。只对缺证段从单段命令的 `$out = Join-Path` 那行继续。已有原版记录通过复核时跳过原版采集。若本机编号不同，按回执里的目录和摘要选择对应文件。

第 15 关有 16 个出阵位。16 人路线直接出阵。17 人路线的第一个原版记录停在选人页，保留 `entry-stage14-entry-01`，入场取 `02`。主角固定，按原顺序逐次确认 15 位同伴。每次用 FDOTHER 的人数、光标和 FDICON 的整组选位图核实剩余名额。选满再确认提示 658，保留第 17 人在名册中的记录。该路线只验证这一种选择顺序。

```powershell
$batch = 'build/test-artifacts/runs/fd2-stages-10-14'
$early = 'build/test-artifacts/dosbox-reference/fd2/early-stages'
$name = 'stage14-entry-absent'
$source = "$batch/entry-stage13-entry-absent-01"
$hotel = "$early/settle-$name-01"
$version = if ($name -eq 'stage14-entry') { '02' } else { '01' }
$entry = "$early/entry-$name-$version"
$record = "$early/restart-$name-01"
$route = @('--source', $source, '--archive-case', $name)
if ($record -ne $hotel) { $route += @('--hotel', $hotel, '--image', $image) }
if ($record -ne $hotel -and $record -ne $entry) { $route += @('--entry', $entry) }
```

战败由结算输入单独派生，保留敌军。第 11 关用 `14`，第 12 关用 `15`（槽 15–26）、`59`、`15+59`，第 14 关用在队路线的 `64`。两组同时退场时，先对一页片段 10，再对两页片段 2。之后核对战败、结束画面、回到标题及完整存档未变。

```powershell
$name = 'opcode7-chapter13'
$source = "$cases/$name"
$slot = '15+59'
$record = "$early/defeat-slot$slot-01"
$route = @('--source', $source, '--archive-case', $name, '--defeat-slot', $slot)
```

集中汇总时先核对本批 7 条交接链和 5 个战败分支。若某段有多次尝试，只选有效版本。每段复核原始文件、程序、进程退出和交接摘要。整帧或整档有差异时，命令输出分类并以 1 退出。不能据此跳过原始差异。

```powershell
$pairs = (Get-ChildItem -Path "$batch/*/pair.json" | Where-Object { $_.Directory.Name -notlike 'defeat-*' }).FullName
$losses = (Get-ChildItem -Path "$batch/defeat-*/pair.json").FullName
if ($pairs.Count -ne 21 -or $losses.Count -ne 5) { throw '检查缺段或重复记录' }
python -B tools/fd2_stage_settlement.py @pairs --defeats @losses
```

#### FD2 敌军开箱与奖励背包分支

[敌军开箱](../../tools/verify_fd2_ai_chests.py)用原版第 10 关活动档的内存副本把指定敌军放在目标格或保留起点。两端限制移动，原版保留找箱、背包、掉落、完成位、发声参数、换格与行为改写指令。SDL 通过实际自动行动入口检查。另用 `field_chest` 补玩家先开和敌军先开。工具核对触发点，实际波形另验。

[奖励分支](../../tools/verify_fd2_event_gates.py)仅改内存副本。动作 8 分别用另一名队员、满包主角触发。动作 39 从击倒槽 74 后的回调边界开始，背包填满后分别拒绝、取消、退出选槽、替换第一个物品。指令对照保留 `0x3771c` 的物品搬移，原版和 SDL 对齐提示顺序、背包和父事件继续点。使用[事件格核对](#fd2-事件格与调度核对)的镜像、原版事件目录和 Python 环境，按需运行缺失项。

```powershell
$b = 'build/fd2-supplement-chest-msvc'
$prior = 'build/test-artifacts/runs/fd2-stages-05-09'
cmake --build $b --config Release --target fd2_event_probe fd2_field_chest_test --parallel 4
if ($LASTEXITCODE) { throw '检查程序构建失败' }
$queries = @('--probe', "$b/Release/fd2_event_probe.exe", '--image', $image)
& "$b/Release/fd2_field_chest_test.exe" --competing
python -B tools/verify_fd2_ai_chests.py @queries --entry "$prior/entry-opcode32-chapter10-01"
python -B tools/verify_fd2_event_gates.py @queries --references $cases --item89
python -B tools/verify_fd2_event_gates.py @queries --references $cases --item211
```

#### FD2 第 15 关成员 18 的条件

[入队条件对照](../../tools/verify_fd2_recruitment.py)读取 17 人路线的原版出阵档。用槽 66–73 隐藏 4／5 人、第 18／19 回合和领队最大 HP 319／320 组成 8 例，当前 HP 固定为 318。原版执行 `0x23a0a` 的隐藏检查与条件跳转，记录调用顺序。SDL 从第一个条件起执行胜利图的正式条件和名册节点。两端比较同步、对白、移动、入队和下一关。演出、实际落盘与重启另验。

```powershell
$source = 'build/test-artifacts/runs/fd2-stages-10-14/entry-stage14-entry-02'
python -B tools/verify_fd2_recruitment.py --probe "$b/Release/fd2_event_probe.exe" --image $image --entry $source
```

#### FD2 第 15 至 19 关结算与入场

沿用前述实窗命令，先核验来源和原版程序，再串行采集。表中的 `entry-...` 指含 `pair.json` 的双端交接目录。后续两端都读回其中核过哈希的原版文件。每一条路线按结算、从酒店档入场、从活动档重启的顺序执行。战败从同一关卡输入独立派生。

| 路线 | 输入 | 胜利与战败条件 |
|---|---|---|
| `stage15-recruit`、`stage15-losses` | 上批 `entry-stage14-entry-02` | 首回合，槽 66–73 分别隐藏 4 人、5 人。战败用第一条路线的槽 65 |
| `stage16-present`、`stage16-absent` | 分别接 `entry-stage15-recruit-01`、`entry-stage15-losses-01` | 两条都在第 5 回合增援前胜利。缺席路线另测槽 52 退场和片段 2 |
| `stage17-entry` | `entry-stage16-present-01` | 单独隐藏敌方槽 52，保留其余敌人。另测槽 16、17 分别退场 |
| `stage18-entry` | `entry-stage17-entry-02`，另给 `--reinforcement` | 保留 21 人队伍。从动作 46 的第 7 回合实测档取槽 64 和第 22 条名册记录，均为成员 27。设为第 7 回合，分别验胜利与槽 64 退场 |
| `stage19-early`、`stage19-late` | `entry-stage18-entry-02` | 仅隐藏槽 36–51 和 61–82，分别在第 15、16 回合结算。第一条另测槽 52 退场和槽 53–60 全退场。参数 `53` 代表整个保护组 |

第 16 关按名册确认成员 18，缺席时入场多出一名友军。选阵按原顺序挑选 15 名同伴，给末尾必须出阵的同伴留出名额。逐页核对剩余名额、光标、彩色与灰色头像，再核对片段 658、确认后的完整名册及未用尾。第 19 关在重启后先经过主角，再向右一格打开存档菜单，两步分别核验。工具始终比较光标所在的完整格和下格角色叠入的部分，左下角的地形面板可能遮住格外的角色脚部。

以下以第 18 关为例。先按 [第 10 至 14 关步骤](#fd2-第-10-至-14-关结算与入场)准备 `$image`、`$cases`、`$early`、窗口驱动和原版程序。按本批候选目录设置 `$game`。首次运行原版与 SDL 分别写新目录，已有原版记录先复核，无需重新采集。以下参数供窗口采集和离线核验共用。

```powershell
$batch = 'build/test-artifacts/runs/fd2-stages-15-19'
$b = 'build/fd2-supplement-stage16-msvc'
$game = "$b/Release/fd2sdl.exe"
$name = 'stage18-entry'
$source = "$batch/entry-stage17-entry-02"
$route = @('--source', $source, '--archive-case', $name, '--reinforcement', "$cases/opcode46-chapter19")
$hotel = "$early/settle-$name-01"
$entry = "$early/entry-$name-02"
$deploy = $route + @('--hotel', $hotel, '--image', $image)
$reload = $deploy + @('--entry', $entry)
$defeat = $route + @('--defeat-slot', '64')
```

`$route`、`$deploy`、`$reload`、`$defeat` 分别用于胜利、入场、重启、战败。其他关卡去掉 `--reinforcement` 及其参数，按表替换来源。每次实窗由 `run-job` 管理。若进程提前退出或检查点不成立，保留当前目录并停止该例。仅在原版记录失效时为原版另建目录。

**第 16 关奖励。** 从成员 18 在队的原版入场档复制主角记录。对照 `0x190ac` 在 (23,17) 的提示、背包、事件位、箱内物品和地图格。直接领取后再触发一次，另测拒绝、取消、满包拒换、取消选槽和换物。动作 41 用原事件档的槽 16 退场条件，分别检查物品 213 的四种满包回应及父事件对白 3、4。显示、输入、声音与等待用替身，实机音画另验。

```powershell
cmake --build $b --config Release --target fd2_event_probe fd2_field_chest_test fd2_scene_handoff_test
if ($LASTEXITCODE) { throw '检查程序构建失败' }
ctest --test-dir $b -C Release -N -R '^(field_chest|scene_handoff)$'
ctest --test-dir $b -C Release -R '^(field_chest|scene_handoff)$' --no-tests=error --output-on-failure
$queries = @('--probe', "$b/Release/fd2_event_probe.exe", '--image', $image)
python -B tools/verify_fd2_event_gates.py @queries --book-pair "$batch/entry-stage15-recruit-01/pair.json"
python -B tools/verify_fd2_event_gates.py @queries --references $cases --item213
```

汇总默认只接受同一候选。本批修复了第 16 关早胜退出，使用 `--candidates` 逐一核对保留的程序，按哈希列出每段证据。同一条结算、入场和重启链仍须使用同一候选。历史结果不能用于新候选的全量签核。整帧或整档不同返回 1，保留逐项差异。

```powershell
$previousGame = 'build/fd2-supplement-chest-msvc/Release/fd2sdl.exe'
$pairs = (Get-ChildItem -Path "$batch/*/pair.json" | Where-Object { $_.Directory.Name -notlike 'defeat-*' }).FullName
$losses = (Get-ChildItem -Path "$batch/defeat-*/pair.json").FullName
if ($pairs.Count -ne 24 -or $losses.Count -ne 7) { throw '检查缺段或重复记录' }
python -B tools/fd2_stage_settlement.py @pairs --defeats @losses --candidates $previousGame $game --selection-phases
```

选人页的 `pixels` 统计逐像素比较的全部差异，`outside` 统计两张原资源模板在同一位置的索引相同、实测颜色却不同的像素。为 0 只说明变化范围与两相位的图案相符，不能据此认定动画速度或整帧一致。

#### FD2 第 20 和 23 关的中间增援

首尾两批沿用实窗回执。第 20 关从 `opcode48-chapter21/turn-004.SAV` 接续第 4、6 回合，第 23 关从 `opcode54-turn2-chapter24/turn-003.SAV` 接续第 4、7 回合。核对本地原版记录、存档和调度表，只有两次增援之间没有其他回调时才跳到下一次触发。每次追加都以上一次的结果为起点。这里不执行中间战斗。

原版 `0x10c50` 对每个模板用两种初值构造。按 `0x145cd` 计算避让，按 `0x10010`、`0x11019` 的身份顺序检查图像编号。保留未写字段清单。SDL 走正式回调，核对原有单位的阵营、编号、标志、行为、HP 和背包，以及新增数量、顺序、落点、图像编号和构造写入的字段。另检查镜头横坐标、等待参数及没有重复对白。纵坐标和真实动画未在此计入。

```powershell
python -B tools/verify_fd2_event_gates.py @queries --references $cases --waves
```

#### FD2 第 20 关的物品计数

复用动作 47 的原版 75 槽输入。只在内存中替换前 17 个槽的背包。在 `0x240fa` 跳过布阵和文本显示，从对白 5 后执行至对白 6 或 7。核对计数、逐槽移除和获得物品 100 后的 1,200 个背包字节。SDL 运行同一段正式判定和写入节点。检查无物品、5、6、7 次匹配、同一物品在同一人或不同人身上、越过槽 15 和领队满包。后续演出及出阵另验。

```powershell
python -B tools/verify_fd2_event_gates.py @queries --references $cases --items20
```

**从第 19 关两条路线派生第 20 关的结算输入。** 两份入场档的主角都已持有 100。直接查看结算后是否有 100 会把原有物品误当作新奖励。工具在活动表和名册的副本中用 209 替换主角原有的 100，将其余材料放入同伴的空格。槽 3 和 16 都是编号 24，避开这两处，防止名册同步时覆盖材料。背包不一致、缺空格或另有材料时拒绝构造。

| 结算路线 | 上一批的配对目录 | 预期结果 |
|---|---|---|
| `stage20-five` | `entry-stage19-late-01` | 槽 0、1、2、4、5 各一件，走片段 5、6，保留全部材料 |
| `stage20-six` | `entry-stage19-early-01` | 另给槽 6 放入 214，走片段 5、7、8、9、10。材料全部消耗，主角得到 100 |

先核对两份原版档和第 20 关入场回执。下列检查仅覆盖片段 5 后的物品判定与背包写入，为每条路线保留派生存档的摘要。正式结算用上一节的实窗驱动，按表替换 `--archive-case` 和 `--source`。两条战败在早胜档另给 `--defeat-slot 16` 或 `--defeat-slot 17`，保留原背包。对白、下关酒店和存档须以实窗回执另行核对。

```powershell
$prior = 'build/test-artifacts/runs/fd2-stages-15-19'
$late = "$prior/entry-stage19-late-01"
$earlyEntry = "$prior/entry-stage19-early-01"
python -B tools/verify_fd2_event_gates.py @queries --materials-pairs $late $earlyEntry
```

第 21 关动作 51 从第 8 回合 79 个活动槽的事件档派生，击倒槽 16，检查物品 101 的四种满包回应。原版 `0x355f0` 和 SDL 都须接回父事件对白 3。

```powershell
python -B tools/verify_fd2_event_gates.py @queries --references $cases --item101
```

#### FD2 公共事件的分支汇总

`common.item.collection` 有独立入口，没有关卡绑定。用打开 `FD2SDL_TEST_FLOW_TRACE` 的 `fd2_event_probe` 从该入口运行上节的 8 例。按顺序核对 `count` 的两个出口。原版指令只提供物品判定、对白编号和背包结果，SDL 公共事件不播放这段对白。

先按[逐关胜负判定指令对照](#逐关胜负判定指令对照)保存 `--trace-exits` 的 JSON 到 `$results`，并保留[动作出口](../../tools/audit_fd2_action_exits.py)所需的归档。例中 `$runs` 是测试批次根目录，`$ref` 是原版参照的 `fd2` 目录。用 PowerShell 7 在新目录同时保留背包对照和标准错误里的流程日志。

```powershell
$cases = Join-Path $ref 'stage-opcodes'
$eventExe = Join-Path $b 'Release/fd2_event_probe.exe'
$commonOut = Join-Path $runs 'common-branches-01'
New-Item -ItemType Directory -Path $commonOut -ErrorAction Stop | Out-Null
python -B tools/verify_fd2_event_gates.py --probe $eventExe --image $image --references $cases --collection20 `
    > "$commonOut/collection-01.json" 2> "$commonOut/events-01.log"
if ($LASTEXITCODE) { throw '公共事件对照失败' }
python -B tools/audit_fd2_common_exits.py --runs $runs --reference $ref --results $results `
    --collection "$commonOut/collection-01.json" --collection-log "$commonOut/events-01.log" `
    --probe $eventExe --image $image > "$commonOut/coverage-01.json"
if ($LASTEXITCODE) { throw '公共事件出口不全或与记录不符' }
```

[汇总脚本](../../tools/audit_fd2_common_exits.py)检查原版档、镜像、探针和流程定义的摘要，按图、节点、出口合并。共用一个动作的各关仍各保留一条依据。报告分列有证据的动作、胜负判断、独立兑换和前置条件排除项，不替代实窗及逐关验收。

#### FD2 结算对白翻页和第 20 关演出

[翻页用时](../../tools/audit_fd2_story_timing.py)只读本次结算配对和已归档的 `fd2-stages-*/settle-*/pair.json`。每个原版回执必须唯一，三次采集使用相同触发状态。工具按关号、片段、断点、说话人和已核文字对应每一页，逐次核对后台送键和释放。将 `$pairs` 设为本次要查的结算配对路径数组，`$runs` 为批次根目录，`$game` 为本次 SDL 程序。

```powershell
python -B tools/audit_fd2_story_timing.py --candidate $game --archive $runs @pairs
python -B tools/verify_fd2_scene_waits.py --image $image
```

- 从上一页之后的 Enter 按下算到下一页识别成功，含松键、采集、重试和图像检查。跳过第一张之前没有相邻对白的区间。按 WGC 重试编号单列，不能把重试误算成新页。用时差超过 500 毫秒只用于挑出需要细查的页，不作通过阈值。历史 SDL 用时仅供定位。
- [演出命令](../../tools/verify_fd2_scene_waits.py)运行本机原版 `sub_24336` 至共用尾部 `0x22bb7`。用缓冲区编号代替地址，写入显存的复制对应 `cin_copy` 和 `cin_present`。按实际跳转顺序同第 20 关结算片段 9 和 10 之间的节点逐项比较。只记录外部调用和参数，实际的等待时长、像素和设备输出另验。

#### FD2 对白连续采样与长距离移镜

只补需要定位的翻页。页号是目标页 `story-NN` 的十进制编号，按递增顺序给出。第 0 页由结算触发，不能作翻页终点。沿用结算窗口的 `$driver`、`$dosbox`、`$bootstrap`、`$game`、`$runs` 和原版参照根目录 `$ref`。两端输入档和剧情条件须相同，需增援的路线在 `$route` 里补同一份 `--reinforcement`。下例复现第 28 关的 19 处翻页。已有完整参照时直接复用。出现过失败时保留现场，补采另选空目录。

```powershell
$window = 'tests/platform/windows/fd2_settlement_window.py'
$source = "$runs/fd2-stages-25-29/entry-stage27-six-01"
$route = @('--source',$source,'--archive-case','stage28-six','--time-pages',
    7,8,11,12,13,14,16,18,20,22,24,25,26,27,28,30,31,40,41)
$batch = "$runs/fd2-clock-$(Get-Date -Format yyyyMMdd-HHmmss)"
New-Item -ItemType Directory -Path $batch -ErrorAction Stop | Out-Null
$left = "$ref/story-timing/stage28-six-1"
$right = "$batch/stage28-six-1"
if (-not (Test-Path $left)) {
    & $driver run-job 370000 python -B $window --driver $driver --output $left --dosbox $dosbox --bootstrap $bootstrap @route
    if ($LASTEXITCODE) { throw '原版翻页采集失败' }
}
& $driver run-job 370000 python -B $window --driver $driver --output $right --game $game @route
if ($LASTEXITCODE) { throw 'SDL 翻页采集失败' }
python -B tools/verify_fd2_story_clock.py --driver $driver --dosbox $dosbox --game $game --original $left --sdl $right @route > "$batch/clock.json"
if ($LASTEXITCODE) { throw '翻页证据不完整' }
python -B tools/analyze_fd2_story_motion.py --source $source --clock "$batch/clock.json" --original $left --sdl $right
if ($LASTEXITCODE) { throw '移镜定位失败' }
```

[结算窗口](../../tests/platform/windows/fd2_settlement_window.py)在每段开始前开启连续 WGC，确认当前页后才投递 Enter。相邻目标相差至多 3 页时连续采样，每段最多 12 页，核完最后一处就关闭。全程不得写档。[时钟复核](../../tools/verify_fd2_story_clock.py)检查进程、输入、原始帧和中间各页，将按下时刻至首张完整正确页面到达的时间与前一张明确不符的时间并列。缩放块不完整的帧保留，不能拿来缩小区间。两个观测区间相交时无法据此判定先后。到达时间包含采样开销，不能推断物理显示时间。

[移镜定位](../../tools/analyze_fd2_story_motion.py)另核回执和原始图像摘要。用至少两个完整地块的唯一交集识别镜头，用本页的整张头像识别人物。记录最后一次抵达终点的样本和头像出现后的用时。起点不明或未见移动时不报移镜时间，上一页已显示同一头像时不报头像出现时间。两个可识别样本之间可能漏掉中间画面。

以下用同一套原版镜像和 Unicorn 环境对照第 28 关三段移镜。先在仓库根目录设置启用了原版测试的 MSVC 构建目录 `$b` 和[已校验镜像](#随机数和升级指令对照) `$image`。原版从 `dialog_box_open @0x165ac` 执行到 `0x165e8`，包含 `field_focus_move_to @0x12cea`。记录重绘、清键和 BIOS 等待，替代这些外部调用及栈检查，不执行标记动画。

```powershell
cmake --build $b --config Release --target fd2_scene_handoff_test
if ($LASTEXITCODE) { throw '移镜测试构建失败' }
& "$b/Release/fd2_scene_handoff_test.exe" --dialog-focus > "$batch/focus.txt"
if ($LASTEXITCODE) { throw 'SDL 移镜探针失败' }
python -B tools/verify_fd2_scene_waits.py --image $image --focus-probe "$batch/focus.txt"
if ($LASTEXITCODE) { throw '原指令与 SDL 的移镜序列不同' }
```

用 `--shake` 核对第 28 关对白片段 14 至 15 的震屏和闪光。原版从 `0x25633` 运行到 `0x256d7`。保留 `sub_24B4D`、`sub_361B0` 的循环，检查每次拷贝的宽高、跨距、奇偶行，以及调色和等待的参数。写显存、渲染、调色和延时由记录函数代替。

第 20 关的两条六件路线都在翻到 `story-28` 时播放动画 0。采集改用相应的 `$source` 和 `--archive-case stage20-six` 或 `stage20-six-unique`，目标只给 `--time-pages 28`。下面用对应的 `$left`、`$right`、`$batch/clock.json` 复核。动画指令证据可以共用。

```powershell
python -B tools/verify_fd2_scene_waits.py --image $image --shake
if ($LASTEXITCODE) { throw '震屏和闪光顺序不同' }
cmake --build $b --config Release --target fd2_scene_cinematic_test
if ($LASTEXITCODE) { throw '动画测试构建失败' }
python -B tools/verify_fd2_scene_waits.py --image $image --ani0-probe "$b/Release/fd2_scene_cinematic_test.exe" > "$batch/ani0.json"
if ($LASTEXITCODE) { throw '动画帧数据不同' }
python -B tools/analyze_fd2_story_motion.py --source $source --clock "$batch/clock.json" --original $left --sdl $right --ani0 "$batch/ani0.json"
if ($LASTEXITCODE) { throw '动画采样定位失败' }
```

原版从 `animation_play @0x20421` 运行到共用尾部 `0x19518`，从真实 `ANI.DAT` 提供文件内容。用替身管理文件和缓冲区、记录等待和清键。运行原指令解码每一帧，和 [SDL 解码探针](../../tests/fd2/scene_cinematic_test.c)通过管道逐帧对照 64,000 个像素索引和 768 个调色板分量。两端 WGC 用 320×200 全图摘要反查帧号。重复画面保留可能的范围，只有唯一命中的帧才用来比较首次采样的时差。未采到的中间帧不推定为显示过或漏播。

#### FD2 第 26 关的连续闪光

物品 100 在前 16 个活动槽的持有范围内时，走第 27 关线路。用 `--archive-case stage26-six` 及相应入场档复现。对白片段 11 之后的第一次闪光在翻到 `story-35` 时出现。后五次在片段 12 结束后。连续计时只覆盖第一次，整条结算及转场另按实窗回放检查。

```powershell
cmake --build $b --config Release --target fd2_scene_flash_test
if ($LASTEXITCODE) { throw '闪光测试构建失败' }
ctest --test-dir $b -C Release -N -R '^scene_flash$'
ctest --test-dir $b -C Release --no-tests=error --output-on-failure -R '^scene_flash$'
if ($LASTEXITCODE) { throw '第 26 关已编译流程不符' }
python -B tools/verify_fd2_scene_waits.py --image $image --flashes
if ($LASTEXITCODE) { throw '第 26 关原指令与事件图不符' }
```

[原指令复核](../../tools/verify_fd2_scene_waits.py)从 `0x25240` 到 `0x252dd`，执行六次 `sub_25052`。对白渲染、调色和延时只记录调用。对照每个亮度值和逐级等待，保留段间等待及片段 12 的顺序。[编译后回归](../../tests/fd2/scene_flash_test.c)从 `stage.victory.026` 读取实际绑定，沿每步的正常出口进入转场前检查，并检查异常出口。该项不依赖本地游戏资源。

#### FD2 随机调用和逐关交接

沿用[逐关事件检查点](#fd2-逐关事件检查点)的 `$image` 和 Python 依赖。先核对[补充计划](../plans/fd2sdl-supplemental-tests.md#逐关交接与证据范围)记录的回执身份。以下检查均不启动实窗。交接命令使用本机保留的队列及其关联文件，缺少原始输入或回执时先登记缺项。

```powershell
$runs = 'build/test-artifacts/runs'
$final = "$runs/fd2-windows-final-01"
cmake --build $b --config Release --target fd2_strike_probe
if ($LASTEXITCODE) { throw '出手探针构建失败' }
python -B -m unittest tools.tests.test_fd2_stage_routes tools.tests.test_fd2_story_timing
if ($LASTEXITCODE) { throw '调用次序或交接判据失败' }
foreach ($stage in 22,29) {
    python -B tools/verify_fd2_scene_waits.py --image $image --late-scene $stage
    if ($LASTEXITCODE) { throw "结算演出不符 $stage" }
}
python -B tools/audit_fd2_stage_routes.py "$final/queue-01.json" "$final/replay-evidence-01.json" "$final/wgc-01/confirmed-05.json" --early "$runs/fd2-first-victory"
if ($LASTEXITCODE) { throw '交接来源或输出不符' }
```

- [交接核验](../../tools/audit_fd2_stage_routes.py)按原版上游档、双方输入输出及回执身份建立交接关系。只有结算的记录及片尾单列。前两关的旧候选单列，缺少 `--early` 时不计入。不得推定分段输入来自 SDL 上一段的输出。
- [演出复核](../../tools/verify_fd2_scene_waits.py)对照第 22 关换图和第 29 关转入片尾的指令、事件图及共用收尾。毫秒和 BIOS 时钟节拍分开记，不换算为两张 WGC 画面的实测间隔。
- [随机调用复算](../../tools/verify_fd2_event_draws.py)使用每次调用点、调用前状态、返回值及出手前快照。用 `checked_draws` 检查完整状态链，再用 `align_draws` 找首次不一致。保留选择框闪烁和对白的随机调用。`replay` 用原版 `0x2f7b6` 或 `0x1c916` 与生产函数核对普通单击和回复，`growth` 核对有提示间隔的升级。旧入口 `0x1ecc7` 的探针仍拒绝转职输入，只有 `--battle-summary` 按汇总入口处理转职等级。
- 本机本次的 `rng-01/diagnostic.cmake` 在独立的 MSVC 测试目录复制随机函数并记录调用点，通过 `CMAKE_PROJECT_fd2sdl_INCLUDE` 引入。原版断点回执在 `dosbox-reference/fd2/event-hp-debug/`。本地 `audit_events.py`、`audit_counters.py` 和 `sign.py` 记录对应输入、映射及核验顺序。复用 `paired-01.json`、`counters-01.json` 和 `stages-01.json` 前要核摘要。这些路径只对应本次本机诊断，其他候选的地址、程序和存档需独立确认。

**核查旧事件的连续采样。** [连续采样检查](../../tools/audit_fd2_event_series.py)使用已通过输入和存档复核的归档报告。这里的 `native-04.json` 是旧格式的 21 组事件。工具核对原件清单、两端回执、进程、窗口、时间和客户区尺寸。原版采样必须取自同一进程，在上一检查点和对应按键之后、本检查点记录时刻之前或同刻，且 320×200 逻辑整帧与存留 PNG 完全相同。不同进程的残存帧只登记来源。未通过整数缩放检查、单色或缺图的帧不参与匹配。两段录像中出现过同一幅图只能说明画面有交集。

```powershell
python -B tools/audit_fd2_event_series.py --references build/test-artifacts/dosbox-reference/fd2/stage-opcodes "$runs/fd2-stages-00-04/native-04.json" --workers 3
if ($LASTEXITCODE) { throw '原始连续采样或输入来源不符' }
python -B -m unittest tools.tests.test_fd2_event_series tools.tests.test_fd2_archived_events
if ($LASTEXITCODE) { throw '事件录像和受控战败的反例失败' }
```

**共用判负分支的逐关实窗。** [受控输入](../../tools/fd2_stage_settlement.py)中的 `LEADER_DEFEATS` 列出 10 个可用的关卡来源。对照同名胜利记录，沿用其 `--source` 和 `--archive-case`，另加 `--defeat-slot 0`，去掉酒店、入场、增援参数。仅在隔离副本里让主角退场并清空 HP，设置已核实的镜头和观测格，重算校验和。槽 1 必须可选且身份、坐标相符。用 Z 聚焦槽 1，回车选中，确认范围格和连续 WGC 就绪后按 Esc。逐次核实战败、结束和回标题，检查存档的内容和写入时间。此项只证明受控条件下的判负和返回。

以第 3 关为例，沿用前述结算与入场命令中的 `$driver`、`$game`、`$dosbox`、`$bootstrap` 和 `$cases`。其它关卡从同名胜利回执的输入目录开始。第 10、13、23 关分别用第 9、12、22 关的入场配对。若原版参照已存在，先验证其身份。复核已录制的两端时只执行最后的比较命令。

```powershell
$name = 'opcode11-chapter4'
$record = "build/test-artifacts/dosbox-reference/fd2/early-stages/defeat-$name-slot0-01"
$out = "$final/leader-01/defeat-$name-slot0-01"
$route = @('--source', "$cases/$name", '--archive-case', $name, '--defeat-slot', '0')
$window = 'tests/platform/windows/fd2_settlement_window.py'
$verify = 'tools/fd2_settlement_evidence.py'
if (-not (Test-Path -LiteralPath $record)) {
    & $driver run-job 225000 python -B $window --driver $driver @route --dosbox $dosbox --bootstrap $bootstrap --output $record
    if ($LASTEXITCODE) { throw '战败原版采集失败' }
}
python -B $verify @route --recording $record | Out-Null
if ($LASTEXITCODE) { throw '原版判据不符' }
if (-not (Test-Path -LiteralPath $out)) {
    & $driver run-job 225000 python -B $window --driver $driver @route --game $game --output $out
    if ($LASTEXITCODE) { throw '战败 SDL 采集失败' }
}
python -B $verify @route --recording $record --candidate $out --game $game
if ($LASTEXITCODE) { Write-Warning '查看每个检查点的整帧、返回路径和原档差异' }
```

#### FD2 第 22 关的招募例外

使用第 22 关动作 52 原版第 15 回合输入档的内存副本。交叉切换物品 100、名册文本编号 13、蜜蒂 18 和回合 14／15，仅对这些条件做受控改动。活动槽 14 的蜜蒂保留，单独验证名册查询。原版 `0x24754` 保留 `0x24837` 的实际立即数 13。默认规则按编号 18 检查，两者不同时分别断言两套结果。另验“必定加入”的回合门和已入队保护。

比较从第一处分支到同步前的对白、移动编号、追加成员和槽 17 隐藏状态。原版用替身记录布阵、移动、对白和追加调用，保留物品和名册查询、回合判定与退场指令。SDL 执行正式条件及写入节点。这里只检查调用和成员编号，后续名册、下关存档及实窗演出另验。

```powershell
python -B tools/verify_fd2_event_gates.py @queries --references $cases --recruit22
```

#### FD2 按关卡和分支回放

Windows 上可用 `FD2SDL_STAGE_REFERENCES` 指定由 `fd2_settlement_window.py --archive-case` 录制的原版目录，多个目录用分号分隔。目录应保留原名、`report.json`、`profile.json`、输入、WGC 截图和存档。原版和上游配对均须保留在对应的项目内证据目录。入场与重启还需设置 `FD2SDL_STAGE_IMAGE`，指向本机校验过的 LE 重定位镜像。先按[逐关事件检查点](#fd2-逐关事件检查点)准备本机依赖和路径。

例如要注册第 21 关胜利、第 22 关入场、第 21 关重启及第 21 关槽 1 退场，可用以下命令。测试名称保留原版记录的路线号，`entry-stage21` 指从第 21 关结算档进入第 22 关。按本地目录名替换样例中的版本序号。配置时会逐条列出缺少回执、配置或镜像的未注册路线。

```powershell
$early = 'build/test-artifacts/dosbox-reference/fd2/early-stages'
$routes = @('settle-stage21-five-02','entry-stage21-five-01',
            'restart-stage20-six-unique-01','defeat-stage21-six-slot1-01')
$refs = ($routes | ForEach-Object { "$early/$_" }) -join ';'
cmake -S . -B $b -DBUILD_TESTING=ON -DFD2SDL_TEST_ORIGINAL=ON -DFD2SDL_REQUIRE_GUI_TESTS=ON `
    "-DFD2SDL_STAGE_REFERENCES=$refs" "-DFD2SDL_STAGE_IMAGE=$image"
if ($LASTEXITCODE) { throw '回放配置失败' }
cmake --build $b --config Release --target fd2sdl fd2_field_play_input_driver
if ($LASTEXITCODE) { throw '回放构建失败' }
ctest --test-dir $b -C Release -N -L '^fd2-stage$' --no-tests=error
ctest --test-dir $b -C Release -R '^fd2_stage_defeat-stage21-six-slot1-01$' --no-tests=error --output-on-failure
```

每次按当前程序和驱动核验指定路线，旧命令只提供白名单内的前置存档、增援和分支参数。归档中的相对路径以仓库根目录为准。启动前检查原版回执的程序、输入、画面、存档及清理记录。SDL 从同一原版输入开始，输出保存在 `build/test-artifacts/runs/<原版记录名>-<随机后缀>/sdl/`。单独调用回放脚本时，默认按原始整帧、整档和结果比较，任何差异都返回失败。`pair.json` 保留原始比较。

CTest 使用 `--check-phases` 再按[逐帧和存档检查](../../tools/fd2_window_regression.py)判定。运行 CTest 的 Python 环境须能导入 Pillow、NumPy 和 Unicorn。入场与重启沿用指定镜像。结算、战败和宝箱未指定镜像时，从本机 `FD2.EXE` 在内存重建，并与独立校验的 7,959 条重定位记录和镜像摘要核对。通过后将核对依据写入同目录的 `regression.json`。

- 检查点须一一配对。每张不同的画面都要用对应资源重建，差异像素数须吻合，剩余 1 个像素也失败。宝箱另查连续画面的菜单残留、结果页及开箱状态。
- 两端分别验证存档和校验和。入场按当关模板长度和构造写入范围逐字节检查。第 5 关动作 23 的新增成员另按原版指令重建第 9 条记录。无法解释的字节、战败后存档有变化或关卡结果不符均失败。音频与时间另验。

**全量复测前收集已配对的本机参照。** 先用下面的命令从各批 `pair.json` 取出实际使用的原版目录。检查每条原版回执的摘要，旧版失败目录、重采前的无效记录和其他电脑上的目录都不能替代本机回执。`$image` 要指向当前已验证的 LE 重定位镜像。准备就绪后，将以下 `$stageArgs` 附在全量配置命令末尾。配置后用 `ctest -N` 或 `--show-only=json-v1` 按名字核对注册项，漏项仍须单列。

```powershell
$sets = @('build/test-artifacts/runs/fd2-stages-*/*/pair.json',
          'build/test-artifacts/runs/fd2-stages-*/linked-chests/*/pair.json')
$references = foreach ($pair in (Get-ChildItem -Path $sets)) {
    $row = Get-Content -LiteralPath $pair.FullName -Encoding utf8 -Raw | ConvertFrom-Json
    $file = Join-Path $row.original.directory 'report.json'
    if ((Get-FileHash -LiteralPath $file).Hash -ne $row.original.report_sha256) {
        throw "原版回执摘要不符 $file"
    }
    $row.original.directory
}
$stageList = @($references | Sort-Object -Unique)
if ($stageList.Count -eq 0) { throw '尚未准备本机原版逐关回执' }
$stageArgs = @("-DFD2SDL_STAGE_REFERENCES=$($stageList -join ';')", "-DFD2SDL_STAGE_IMAGE=$image")
```

全量验收可用 `-DFD2SDL_STAGE_OUTPUT_ROOT=<新目录>` 把本轮逐关回放集中放在 `build/test-artifacts/runs/` 下。每个原版参照名对应一个子目录，已有目录不能覆盖。未指定时仍为每条路线自动建独立目录。重测失败项须改用新目录。按[事件出口记录](#fd2-法术选择与事件出口)汇总时，只传本轮逐关目录，另列未生成配对的用例。

#### FD2 第 20 至 24 关结算与入场

按[第 15 至 19 关的采集步骤](#fd2-第-15-至-19-关结算与入场)串行执行。每条路线都用原版写出的手动档进入下一关，再从原版的入场活动档重启。第 22–24 关无城镇，文件名仍为 `hotel.SAV`，实际在提示 410 选择保存，写入槽 0 后核对画面和整个容器。标题读回后，第 22、24 关选“否”，第 23 关按 Esc。检查这些输入未改档，再核对选人、入场对白、初始焦点和首次活动保存。

**先区分两种第 20 关输入。** `stage20-five`、`stage20-six` 沿用早期事件档提前带入的成员 24，剧情又会加入同一人。两份手动档均保留，原版读回后出战名单第三排显示异常，未继续按键。原版 `fdicon_cache_append_unit` 对同编号只缓存一次，而 `0x2b4fb` 按名单位置取图。不要用截掉末行的模板放行。后续交接使用 `-unique` 路线，在第 20 关胜利副本里先放入[五份或六份材料](#fd2-第-20-关的物品计数)，再移除提前带入的槽 3，前移后续名册和原槽 4–15，置空末席。保留原槽 16、17 和名册未使用的尾部，按正常剧情加入 24 和 23。第 20 关战败仍从原始入场档单独派生。

| 结算路线 | 配对来源及构造 | 交接与独立判负 |
|---|---|---|
| `stage20-five-unique`、`stage20-six-unique` | 分别从上批 `entry-stage19-late-01`、`entry-stage19-early-01` 开始 | 一路保留 209–213，另一路主角持有 100。第 21 关选满 14 人后跳过候补，最后选 24。战败另用 `stage20-six`，分别选槽 16、17 |
| `stage21-five`、`stage21-six` | 接对应的第 20 关去重路线。从动作 50 的第 5 回合实测档取槽 66–72 和成员 20 的名册记录 | 第 21 关入场时主角四邻均有人，光标向上经过槽 5 再到空格。胜利后进第 22 关，另测槽 1 |
| `stage22-five`、`stage22-six` | 两路均有成员 13 和 18。只隐藏槽 18 的指挥官，保留其他敌人 | 检查物品 100 和成员 22 入队。成员 19 的条件另见[招募例外](#fd2-第-22-关的招募例外)。另测槽 1、16、17 |
| `stage23-five`、`stage23-six` | 从第 22 关对应路线入场档的副本隐藏敌军 | 核对无城镇连续出阵和两路名册、物品继承 |
| `stage24-five`、`stage24-six` | 从动作 56 的第 7 回合实测档只取槽 62–69 | 检查胜利脚本 75、成员 26 和 29、回到城镇和第 25 关强制出阵 9、29。另测槽 16 |

以下以第 21 关为例。第 24 关胜利、入场和重启用 `--reinforcement "$cases/opcode56-chapter25"`。其余关卡及本批所有战败均不带增援参数。各阶段目录按实际成功回执选择，补采使用新目录。

```powershell
$batch = 'build/test-artifacts/runs/fd2-stages-20-24'
$name = 'stage21-six'
$source = "$batch/entry-stage20-six-unique-01"
$base = @('--source', $source, '--archive-case', $name)
$route = $base + @('--reinforcement', "$cases/opcode50-chapter22")
$deploy = $route + @('--hotel', "$early/settle-$name-02", '--image', $image)
$reload = $deploy + @('--entry', "$early/entry-$name-01")
$defeat = $base + @('--defeat-slot', '1')
```

**动作 55。** 从 `opcode55` 的原版触发档检查非主角、交锋后存活和满包选项，从实测 `after.SAV` 检查重复进入。原指令 `0x35730` 保留调用人、完成位、退场判断和贡献清零，满包交给 `0x1aa1d`。交锋和表现用替身，按存活或退场条件核对后续分支。SDL 实际执行交锋，按对白、刷新、物品 11、背包及完成位判定。随机伤害不要求相等。

```powershell
cmake --build $b --config Release --target fd2_event_probe
if ($LASTEXITCODE) { throw '事件检查程序构建失败' }
$queries = @('--probe', "$b/Release/fd2_event_probe.exe", '--image', $image)
python -B tools/verify_fd2_event_gates.py @queries --references $cases --exchange55
```

#### FD2 第 25 关的连续增援

从 `opcode57-chapter26/turn-003.SAV` 开始，沿用原版实窗已经确认的第 2 回合第一批增援。按 `0x35833` 用当前回合号选组，逐批核对第 4、6、8、10、12、15、16、17 回合各 3 名单位的落点、图像编号及原版 `0x10c50` 确定的构造字节。中间若夹有其他调度则拒绝推进。此处不执行两次回调间的 AI 或动画。

```powershell
python -B tools/verify_fd2_event_gates.py @queries --references $cases --waves25
```

**第 25 至 28 关不触发的分支。** 在原版实测档中选择敌方、条件未满足的同伴，或已完成事件的后续档。逐例校验实际读取的条件，原版没有栈外写入，SDL 不得改变单位快照、完成位、调度、名册人数和背包，也不得消耗随机数或产生表现节点。涵盖动作 59、60、61、62、65、69 和 75。

```powershell
python -B tools/verify_fd2_event_gates.py @queries --references $cases --late-ignored
```

#### FD2 第 25 关五箱联动

[五箱实窗脚本](../../tests/platform/windows/fd2_linked_chests_window.py)只读 `stage25-58/fixture.sav`。旧录像缺少介质和原始目录只读确认，仅复用这份独立触发档的字节。先检查摘要、校验和、原版地图、事件表和队伍位置。中间箱不改输入，其他箱只移主角和光标，满包只填原来的空格。核对 (14,3)、(16,3)、(15,4)、(14,5)、(16,5) 分别取得 29、43、51、61、71，物品编号从零开始。每次各用一份独立副本。

- `take` 逐箱确认。原地待机后核对选择提示 421 和物品提示 422，按回车再核对已行动标志和其余四箱的开启图块。
- 在中间箱另测 `cancel`、`no`、`full`。分别按 Esc、选“否”、满包确认。连续 WGC 就绪后再触发，前两种要求短暂显示 412 并自动返回，满包时显示 480 并等待按键。其余四箱应保持关闭。
- 角色遮挡本格，触发格和背包写入用[事件指令对照](#fd2-事件格与调度核对)及 `field_chest` 的快照检查。实窗到待机结束即停，不切换回合。读档至退出都要校验未改写活动档。

**如何核对水面与短提示。** 按原版 `0x4eee0` 从 `FDOTHER.DAT` 第 15 项逐行取水面，叠加地形后再对整格应用移动范围颜色表，最后绘制角色。其余四箱都要在同一水面相位匹配完整的 24×24 像素。第 25 关结算前选人也会用到这个顺序。拒绝时按 16 毫秒间隔采集，要求在同一完整帧上同时看到 421、412 两行文字、对话框和主角头像。412 写完便会消失，仍在说话时可见 `DATO.DAT` 第 0 项的第 1、2 帧。等待按键的提示仍只接受第 0、3 帧。

```powershell
$script58 = 'tests/platform/windows/fd2_linked_chests_window.py'
$cases = 'build/test-artifacts/dosbox-reference/fd2/stage-opcodes'
$box = 2
$choice = 'take'
$version = if ($choice -in 'cancel', 'no') { '02' } else { '01' }
$id = "chest-stage25-box$box-$choice-$version"
$record = "build/test-artifacts/dosbox-reference/fd2/linked-chests/$id"
$output = "build/test-artifacts/runs/fd2-stages-20-24/linked-chests/$id"
$input58 = @('--driver', $driver, '--source', "$cases/stage25-58/fixture.sav", '--box', $box, '--choice', $choice)
if (-not (Test-Path -LiteralPath $record)) {
    & $driver run-job 145000 python -B $script58 @input58 --dosbox $dosbox --bootstrap $bootstrap --output $record
    if ($LASTEXITCODE) { throw '原版五箱检查未完成' }
}
if (Test-Path -LiteralPath $output) { throw '请保留已有的五箱记录' }
& $driver run-job 145000 python -B $script58 @input58 --game $game --reference $record --output $output
if (-not (Test-Path -LiteralPath "$output/pair.json")) { throw '五箱双端配对未完成' }
```

已有记录请沿用，补采时只给失败的一端换空目录。可把原版目录加入 `FD2SDL_STAGE_REFERENCES`，与[逐关回放](#fd2-按关卡和分支回放)一起注册。

**离线定位水面差异。** 检查每份配对引用的原版和 SDL 回执摘要，从原始 WGC 文件重新取得待机前后的画面。只统计双方实际颜色不同、相应相位底图颜色也不同，且两侧分别符合各自底图的像素。最大通道误差为 3。整帧原始差异计数仍须与配对报告一致。相符只表示这组颜色可以由水面相位解释，不能替代整帧验收。

```powershell
$folder = 'build/test-artifacts/runs/fd2-stages-20-24'
$pairs58 = @(Get-ChildItem -Path "$folder/linked-chests/*/pair.json" | ForEach-Object { $_.FullName })
if ($pairs58.Count -ne 8) { throw '请为每个分支选取一份有效配对' }
$waves = python -B tools/fd2_chest58_evidence.py @pairs58
if ($LASTEXITCODE) { throw '联动宝箱原图或相位回执不符' }
($waves | ConvertFrom-Json).totals
```

#### FD2 第 25 至 29 关交接与两种结局

沿用[第 20 至 24 关](#fd2-第-20-至-24-关结算与入场)的两条路线。每次均从已核对的上游 `entry-.../pair.json` 找到原版实测档。核对手动档和活动档中原持有人的物品，禁止在第 26 关结算档补发物品 100。成员 31 与物品 100 分属两个条件，下面选用两种组合以减少交接次数。动作 61 有钥匙与无钥匙的使用结果须另查原版事件记录。

| 结算路线 | 输入和胜利检查 | 后续及战败检查 |
|---|---|---|
| `stage25-five` | 保留 27 人名册，读取片段 5、7、8、10、11 | 进入第 26 关，无出战队员携带 100。检查 18 页入场对白 |
| `stage25-six` | 从 `opcode61-with-key/after.SAV` 取槽 57、名册第 5 人和事件位 12，核对 (1,45) 空闲。第 2 回合 58 槽，名册新增 31 号。读取片段 6、7、9、10、11 | 第 26 关第 0 槽有 100，入场多片段 3。另从第 25 关原始入场档分别验槽 1、2 退场 |
| `stage26-five` | 无 100，结算片段 8、13、14、15、16 | 短结局，继续核对本关片段 17–23 |
| `stage26-six` | 有 100，结算片段 8–12 | 保存并出阵到第 27 关。另测槽 1 退场 |
| `stage27-six` | 入场三次移动 85，依次追加组 6、7。选人时检查移动范围内的 (32,23)，不使用变色的 (32,22) 作画面判据 | 结算片段 7，交接到第 28 关。另测槽 1 退场 |
| `stage28-six` | 只设事件位 18–20，保留全部敌军。核对片段 10–15、队员清除和组 9 追加 | 交接到第 29 关。另测槽 1 退场及对白 9 |
| `stage29-six` | 只隐藏指挥官槽 20，核对片段 9、10 和内部资源 30 的片段 0、1 | 长结局，继续核对资源 30 的片段 2–9，片段 8 含翻页。另测槽 1 退场及对白 7 |

第 26 关选择 15 名同伴，第 27–29 关选择 19 名，均须含成员 9。后 3 关从无城镇提示保存，按原版出阵结果核对完整名册、地图、初始焦点和首次活动档，再读回。战败加 `--defeat-slot` 并去掉增援参数。两种结局都没有后续入场和重启。使用[结局资源检查](../../tools/fd2_ending_evidence.py)对照每页字形、头像、箭头和提示。名单首尾人物卡检查名册对应的 80×80 头像和顶部四行，完整人物卡仍按两端原图比较。仅确认第一张卡后按一次回车。检查标志、20 段字幕和终画面。每段字幕单独核对显式写入的像素，包括黑色。终画面出现后分别按回车、Esc，再观察至少半秒，核对画面和存档未变后由宿主结束。音频另验。

**结局条件和末段事件。** 依照[逐关事件检查点](#fd2-逐关事件检查点)准备 `$image`、Unicorn 和 `fd2_event_probe`。第 26 关用实测的有物品路线作输入，保留原件。对照组只在临时副本调整持有人和空槽标志，重算校验和。以下四条命令分别检查不同条件。只运行缺证的项目。

```powershell
$batch = 'build/test-artifacts/runs/fd2-stages-25-29'
$cases = 'build/test-artifacts/dosbox-reference/fd2/stage-opcodes'
$snapshots = 'build/test-artifacts/runs/fd2-checkpoints/events-02.json'
$base = @('tools/verify_fd2_event_gates.py', '--image', $image, '--probe', $probe, '--references', $cases)
python -B @base --item26 "$batch/entry-stage25-six-01"
python -B @base --late-tails $snapshots
python -B @base --pair79
python -B @base --teleport82
```

| 选项 | 原版与 SDL 核对范围 |
|---|---|
| `--item26` | 入场和胜利分别核对物品 100 的搜索范围与所选对白。覆盖槽 15、最后一个背包格、只在后备、只在槽 16 和空格残留编号 |
| `--late-tails` | 动作 84 以 63、75、84 槽为输入，变换 AI 高低位，查起点和末槽。动作 64、71、83 在镜头外核对归零、隐藏和事件位写入，沿用同一输入的 SDL 末击回调快照。快照须有原版清单摘要、输入摘要、触发目标和胜利记录 |
| `--pair79` | 从第 28 关第 5 回合的原版档核对全部 65,536 个随机初值，检查调度和两处标记的顺序。不能据此推定实窗当时的随机初值 |
| `--teleport82` | 从第 29 关四组动作 81 后的原档读取状态。用原版指令核对镜头、对白、焦点、传送角色和两组坐标。核对人数、AI 和下次保存时首个传送角色的落点。组追加只记录调用，动画与中间移动另验 |

**低色数字幕。** 标志和终画面按完整资源核对。每段字幕先按原始索引、写入位置和颜色检查资源，再校验画面中所有写入像素。只有通过该检查的字幕才允许低于标题画面所需的颜色数。仍要保留两端原始整帧比较结果。

**胜负对白的整帧诊断。** [逐页重建工具](../../tools/analyze_fd2_story_frames.py)读取本批的胜利配对和第 28、29 关的战败配对，保留原始逐像素失败。先核对采集进程、候选和原始命令使用的触发档，再核对每个差异页的原始 WGC 和逻辑帧摘要。首张对白取连续录像中登记的帧。可按关号只传入有新证据的 `pair.json`。

```powershell
$storyPairs = @(Get-ChildItem -Path "$batch/settle-stage*/pair.json","$batch/defeat-stage2[89]-*/pair.json" |
    ForEach-Object { $_.FullName })
python -B tools/analyze_fd2_story_frames.py --game $game --image $image @storyPairs
```

工具用原版背景选择、地图、波纹行偏移和水色表枚举画面。对白框以外的地图要连同角色和最边上的两列逐像素吻合。两端分别找到唯一相同的镜头，站姿能对应同一个角色和朝向，才重建这部分画面。对白框内只替换两端均精确匹配原资源的头像和箭头。多组完全等像的相位都保留，任何余差均退出 1。重建不验证绘制时钟，也不会更改配对结论。

**第 29 关水色。** 如果原版的整幅地形无法用单个相位复原，工具再检查同一张图从上到下能否匹配一次相邻的水色变化。仅允许原版 `0x4e31c` 的正向顺序，且所有可见区域仍须逐像素相符。`phase` 的整数为波纹序号乘 16 加水色序号。跨行变化时用四个数记录变化前、后的相位，以及首条新颜色扫描行的最小和最大行号。区间内若有多种可能就保留区间，不推断换色时刻。

**逐关音乐请求。** [核对工具](../../tools/verify_fd2_stage_music.py)按每份 SDL 实窗回执定位 `game.log`，检查游戏程序、无配置启动和实际阶段。主曲取自原版 `0x51e63`，跳过城镇的标志取自 `0x523e7`。核对停曲、续关、进城、出阵、获胜及片尾的曲号和顺序。每条请求都要成功，当前曲号须与请求一致。输出按候选程序计数，并记录检查时的日志摘要。此项不验证扬声器输出，也不代替 DOSBox-X 和 SDL 录音对照。

```powershell
$musicPairs = @((Get-ChildItem -Path 'build/test-artifacts/runs/fd2-stages-*/*/pair.json',
    'build/test-artifacts/runs/fd2-stages-*/linked-chests/*/pair.json').FullName)
python -B tools/verify_fd2_stage_music.py --image $image @musicPairs
```

**片尾人物卡。** 采集时按头像和背景定位。离线校验用实际名册、`FDOTHER` 背景及边框、`DATO` 头像、`FIGANI` 待机帧和 `FDTXT` 的姓名、职业与介绍重建整卡。每张都要精确匹配 320×200 像素，末张允许第二段说明。配对文件中两端的 `cards` 分别列出原始槽位、单位、文本编号和所有符合的「头像帧、待机帧、介绍片段」。

将结局配对文件传给上面的 [对白复核工具](../../tools/analyze_fd2_story_frames.py)。每条结局的 `credits` 单列首尾两张卡，即使像素相同也会重建。检查两端槽位、单位和文本编号一致，至少有一个相同的介绍片段。原始差异像素数和边界框必须能从两张截图复算。此结果不合并进对白页数，也不证明两端动作时序相同。旧配对若没有 `cards`，工具直接读取原始截图。有 `cards` 时还要校验其中全部帧号。

**片尾和入场的分支检查。** 先按上文完成第 26 关五人路线和第 29 关六人路线的结局配对。下面的命令使用开启本地原版测试的构建目录 `$b`、已验证的重定位镜像 `$image`，以及两条路线的 `pair.json`。两个探针按需构建，不启动实窗。原版画面和音频继续用实窗回执核对。

```powershell
cmake --build $b --config Release --target fd2_ending_probe fd2_event_probe
if ($LASTEXITCODE) { throw '探针构建失败' }
$source = 'build/test-artifacts/runs/fd2-stages-25-29'
$shortPair = "$source/settle-stage26-five-02/pair.json"
$longPair = "$source/settle-stage29-six-01/pair.json"
$out = "build/test-artifacts/runs/ending-branches-$([guid]::NewGuid().ToString('N'))"
$probe = "$b/Release/fd2_ending_probe.exe"
& $probe --credits-capacity
if ($LASTEXITCODE) { throw '片尾名册与人物卡边界核对失败' }
python -B tools/verify_fd2_ending_branches.py --probe $probe --image $image --output $out $shortPair $longPair
if ($LASTEXITCODE) { throw '结局、名册或片尾分支核对失败' }
& "$b/Release/fd2_event_probe.exe" --entry-branches
if ($LASTEXITCODE) { throw '入场或传送分支核对失败' }
```

`--credits-capacity` 可独立执行。两个结局入口各用首发队员填充名册至 31、32 人。核对资源 30 安装成功，人物卡下标 30 可读、31 被拒绝，拒绝后仍能读下标 30，名册内容不变。这组输入只检查片尾边界。

[片尾校验器](../../tools/verify_fd2_ending_branches.py)核验两条结局路线的起始档、名册和配对回执。随后逐次对照人物卡顺序、按键与松开、介绍帧和片尾对战演示。演示的 20 组参数同时取自原版文件和重定位镜像。只有当前名册没走到、资源确实提供的介绍帧条件才另加样本。`groups` 分列连续执行、单独构造与未执行的出口。`exits` 列出每项的日志行号或当前资源限制。沿用同一目录时加 `--recheck`，核对身份及原始日志后只重算结果。分两次构建探针时，另用 `--intro-probe` 指定补测介绍帧的程序。

[入场探针](../../tests/fd2/event_probe.c)用 0、1 和 65,535 三种 HP 逐槽检查第 22、27 关的显隐和朝向，共 108 行 `entry` 记录。另查传送效果在视口顶行及下一行两种位置，逐行核对原图取样、落点、未覆盖区域和等待节点。`teleport` 两行的末列应为 18、24。节点输出仅代表逻辑和内存画面检查。

**准备菜单的按键和提交。** [准备界面探针](../../tests/fd2/prepare_probe.c)复用无窗口测试的绘制和按键环境，调用正式菜单流程。运行前按本文要求核验测试路径。存档选择器只送取消键，用独立的空路径检查取消后没有写盘。

```powershell
cmake --build $b --config Release --target fd2_prepare_probe
if ($LASTEXITCODE) { throw '准备界面探针构建失败' }
$dir = Join-Path (Resolve-Path 'build/test-artifacts/runs').Path ("prepare-" + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $dir -ErrorAction Stop | Out-Null
$previousSave = $env:FD2SDL_SAVE_PATH
try {
    $env:FD2SDL_SAVE_PATH = Join-Path $dir 'FD2.SAV'
    & "$b/Release/fd2_prepare_probe.exe" > "$dir/trace.log" 2> "$dir/errors.log"
    if ($LASTEXITCODE -or (Test-Path -LiteralPath $env:FD2SDL_SAVE_PATH)) { throw '准备界面检查失败' }
    if (@(Select-String '^done ' -Path "$dir/trace.log").Count -ne 42) { throw '准备界面记录不全' }
} finally {
    $env:FD2SDL_SAVE_PATH = $previousSave
}
```

单独补测时只给程序传一个用例名，例如 `revive-pay`、`promote-33`、`require-second` 或 `notown`。输出按 `start`、`edge`、`done` 分组，用实际流程、节点、端口和下一节点核对 [准备流程表](../../data/static/fd2/flows/preparation.json)。`gain` 另记取值前后的种子和增量。退出后检查整份准备状态和页面释放。转职演出单独计时，不用这份记录推断实窗帧率。三类探针都不增加常规 CTest 的注册数。

单独运行 `fd2_prepare_probe --kaylas` 可对照凯拉斯的转职修正。用同样的构建与工作目录，另建本次输出目录，给子进程设置 `FD2SDL_SAVE_PATH`、`TEMP`、`TMP` 和 `TMPDIR`，确保测试槽位在原版目录外。应有 5 行 `done`。默认规则下 19、20 级都不能转职。关闭修正后，19 级仍不可选，20 级分别检查拒绝、取消及确认。每条都另存独立临时槽并读回整份准备状态。五条规则对照单独记账，避免影响上述 42 条默认路径的分支统计。

**跨关物品记录。** 先用已配对的两条第 20 关去重路线，追踪兑换后至第 25 关两份结算档的共 32 段。第 26 关入场和重启都齐备后再接上 4 段。每段要核对上一段原版输出、回执和两端输入。换关时核对胜利副本所用的上游入场档和配对摘要。每一行依次给出队员槽位、文本编号、物品编号。活动档同时核对名册和出战槽 0–15。只放在后备队不能通过这两条路线的检查。

```powershell
$folders = 'build/test-artifacts/runs/fd2-stages-20-24','build/test-artifacts/runs/fd2-stages-25-29'
$story = @(foreach ($folder in $folders) {
    Get-ChildItem -Path "$folder/*/pair.json" | Where-Object {
        $_.Directory.Name -match '^(settle|entry|restart)-stage(20-(five|six)-unique|2[1-5]-(five|six))-[0-9]+$'
    } | ForEach-Object { $_.FullName }
})
$report = python -B tools/fd2_stage_settlement.py @story --item-chain
if ($LASTEXITCODE) { throw '物品交接来源或持有人有差异' }
($report | ConvertFrom-Json).Count
```

`--item-chain` 只检查物品和交接来源。保存原始整帧、完整存档和战败比较的结果，按[结算与入场命令](#fd2-第-20-至-24-关结算与入场)另查。

**更换 SDL 候选后回放。** 把上例的 `$folders` 改成只含本批回放目录的数组，重新收集 `$story`。新的 `pair.json` 记录了本次 SDL 进程。后续原版结算档仍引用录制时上一关的入场配对。用 `--recorded-entries` 指定录制目录，逐一比对两份配对中的原版触发条件和整份原版回执，并核对后续结算使用的原始摘要。报告保留 `comparison` 和 `recorded_entry` 两个摘要。SDL 逐段读取原版输入，另存本次结果。

```powershell
$recorded = 'build/test-artifacts/runs/fd2-stages-20-24'
$report = python -B tools/fd2_stage_settlement.py @story --item-chain --recorded-entries $recorded
if ($LASTEXITCODE) { throw '回放使用的原版档或物品记录不符' }
$links = $report | ConvertFrom-Json
if ($links.Count -ne 36 -or @($links | Where-Object recorded_entry).Count -ne 10) { throw '交接记录不全' }
```

**第 25 关第一条结算的命令。** 用[逐关事件检查点](#fd2-逐关事件检查点)准备本地依赖。原版缺失时才采集，现有回执用同一个版本号复核。后续关卡的 `$source` 指向本批前关相同路线的配对目录。入场、重启分别按上节增加 `--hotel`、`--image` 和 `--entry`，记录名前缀改为 `entry-`、`restart-`。战败记录使用 `defeat-stage25-six-slot2-01` 这样的名称。

```powershell
$early = 'build/test-artifacts/dosbox-reference/fd2/early-stages'
$cases = 'build/test-artifacts/dosbox-reference/fd2/stage-opcodes'
$batch = 'build/test-artifacts/runs/fd2-stages-25-29'
$source = 'build/test-artifacts/runs/fd2-stages-20-24/entry-stage24-five-01'
$name = 'stage25-five'
$route = @('--source', $source, '--archive-case', $name)
if ($name -eq 'stage25-six') { $route += @('--reinforcement', "$cases/opcode61-with-key") }
$record = "$early/settle-$name-01"
$out = Join-Path $batch (Split-Path $record -Leaf)
$window = 'tests/platform/windows/fd2_settlement_window.py'
$replay = 'tests/platform/windows/fd2_stage_replay.py'
$limit = if ($name -in 'stage26-five', 'stage29-six') { 1080000 } else { 420000 }
if (-not (Test-Path -LiteralPath $record)) {
    & $driver run-job $limit python -B $window --driver $driver @route --dosbox $dosbox --bootstrap $bootstrap --output $record
    if ($LASTEXITCODE) { throw '原版采集失败，保留当前输出' }
}
if (Test-Path -LiteralPath $out) { throw '保留已有配对，请另选新目录' }
& $driver run-job $limit python -B $replay --driver $driver --recording $record --game $game --output $out
if (-not (Test-Path -LiteralPath "$out/pair.json")) { throw '缺少双端配对结果' }
Get-Content -LiteralPath "$out/pair.json" -Raw -Encoding utf8 | ConvertFrom-Json | Select-Object same_result, pair_equal
```

回放入场和重启时给 `$replay` 加 `--image $image`，并保留归档中登记的原始上游目录。只在全部原版和 SDL 输入验证后才写出配对报告。严格比较的退出码和汇总规则见[按关卡和分支回放](#fd2-按关卡和分支回放)。合并交接时把两种结局的 `pair.json` 与其他结算放在一起，战败单列 `--defeats`。每种结局都核对上游原版入场档和配对文件的摘要。

#### 空档首胜与第 1 关增援

以下命令用于在缺少历史证据时重建相应片段。日常验收直接沿用匹配的回执和触发档，只补未验证的检查点。

接[首战第 6 回合续跑](#首战第-6-回合续跑)。每段用上段原版实窗保存的档案，先复核此前各段再启动。原版实跑可以逐段重启。两端存档一旦有差异，后续 SDL 结果只能证明从同一原版档开始的单段行为。不要用下节历史档替换任一段。

以下函数只在参照缺失时启动 DOSBox-X。它逐段确认回执和结束位置。整帧或存档差异写进各自的 JSON，所有独立段都检查完后统一报错。没有可复核的结果、无法确认状态或实际结局改变时立即停在该段。

```powershell
$batch = "build/test-artifacts/runs/fd2-natural-$(Get-Date -Format yyyyMMdd-HHmmss)"
$window = 'tests/platform/windows/fd2_settlement_window.py'
$audit = 'tools/fd2_settlement_evidence.py'
$advance = 'tests/platform/windows/fd2_reinforcement_window.py'
$turnAudit = 'tools/verify_fd2_reinforcements.py'
$failedPairs = [Collections.Generic.List[string]]::new()
function Invoke-Fd2NaturalSegment {
    param([string]$Name, [string]$Record, [string]$Runner, [string[]]$Route,
          [string]$Check, [string[]]$Trace, [string]$Expected)
    if (-not (Test-Path -LiteralPath $Record)) {
        & $driver run-job 780000 python -B $Runner --driver $driver @Route --dosbox $dosbox --bootstrap $bootstrap --output $Record
        if ($LASTEXITCODE) { throw "DOSBox-X $Name stopped" }
    }
    $raw = python -B $Check @Trace --recording $Record
    if ($LASTEXITCODE -or -not $raw) { throw "Invalid $Name reference" }
    $reference = ($raw -join "`n" | ConvertFrom-Json).original
    if ($Expected -and $reference.result -ne $Expected) { throw "Unexpected DOSBox-X result for $Name" }
    & $driver run-job 780000 python -B $Runner --driver $driver @Route --game $game --output "$batch/$Name"
    if ($LASTEXITCODE) { throw "SDL $Name stopped" }
    $raw = python -B $Check @Trace --recording $Record --candidate "$batch/$Name" --game $game
    $code = $LASTEXITCODE
    if ($code -notin 0,1 -or -not $raw) { throw "Invalid $Name evidence" }
    $raw | Set-Content -Encoding utf8 "$batch/$Name-pair.json"
    $pair = $raw -join "`n" | ConvertFrom-Json
    if ($code) { $failedPairs.Add($Name) }
    if (-not $pair.sdl -or ($Expected -and $pair.sdl.result -ne $Expected)) { throw "Unexpected SDL result for $Name" }
}
$late = $toSeven + @('--resume-from', $sixth)
foreach ($n in 7..9) {
    $record = "$early/natural-turns-{0:D3}-{1:D3}-v1" -f $n, ($n+1)
    $route = $late + @('--reference', $ref, '--until', ($n+1))
    Invoke-Fd2NaturalSegment "turn$n" $record $advance $route $turnAudit $late "saved_turn_$($n+1)"
    $late += @('--resume-from', $record)
}
$finish10 = "$early/natural-finish-010-v1"
$before10 = $late + @('--source', "$record/turn-010.SAV", '--opening', $ref)
Invoke-Fd2NaturalSegment finish10 $finish10 $window $before10 $audit $before10 saved_turn_11
$finish11 = "$early/natural-finish-011-v1"
$before11 = $late + @('--resume-from', $finish10, '--source', "$finish10/turn-011.SAV", '--opening', $ref)
Invoke-Fd2NaturalSegment finish11 $finish11 $window $before11 $audit $before11 hotel_saved
$entry = "$early/natural-town-load-v1"
$deploy = $before11 + @('--hotel', $finish11)
Invoke-Fd2NaturalSegment entry $entry $window $deploy $audit $deploy
$restart = $deploy + @('--entry', $entry)
Invoke-Fd2NaturalSegment restart "$early/natural-stage1-reload-v1" $window $restart $audit $restart
$village = "$early/natural-stage1-turns-v1"
$route = $restart + @('--until', '4')
$trace = @('--stage1-entry', $entry)
Invoke-Fd2NaturalSegment village $village $window $route $turnAudit $trace saved_turn_4
$turn4 = "$early/natural-stage1-004-005-v1"
$more = $restart + @('--village-from', $village, '--until', '5')
$from4 = $trace + @('--resume-from', $village)
Invoke-Fd2NaturalSegment turn4 $turn4 $window $more $turnAudit $from4 saved_turn_5
if ($failedPairs.Count) { throw "Inspect frame and save differences in $batch for $failedPairs" }
```

第 7 回合核对药草入袋、升级和经验。第 10、11 回合允许按实际结果分别进入下一回合或胜利流程，复跑本次路径时按上述结束位置检查。胜利后逐页检查 16 页对白，进城在酒店存入槽 0 并重新打开。出阵前重查四槽，进场后分别执行一次左移再保存和一条连续 END 路线。

从第 4 回合再启动时，采集脚本用 `--village-from`，离线复核用 `--stage1-entry` 加 `--resume-from`。继续追加原版记录时各参数按时间顺序重复。一次录制支持 1 至 5 个回合，当前第 1 关的检查上限为第 10 回合。第 3 回合之后的 15 个定时触发项必须全部为空，不再重复收取 9 页增援对白。

只复跑首胜存档或反击奖励时，将原版首胜目录提供给 CMake。两项配置可独立启用，留空时不注册相应用例。首胜目录与之前的原版记录须为同级目录。脚本按报告摘要反查来源，再重验对应原版记录和存档。找不到唯一来源就停止。首胜用例判定首胜操作、状态和整档，整帧对照仍用上面的配对命令。

```powershell
$win = (Resolve-Path $finish11).Path
cmake -S . -B $b "-DFD2SDL_FIRST_VICTORY_REFERENCE:PATH=$win" "-DFD2SDL_COUNTER_REWARD_REFERENCE:PATH=$win"
cmake --build $b --config Release --target fd2sdl fd2_field_play_input_driver fd2_strike_probe
$tests = '^fd2_(first_victory_save|turn[57]_counter_reward)_window$'
ctest --test-dir $b -C Release -N -R $tests
ctest --test-dir $b -C Release -j 1 -R $tests --no-tests=error --output-on-failure
```

两项反击测试要求第 5、7 回合各自有独立的原版 END 记录。按完整地形格定位镜头，再用 `FDICON.B24` 和光标叠出 24×30 的主角画面。每端独立匹配有无光标、三种站姿，须唯一命中且两端均有光标。第 5 回合 5 页升级和第 7 回合药草提示缺一即失败。第 6 回合档逐字节检查组 5 新单位的未写字段在 SDL 中为零，其余字段须相同，各自重算校验和。第 8 回合整档须相同。

同一回合可能有多种原版结果。启动 SDL 前，除主参照外，检查 `dosbox-reference/fd2/event-hp-debug/counter-<回合>-original-*/` 下同一次归档的完整实录。逐份核对程序、配置、起始存档、按键、画面、退出和只读跟踪记录。没有其他合格实录时只用主参照。页序、光标、奖励、HP 和整档须同时匹配同一份实录，不能跨记录拼接。`comparison.json` 的 `matched` 对应主参照，`matched_reports` 列出匹配的回执摘要，`regression_passed` 表示本次回归结果。未匹配时保留现场，不反复重开。

无需启动窗口即可用 `tools/verify_fd2_reinforcements.py` 的原配对命令追加 `--counter-cursor` 复查。单独比较指定的一对原始整档和整帧，有差异仍返回非零。

沿用[首次构造检查](#独立核对首次构造)的镜像和 Python 环境。对照双方 149×42 的 FULL 战斗状态板，检查姓名、等级、HP、MP 及数值条。只有两块同时完整匹配才取值，切换角色、受击顺序与落盘不符时停止。每组交战输入枚举 65,536 个初值。连续初值数量以两击间没有其他随机调用为前提，无法据此推断实跑时的初值。入场和增援的构造检查单列未写字段、校验和及其余差异。

```powershell
$image = "$le/fd2_le_relocated_relbase.bin"
python -B tools/verify_fd2_final_strikes.py @before10 --recording $finish10 --candidate "$batch/finish10" --victory $finish11 --victory-sdl "$batch/finish11" --image $image --game $game --probe "$b/Release/fd2_strike_probe.exe"
python -B tools/verify_fd2_opening_records.py @deploy --image $image --reference $entry --candidate "$batch/entry" --game $game
python -B tools/verify_fd2_opening_records.py @deploy --stage1-entry $entry --image $image --reference $village --candidate "$batch/village" --game $game
```

#### 首战胜利至第 1 关读档

[末段测试](../../tests/platform/windows/fd2_settlement_window.py)使用本机历史原版第 14 回合档做独立输入。其来源为[历史证据索引](../history.md)中旧介质的首战记录。脚本要求原始 `turn-014.SAV` 和同目录的 `provenance.json`。核对旧档摘要、当前介质及原版首关的 937 字节元数据。历史档与本次连续游戏分开，不拼接中间回合。

沿用上节的变量。下面三段分别从共同的第 14 回合档、原版本批酒店档和原版本批活动档重启。原版路径按输入固定，SDL 每次建新目录。每个进程退出后检查回执，再进入下段。首次采集失败时保留目录，修正原因后为相应段换新路径。

```powershell
$source = "$early/natural-stage0/turn-014.SAV"
$hotel = "$early/settlement-t14-v1"
$entry = "$early/town-load-v1"
$reload1 = "$early/stage1-reload-v1"
$batch = "build/test-artifacts/runs/fd2-town-$(Get-Date -Format yyyyMMdd-HHmmss)"
$window = 'tests/platform/windows/fd2_settlement_window.py'
$audit = 'tools/fd2_settlement_evidence.py'
$different = @()
foreach ($segment in 'hotel','entry','reload') {
    $route = @('--source', $source)
    $record = $hotel
    if ($segment -ne 'hotel') { $route += @('--hotel', $hotel); $record = $entry }
    if ($segment -eq 'reload') { $route += @('--entry', $entry); $record = $reload1 }
    if (-not (Test-Path -LiteralPath $record)) {
        & $driver run-job 660000 python -B $window --driver $driver --dosbox $dosbox --bootstrap $bootstrap @route --output $record
        if ($LASTEXITCODE) { throw "DOSBox-X $segment failed" }
    }
    python -B $audit @route --recording $record
    if ($LASTEXITCODE) { throw "Invalid $segment reference" }
    & $driver run-job 660000 python -B $window --driver $driver --game $game @route --output "$batch/$segment"
    if ($LASTEXITCODE) { throw "SDL $segment failed" }
    $pair = python -B $audit @route --recording $record --candidate "$batch/$segment" --game $game
    if (-not $pair) { throw "Invalid $segment evidence" }
    $pair | Set-Content -Encoding utf8 "$batch/$segment-pair.json"
    if ($LASTEXITCODE) { $different += $segment }
}
if ($different) { throw "Check frame and file differences in $different" }
```

最后一步的[配对复核](../../tools/fd2_settlement_evidence.py)只要整帧或整档不同就返回非零。排查各独立段时可单独运行对应段，避免重复取证。依据按键回执、实窗响应、物理存档和重启分别记录。

- 末战确认 END 前连续 WGC 必须就绪。依次验证敌将退场、15 页胜利对白、进城、酒店、槽 0 选择、成功提示和选择器重开。按 `0x11506` 检查 5 个完整队员记录、未用名册尾、资金、选项、其他槽与活动区。
- 从标题 LOAD 进入，验证四槽上下限、城镇选择、逐槽写入、酒店读槽 3、出阵选否和 Esc、最终出阵、25 页对白、21 个单位、镜头、首次控制和活动档。每次写槽均独立计算整份预期档。
- 从活动档 CONTINUE，焦点 (19,14) 左移到 (18,14) 后再次保存。整档含缓存序号、四槽及 2,211 字节元数据按活动读档规则验证。

沿用[首次构造检查](#独立核对首次构造)的镜像和 Python 环境。只对本关新建的 16 份记录运行原版 `0x10c50`。每条用两种预填值，核对原版实际写集、来源模板与双方落盘记录。单列首次出阵时短元数据尾、未初始化字节和校验和的差异。

```powershell
python -B tools/verify_fd2_opening_records.py --image "$le/fd2_le_relocated_relbase.bin" --source $source --hotel $hotel --reference $entry --candidate "$batch/entry" --game $game
```

#### 第 1 关连续回合

从上节的原版 `stage1-entry-measured.SAV` 正常 CONTINUE，原样保留村民和敌人的行动能力。每次在空格选 END，回合推进后手动保存。第 3 回合确认后先检查 9 页增援对白，第 4 回合档检查新增的 6 个单位。退场对白若无法区分同一头像的多个村民，记录全部匹配的片段，核对它们能否逐个对应本回合实际退场者。整帧和存档逐字节对照另列。

```powershell
$route = @('--source', $source, '--hotel', $hotel, '--entry', $entry, '--until', '4')
$village = "$early/village-turns-v1"
if (-not (Test-Path -LiteralPath $village)) {
    & $driver run-job 660000 python -B $window --driver $driver --dosbox $dosbox --bootstrap $bootstrap @route --output $village
    if ($LASTEXITCODE) { throw 'DOSBox-X village turns stopped' }
}
python -B tools/verify_fd2_reinforcements.py --stage1-entry $entry --recording $village
if ($LASTEXITCODE) { throw 'Invalid village reference' }
& $driver run-job 660000 python -B $window --driver $driver --game $game @route --output "$batch/village"
if ($LASTEXITCODE) { throw 'SDL village turns stopped' }
python -B tools/verify_fd2_reinforcements.py --stage1-entry $entry --recording $village --candidate "$batch/village" --game $game
```

两端第 3 回合档相同时，可以继续用同一镜像重放 6 名援军的构造。结果保留全部字节差异，`changed_unwritten` 与 `changed_checksum` 分别统计未写字段和校验和，`unresolved` 另列战斗后其余差异。该命令通过只表示构造检查通过。

```powershell
python -B tools/verify_fd2_opening_records.py --image "$le/fd2_le_relocated_relbase.bin" --source $source --hotel $hotel --stage1-entry $entry --reference $village --candidate "$batch/village" --game $game
```

#### 第 1 关获救奖励和第 2 关出阵

用[结算复核工具](../../tools/fd2_village_evidence.py)检查部分获救、全部获救和全员背包已满。每次只读一份实跑并复核过的第 4 回合档，双方从同一份派生副本启动。每个分支保留来源、修改明细和明文差异。对原版和 SDL 来说，触发胜利均使用受控条件，只在副本中隐藏槽 11–26 的敌人并更新校验和。村民的 HP 和隐藏位保持不变。背包已满分支额外把 5 人的空位填入物品 192，保留原物品和装备。

下例使用本批原版五人幸存档和 SDL 六人幸存档。另一次实跑的幸存人数可能不同。先看回执中的 `villagers`。按实际结果指定输入，`--turn-game` 只在来源为 SDL 时填写，指向产生该档的程序。原版证据目录要与该份输入和参数相符。未取得某一路线时保留待验，不补造幸存者。

```powershell
$base = @('--source', $source, '--hotel', $hotel, '--entry', $entry, '--image', "$le/fd2_le_relocated_relbase.bin")
$partial = $base + @('--turns', $village)
$all = $base + @('--turns', "$batch/village", '--turn-game', $game)
$full = $all + @('--fill-bags')
$deploy = $all + @('--victory', "$early/village-all-v1")
$again = $deploy + @('--next-entry', "$early/stage2-town-v1")
$different = @()
foreach ($segment in 'village-partial','village-all','village-full','stage2-town','stage2-reload') {
    $route = @{'village-partial'=$partial; 'village-all'=$all; 'village-full'=$full;
               'stage2-town'=$deploy; 'stage2-reload'=$again}[$segment]
    $record = "$early/$segment-v1"
    if (-not (Test-Path -LiteralPath $record)) {
        & $driver run-job 660000 python -B $window --driver $driver --dosbox $dosbox --bootstrap $bootstrap @route --output $record
        if ($LASTEXITCODE) { throw "DOSBox-X $segment failed" }
    }
    python -B $audit @route --recording $record
    if ($LASTEXITCODE) { throw "Invalid $segment reference" }
    & $driver run-job 660000 python -B $window --driver $driver --game $game @route --output "$batch/$segment"
    if ($LASTEXITCODE) { throw "SDL $segment failed" }
    $pair = python -B $audit @route --recording $record --candidate "$batch/$segment" --game $game
    if (-not $pair) { throw "Invalid $segment evidence" }
    $pair | Set-Content -Encoding utf8 "$batch/$segment-pair.json"
    if ($LASTEXITCODE) { $different += $segment }
}
if ($different) { throw "Check frame and file differences in $different" }
```

每段单独验收。配对报告中若有任一帧或字节不同，最后汇总失败。受控胜利重启后用 Z 聚焦主角、Enter 选人、Esc 取消。先确认连续 WGC 已捕获选人，再按 Esc。依次复核胜利片段 6 或 7、8、9、10 共 30 页、城镇、酒店和槽 0。按 `0x22f37` 与 `0x1c220` 检查全救奖励 198 写入首个空位、无空位或部分获救时库存不变。用原指令 `0x10c50` 重放组 4 的新成员构造，按运动脚本 14–16 和 `0x11506` 核对六人名册及整个手工档。原版未写的九字节在两端仍做原始对照，读档时保留实测值。

第 2 关从原版全救酒店档 LOAD。验证四槽、出阵取消、15 页对白与 15 个单位。按原版脚本 18、17、19 及对白聚焦顺序推导镜头，用两种预填值构造新增的九个单位。第一次手工保存后，再从原版活动档 CONTINUE、左移并保存。此链的起点是第 1 关受控胜利。

#### 第 1 关村民全灭

先复核上节的入场档。用同一档派生独立副本，仅置活动槽 5–10 的隐藏位并重算校验和。保留 HP。正常使用 CONTINUE、Z、Enter、Esc 触发玩家操作结束。复用[战败后重播片头](#战败后重播片头)的画面、输入、原件未变和退出检查。

```powershell
$villagers = "$early/villager-defeat-v1"
if (-not (Test-Path -LiteralPath $villagers)) {
    & $driver run-job 240000 python -B tests/platform/windows/fd2_defeat_window.py --driver $driver --villagers "$entry/stage1-entry-measured.SAV" --dosbox $dosbox --bootstrap $bootstrap --output $villagers
    if ($LASTEXITCODE) { throw 'DOSBox-X village defeat failed' }
}
cmake -S . -B $b "-DFD2SDL_STAGE1_ENTRY_REFERENCE=$entry" "-DFD2SDL_VILLAGER_DEFEAT_REFERENCE=$villagers"
cmake --build $b --config Release --target fd2sdl fd2_field_play_input_driver
ctest --test-dir $b -C Release -N -R '^fd2_villager_defeat_window$'
ctest --test-dir $b -C Release -j 1 -R '^fd2_villager_defeat_window$' --no-tests=error --output-on-failure -V
```

#### 战败后重播片头

[战败实窗检查](../../tests/platform/windows/fd2_defeat_window.py)沿用本节空档 START 的驱动、DOSBox-X、配置和构建变量。该项单独取证。仅在内存中从只读 `START.SAV` 派生受控档，置槽 0 的隐藏位并重算校验和。只将派生档写入隔离目录，记录明文、密文改动和原件摘要。由 CONTINUE 进入，按 Z 选中可操作角色、Enter 看移动范围、Esc 取消。此时原版 `0x205b4` 在玩家操作结束后判负。该测试验证败北路径，不能用作自然战败证据。

```powershell
$loss = "build/test-artifacts/dosbox-reference/fd2/early-stages/controlled-defeat-intro-v2"
if (-not (Test-Path -LiteralPath $loss)) {
    & $driver run-job 240000 python -B tests/platform/windows/fd2_defeat_window.py --driver $driver --dosbox $dosbox --bootstrap $bootstrap --output $loss
    if ($LASTEXITCODE) { throw 'DOSBox-X defeat recording failed' }
}
cmake -S . -B $b "-DFD2SDL_DEFEAT_REFERENCE=$((Resolve-Path $loss).Path)"
cmake --build $b --config Release --target fd2sdl fd2_field_play_input_driver
ctest --test-dir $b -C Release -N -R '^fd2_defeat_intro_window$'
ctest --test-dir $b -C Release -j 1 -R '^fd2_defeat_intro_window$' --no-tests=error --output-on-failure -V
```

标题菜单稳定后先启动连续 WGC，再发送选项键。从取消选人到再现标题期间不发键。以 FDOTHER[79] 两帧、[74] 标志、[100] 和 [75] 插图、三选项标题为顺序判据，重读原始帧、按键回执和存档。八个固定画面逐像素匹配，战场三帧按光标、单位和移动范围判定。全部 11 帧的差异和 WGC 时刻另存于 `build/test-artifacts/runs/fd2-defeat/defeat-*/comparison.json`。不据此判定中间动画、时长或声音一致。未设置 `FD2SDL_DEFEAT_REFERENCE` 时不注册这项。

要定位片头耗时，将上一步输出的 SDL 目录赋给 `$lossRun`，运行[滚动画面复核](../../tools/analyze_fd2_intro_scroll.py)。

```powershell
python -B tools/analyze_fd2_intro_scroll.py --reference $loss --candidate $lossRun --game $game
```

用 FDOTHER[69–73] 和 [101–102] 两套调色板生成每个纵向位置的整帧摘要。只接受能唯一匹配的 320×200 画面，分别列出放大块不均匀、完整但不属于滚动图的帧和未采到的位置。每个插入点取两端共同采到的前一行最后一帧和后一行第一帧，按 WGC 时间戳计算间隔。缺一侧则保留缺测。间隔包括相邻滚动、转场和等待，不能当作动画文件自身时长。闪电区间有重叠，画面命中不能推断音效触发次数。

#### 随机数和升级指令对照

沿用[首次构造检查](#独立核对首次构造)生成的当前介质重定位镜像和 Python 环境。单独构建[生产函数探针](../../tests/fd2/growth_probe.c)。本项需启用原版资源测试，使用恢复随机成长的原版程序。

```powershell
cmake --build $b --config Release --target fd2_growth_probe
python -B tools/verify_fd2_growth.py --image "$le/fd2_le_relocated_relbase.bin" --probe "$b/Release/fd2_growth_probe.exe"
```

[指令对照脚本](../../tools/verify_fd2_growth.py)核验镜像、完整成长表和随机分支，先用全部 16 位初值执行原版 `0x4ebe3`，对照生产函数的返回值和新状态。再运行 `0x1e451` 起的五次连续调用和 `0x1e529`，逐项检查随机数消耗、显示值、提示前未写和确认后的 16 位写回。初值 `fffe` 用来覆盖溢出。栈检查、滚屏、清键和文字显示使用替身。68 条表记录只代表数据范围。此项不验证实战中的随机数起点、等待时长或完整升级流程。

#### 首战反击和村民受击的单击对照

沿用[随机数和升级指令对照](#随机数和升级指令对照)的重定位镜像和 Unicorn 环境。先复核[首次 END](#首次-end-与第-2-回合档)的第 2 回合档、[连续 END](#连续-end-和增援)的原版第 3 回合档和[第 1 关连续回合](#第-1-关连续回合)的原版第 3、4 回合档。三个目录依次为 `$end`、`$turns`、`$village`。以下命令在仓库根目录执行。

```powershell
cmake --build $b --config Release --target fd2_strike_probe
python -B tools/verify_fd2_strikes.py --image "$le/fd2_le_relocated_relbase.bin" --probe "$b/Release/fd2_strike_probe.exe" --first-end $end --third $turns --village $village --walk $walk --east $east --fourth $fourth --fourth-sdl $fourthRun
```

[比较脚本](../../tools/verify_fd2_strikes.py)从原版 `0x1ecc7` 执行到共享尾声 `0x111b2`，使用实际属性、装备、地图地形类别和原版随机数函数。仅替代栈检查、地形查询、调色板和延时。[SDL 探针](../../tests/fd2/strike_probe.c)调用生产函数。每组输入遍历全部 65,536 个初值。检查命中、暴击、伤害、扣血、剩余 HP、经验贡献、随机调用位置、次数及终态。报告中的 777 是经验未写时保留的哨兵。

只用前三个原版目录可验四组。另给 `--walk` 和 `--east` 时，用[第 3 回合东移路线](#首战第-3-回合继续移动)的前后档追加槽 1 对槽 8 的单击。再给 `--fourth` 和 `--fourth-sdl` 时，先按[第 4 回合续跑](#首战第-4-回合续跑)复核两端来源，追加槽 0 对槽 4、8、10 以及槽 12 对槽 11，合计九组。后四组将第 4 回合的属性和 HP 与第 5 回合两端相同的目标位置组合。按落盘 HP 校验退场位，并检查各目标对应的经验贡献之和能否解释存档。

首战用第 3 回合站位和第 2 回合 HP 验证 11 → 2，按第 3 回合记录验证反击 2 → 11。第 1 关用槽 7 的第 4 回合坐标，分别以第 3 回合的 42 HP 和 SDL 曾出现的 20 HP，验相邻槽 21 和 23 各一次。上述组合只验证局部计算，不推断哪名敌人实际出手、攻击次序、实窗随机初值与演出消耗。某一结果对应的初值数量也不能当作运行时概率。

#### 逐关胜负判定指令对照

沿用[首次构造检查](#独立核对首次构造)的环境和镜像。构建[玩家操作结束后的测试程序](../../tests/fd2/result_probe.c)，由[逐关对照脚本](../../tools/verify_fd2_results.py)生成同一批输入，分别执行当前原版程序和 SDL 的判定。

```powershell
cmake --build $b --config Release --target fd2_result_probe
if ($LASTEXITCODE) { throw 'Result probe build failed' }
python -B tools/verify_fd2_results.py --image "$le/fd2_le_relocated_relbase.bin" --probe "$b/Release/fd2_result_probe.exe"
if ($LASTEXITCODE) { throw 'Result callbacks differ' }
```

脚本复核重定位后的 `0x51b19` 表与[原表的地址记录](../../tools/ida/s2_result_source.py)。原版只替代栈检查和文字呈现，保留隐藏位与名册查询。SDL 从 `fd2_field_game_complete_player_controller` 进入真实关卡分派，遇到剧情时确认一次。两端逐项核对剧情顺序、确认前的结果和返回后的最终结果，并检查活动单位、持久名册和事件状态没有被改写。

要同时记录分支，配置测试树时开启 `-DFD2SDL_TEST_FLOW_TRACE=ON`，改用以下命令一次完成对照。每关单独启动探针，避免共用判定函数的关卡共用一份去重记录。每个进程按输入行编号写出 `FD2CASE`，再记录第一次经过的分支。脚本检查调用点、关卡绑定、节点、出口和目标。`branches.stages[].exits` 列出每个出口的第一组输入，`input` 为空表示在这些输入中未观察到该出口。报告同时保留全局输入摘要和每关独立编号的输入摘要。

```powershell
cmake --build $b --config Release --target fd2_result_probe fd2_field_save_test
if ($LASTEXITCODE) { throw '胜负探针构建失败' }
python -B tools/verify_fd2_results.py --image "$le/fd2_le_relocated_relbase.bin" --probe "$b/Release/fd2_result_probe.exe" --trace-exits
if ($LASTEXITCODE) { throw '胜负判定或分支日志不符' }
& "$b/Release/fd2_field_save_test.exe" --result-guards
if ($LASTEXITCODE) { throw '记录数边界或备用判定图不符' }
```

记录数不足的情形只交给 [SDL 查询测试](../../tests/fd2/field_save_test.c)。对第 1 关检查战败，其余关检查拒绝时输出未写入。每例同时检查下限本身、少一个槽位及查询前后状态，其中第 18 关按第 6、7 回合分两种下限。内部备用图另测双方存活的四种组合。此项也随 `field_save` 执行。

用例包含 96 个活动槽和 32 个名册槽，固定槽 95 可行动，避免玩家操作后转入下一轮。切换敌人是否可见、主角与受保护单位的隐藏位、旧结果、回合边界、名册文本 18 的位置和事件 18–20，另以 HP 为零或最大值检验隐藏判据。涉及一组角色全部隐藏的条件时，逐个保留一人。报告中 `outcomes` 按原版进行中、失败、胜利排列，`stories` 用「片段号@调用时结果码」计数。每关三种结果必须均有覆盖，任一差异返回非零。这是受控的局部逻辑检查，关卡实际触发、画面、声音与交接另验。
