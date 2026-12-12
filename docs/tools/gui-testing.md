# 原生窗口测试与原版对照

## 判据和进程边界

Windows 上的 FDPS 原版画面对照需要 Python 3.10 或更新版本和 Pillow。单独运行启动器窗口测试可使用 Python 3.9 和 Pillow。

- 图形用例串行执行。只使用本轮拥有的窗口和子进程，先请求正常关闭并等待，必要时才强制结束。成功、失败、超时都须清理，不按进程名关闭其他窗口。
- 原版资源和已有存档只读。DOSBox 挂载完整隔离副本；写入产物前解析实际 `original_game/` 目录（含符号链接或 junction），拒绝写进该目录及其子目录。
- 分别记录输入投递、实际游戏响应、尺寸和内容、检查点、保存结果与进程清理。输入发送成功、空白截图、缺少检查点或仅退出码为 0 都不能代替行为判定。不要跨候选拼接端点并称为一轮新通过。

## Linux：X11 和 Xvfb

安装 X11 和 XTest 开发库以及 `xvfb-run`、`xauth`。例如 Debian／Ubuntu 使用 `libx11-dev libxtst-dev xvfb xauth`。配置、构建和运行：

```bash
cmake -S . -B build/linux-test -DBUILD_TESTING=ON -DFD2SDL_REQUIRE_GUI_TESTS=ON
cmake --build build/linux-test --parallel
ctest --test-dir build/linux-test -R '^native_window$' --output-on-failure --no-tests=error
```

`native_window` 在独立 Xvfb 中创建 SDL 窗口，检查实际 X11 窗口的渲染像素，用 XTest 投递 Enter 和 Pause，验证正式输入层的 BIOS 键码与退出请求，然后销毁窗口。它不运行战场，也不是完整画面对照。

提供[原版资源](../user-guide.md#游戏资源和启动模式)及 `START.SAV` 后，配置时加 `-DFD2SDL_TEST_ORIGINAL=ON`，用 `ctest --test-dir build/linux-test -R '^field_play_input$' --output-on-failure --no-tests=error` 验证正式 SDL 战场的待机、攻击及收尾。该入口不运行 DOSBox，也不执行 WGC。

## Windows：WGC 和后台输入

使用 MSVC、Windows SDK、C++/WinRT 和可交互桌面。启用 `BUILD_TESTING` 后可构建 `fd2_field_play_input_driver`。`graphics_job` 检查 Job 对本轮进程树的正常、失败和超时清理。`field_play_input` 还要求 `FD2SDL_TEST_ORIGINAL=ON` 及本地资源。用与构建一致的 `-C Debug` 或 `-C Release` 执行 CTest。

- SDL 和 DOSBox-X 都使用 Windows Graphics Capture 的目标 HWND 接口。验证客户区尺寸、可用内容和对应业务资源；禁止截取桌面 DC 后裁切，失败不换捕获方式。
- 使用按本轮 PID／HWND 校验过的后台窗口消息。不得激活目标窗口、点击标题栏或退回全局 `SendInput`。后台投递与业务响应分别留证，不把消息收据当作原版键态。
- 保持当前显示状态，核实活动输入桌面和 WGC 实际可用。已在 console 和 session 显示全程 OFF 时通过 SDL 的 `field_play_input`、双端标题对照及双端 FULL 物理攻击的连续帧、音效和存档检查。声明熄屏取证时，从启动前到进程清理完成持续记录两路显示状态通知。
- 静态页用首尾离散帧判断。动态过渡须先确认采集就绪，再发唯一触发键。未采到必要阶段就记录缺证，不放宽像素门或补发按键。

Windows 的 `launcher_window` 还核对 GLSL 滤镜的实际输出。2026-12-03 本机两份候选的 GLSL 窗口连续 WGC 均得到全黑帧，补采结束后两路显示通知均为关闭。按[显示需求与恢复](#显示需求与恢复)临时恢复显示后，当前候选通过滤镜像素、配置写回和无效滤镜回退检查。遇到同类现象时保留失败证据，恢复显示后定向复跑 `launcher_window`。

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

仅在需要恢复显示或临时保持显示状态时使用本节流程。部分早期测试入口会自行申请显示需求，复测熄屏条件前须核对实际入口。2026-11-09 的授权允许在需要时主动唤醒一次并记录结果。用 `SetThreadExecutionState(ES_CONTINUOUS | ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED)` 申请临时需求，并实际确认 WGC 可用。不得周期轮询或循环唤醒，不修改用户混音器。

若临时需求不足，先记录活动方案 GUID、供电方式和拟改项的原 AC／DC 值。优先复制原方案，只修改当前供电方式下必要的超时，记录临时 GUID 及实际查询值。清理本轮窗口、进程并核验来源后，恢复原方案、删除本轮副本并重新查询。用户已切换到其他方案时保留并报告冲突，不覆盖用户选择。请求线程须在成功、失败或取消后恢复原需求。异常中断后在下轮窗口启动前核实并恢复本任务的遗留设置。

FULL 战斗动画工具 `run_original_battle_animation.py` 默认保持显示现状。只有需要临时保持显示时才传入 `--hold-display`。DOSBox-X 的 WAV 按当前原版参照使用 48 kHz。SDL 应用混音与 Windows 进程回环分别按各自的 WAV 格式核验。

### 标题与自然开场对照

以下是当前目录结构的示例，不是新执行记录。需要匹配的 DOSBox-X、原版资源、MSVC 测试构建和 Python 的 Pillow。确认实际 DOSBox-X EXE 路径；使用新产物目录。以 owned Job 包裹 Python 和子进程树：

```powershell
$driver = './build/windows-test/Debug/fd2_field_play_input_driver.exe'
$game = './build/windows-test/Debug/fd2sdl.exe'
$dosbox = 'C:/Tools/DOSBox-X/dosbox-x.exe'
& $driver run-job 180000 python -B tools/run_original_comparison.py --root . --game $game --driver $driver --dosbox $dosbox --artifacts build/graphics/title-new
```

`run_original_comparison.py` 核标题菜单方向键和取消，不覆盖新游戏。`run_original_opening.py` 以相同参数执行自然开场，需单独的目录和足够的 Job 时限。`run_original_end_turn.py`、`run_original_load.py` 分别检查回合和活动存取档，使用有正确前置状态的原版 `START.SAV` 或显式只读夹具。先阅读对应脚本的场景与判据，不能把受控夹具换成任意外来存档。历史原版截图和来源资格见[历史证据索引](../history.md)。

对还原了随机成长的参照，`run_original_reward.py --scenario learn` 用原资源逐项核对升级成长与学法术提示。两端分别核对成长范围，各自保留抽取值。此场景的验收止于学法术提示。
