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

`fdps_reference_resume_window.py` 用两份本地原版活动存档核对 Windows 桌面读写。安装归档和两份 `PACK.VFS` 依照参照清单核对。存档应分别要求 CD1 和 CD2，保存权限应已开放。用例向启动窗口发送 `Esc` 跳过厂标和片头，确认标题画面后进入「继续」。在同一进程内执行双向读档的取消和重试，在每张盘移动一格再保存，逐字节核对光标以外的内容，并用 `--check-resume` 读回两份产物。证据目录须位于媒体和参照存档目录之外。

音频检查使用本地转储的音轨。用例仅配置媒体路径，独立从原版 `FDPS.EXE` 的 LE 映像读取两份快照对应的玩家阶段轨号，再用实际播放记录核对盘号、物理轨号与文件路径。读档取消后仍应播放原盘音轨，返回标题后应播放 CD1 的 `02`。

```powershell
$bin = 'build/windows-fdps-reference/Release'
& "$bin/fd2_field_play_input_driver.exe" run-job 150000 python -B tests/platform/windows/fdps_reference_resume_window.py `
  "$bin/fdpssdl.exe" "$bin/fd2_field_play_input_driver.exe" build/fdps-reference-resume `
  D:/DOS/FDPS build/game-data/cd1 build/game-data/cd2 build/reference-saves/cd1.sav build/reference-saves/cd2.sav
```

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

`fdps_original_opening_window` 使用原版安装和 CD1，从没有 `FDE.SAV` 的目录开始。按键跳过片头后，核对标题和序章第 1、10、50、85 页的 640×400 WGC 画面。用例确认全部 113 页并进入首战第 1 回合，再通过游戏菜单主动保存，核对首战画面、光标、镜头和 23 条单位记录中由原程序初始化的字段。首战状态栏按原盘图块、首个单位记录及其 HP 重建三帧小像，再逐像素比较整帧。音频检查 CD1 播放顺序和 22 次 SAF 采样来源。

将 `FDPSSDL_ORIGINAL_OPENING_RECORDING` 指向本机 `build/test-artifacts/dosbox-reference/fdps/empty-new-game/`。用例按 `SHA256SUMS` 校验文件，再用原版调色板核对显存索引和对应的 WGC 截图。比较失败时保留该检查点的连续画面和取时记录。

#### 原版首关过关与第二关开场

`fdps_original_first_victory_window` 复用 `build/test-artifacts/dosbox-reference/fdps/first-victory-and-transition/` 下的本机 DOSBox-X 证据。目录包含 `fixture.sav`、`report.json`、`SHA256SUMS` 和窗口截图。测试使用原版安装和双盘资源，按键跳过片头，从首关最后一击前的特制存档进入战场。

窗口用例核对最后一击及结算、61 页胜利对白的翻页、村庄、道具商店和第二关首段对白。第 56 页的旧实录只覆盖一种小像与箭头的组合，现保留翻页响应检查。其余画面检查点均要求完整 640×400 WGC 帧逐像素一致。测试同时核对输入顺序、存档字节、6 条 CD 音轨和攻击及退场音效的来源。像素差会使测试失败，报告仍保留已确认进入的后续场景。

本机 `build/test-artifacts/dosbox-reference/fdps/first-victory-dialogue-clock/tile-reads-page19/` 保存第 19 页的六次原版绘制记录。`report.json` 记载每次绘制的地形与翻页箭头时钟，`.vga` 文件保留显存索引和调色板。两次绘制在地形图层合成期间跨过游戏时钟边界，可用同一份记录排查该页的动态地形差异。

同目录的 `overlay-boundaries-page19/` 保留六次地图绘制、对白叠图、回扫和显存复制的原版计时。单层地图和单位合成约 17.45 毫秒，叠加对白框、箭头与头像后约 39.3 毫秒。`fdps_original_opening` 核对时钟在目标图块绘制前后变化时的原版像素索引。

`fdps_original_allied_victory_window` 复用 `build/test-artifacts/dosbox-reference/fdps/first-battle-victory/` 的第 20 回合原样存档和 DOSBox-X 记录。按键跳过片头，确认待机后由同盟结束首战。用例依次核对倒地、行动收尾和胜利前末帧的地形色推进，然后按末帧提交时的调色板相位从 `water-frames/` 选取对应的原版实拍。末帧和首段胜利对白均按完整 640×400 WGC 帧逐像素比较。通过 `FDPSSDL_ORIGINAL_ALLIED_VICTORY_RECORDING` 指定证据目录。

`fdps_original_first_round_window` 从首战第 4 回合的未修改存档确认待机。用例根据 `resume-banner-handoff/timing.json`，在原版记录的绘制阶段发送上移、选人和确认落点的后台短按，再以 `strike-timing/timing.json` 核对确认待机时的游戏刻和随机状态。连续 WGC 逐像素核对第 5 回合镜头最后一帧及恢复地形栏后的 12 张原版画面，再比较保存的 23 条单位记录及回合交接的 CD1 第 07、14 轨。通过 `FDPSSDL_ORIGINAL_FIRST_ROUND_RECORDING` 指定本地 `build/test-artifacts/dosbox-reference/fdps/first-round-hud/`。原版记录包含存档、显存、调色板、WGC 截图和出手时钟，各自按目录内的 `SHA256SUMS` 校验。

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
