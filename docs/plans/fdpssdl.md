# 《炎龙骑士团外传：风之纹章》支持实施计划（`fdpssdl`）

本计划基于仓库当前基线（`v0.3.0`，提交 `3f18481`），规划在同一代码库中新增《炎龙骑士团外传：风之纹章》（Flame Dragon Plus: Marks of Wind，简称 FDPS）的 SDL3 重写程序 `fdpssdl`。方案尽量复用 `fd2sdl` 的宿主、图形、输入、时钟、音频调度、配置与跨平台引导实现，允许重组仓库目录以支持两个游戏目标长期并存。

本文记录 2026 年 12 月 1 日对本机原版文件与配置只读核验得到的一手事实，将已核实结论与待逆向确认事项分开标注，供分阶段实施与评审使用。

## 1. 目标与边界

| 编号 | 要求 | 本计划交付 |
|---|---|---|
| G-1 | 原版参照 | 以 `D:\DOS\FDPS`（启动文件 `FDPS.EXE`）和 `D:\DOS\fdps.conf` 作为唯一原版参照；原版目录与光盘镜像始终保持只读。 |
| G-2 | 独立启动项目 | 在同一仓库根 CMake 中新增可执行目标 `fdpssdl`，拥有独立的配置文件、默认存档名、窗口标题、测试集与启动入口，不影响现有 `fd2sdl` 的构建和回归。 |
| G-3 | 共用基础实现与目录重组 | 拆分游戏共用基础设施与两作专属业务，重组 `src/`、`CMake/`、`tests/` 与 `tools/`，并同步更新构建、测试与发布白名单。 |
| G-4 | CD 音轨与解码 | 编写独立的 CD 音轨转储工具，将两张 CD 的音轨转储为 Ogg Vorbis（`.ogg`）；运行时通过 `stb_vorbis` 流式解码并接入音频混音。仓库与发布包均不包含任何转储后的 `.ogg` 文件。 |
| G-5 | 三目录资源与双 CD 切换 | 底层资源模型区分「硬盘安装数据 / CD1 / CD2」三个目录，支持运行期切换 CD 后从对应目录读取光盘文件与音轨；第一版默认采用固定布局，设置一个目录即可自动对应游戏安装目录及两个 CD 子目录。 |

不在第一版范围内：

- 随仓库或发布包分发任何原版数据、光盘镜像、可执行文件或转储后的 `.ogg` 音轨。
- 运行时直接挂载或解析 `.cue`／`.bin`／ISO 光盘镜像（第一版读取解压后的目录文件与转储后的 `.ogg`；若后续需要直读镜像，作为二期扩展）。
- 在一个二进制内合并两个游戏的启动入口，或改动 `fd2sdl` 默认配置下的原版行为、存档格式与现有测试名称。
- 第一版即覆盖全部 6 平台发布包验收。开发期优先完成当前桌面平台（Windows x64 及可用 Linux）的 `fdpssdl` 构建、自动化回归与 DOSBox 对照，再按既有跨平台流程扩展至 macOS、Android、iOS 和 WebAssembly。

## 2. 原版参照实查与差异盘点

以下事实于 2026 年 12 月 1 日通过只读脚本核验 `D:\DOS\FDPS`、`D:\DOS\FDPS\CD\FDPS1.{bin,cue}`、`D:\DOS\FDPS\CD\FDPS2.{bin,cue}` 及 `D:\DOS\fdps.conf` 取得，未修改原目录任何字节。

### 2.1 可执行文件与 DOSBox 配置

- **`D:\DOS\fdps.conf`**：挂载 `imgmount I D:\DOS\FDPS\CD\FDPS1.cue` 与 `mount C D:\DOS`，切入 `C:\FDPS` 后运行 `FDPS`。
- **`FDPS.EXE`**：373,301 字节（SHA-256 前缀 `22f93aefce021d5b`），与 CD1 镜像中的 `FDPS.EXE` 逐字节一致。结构为 Watcom C/C++32 + DOS/4GW LE 可执行文件（`e_lfanew = 0x2a50`，3 个 LE object：Obj 1 代码 `vsize = 0x47c60`，基址 `0x10000`；Obj 2 数据 `vsize = 0xc3c0`，基址 `0x60000`；Obj 3 `vsize = 0x54`，基址 `0x70000`）。目录中另存的 `FDPS.EXE.BAK` 大小相同但存在 892 字节差异（位于 LE fixup 等区段），不作为规范参照，规范基线以与 CD1 一致的 `FDPS.EXE` 为准。
- **`FD.EXE`**：125,183 字节（SHA-256 前缀 `723e6d9be3646576`），CD1、CD2 与硬盘三处完全一致。同为 Watcom C/C++32 + DOS/4GW LE（2 个 object），内置 Miles AIL V3.02 音频库。`FDPS.EXE` 中存在 `%s\fd.exe`、`%s\%s.Vid`、`%s\%s.Aud` 格式串，用于在过场中调用独立过场动画播放器。
- **`Disk.No` 与 `DIG.INI`**：`Disk.No` 内容为 `CDROM at I: `，指示光驱盘符；`DIG.INI` 使用 Miles AIL V3.02（1995 年 1 月 18 日版，`SBPRO.DIG`），目录中不含 `.MDI` 驱动与 `MDI.INI`。

### 2.2 与《炎龙骑士团 2》的核心异同

| 维度 | `fd2sdl`（FD2） | `fdpssdl`（FDPS，已实查） | 复用与新研判断 |
|---|---|---|---|
| 工具链与运行环境 | Watcom 32 + DOS/4GW LE + AIL V3.02 | Watcom 32 + DOS/4GW LE + AIL V3.02 | 可直接复用项目 `idalib`／LE 校验流程和时钟语义分析方法。 |
| 画面模式 | VGA Mode 13h，320×200，256 色，768 B 6-bit 调色板 | VGA Mode 13h，320×200，256 色，768 B 6-bit 调色板（`STBOARD.CEL`／`STATUS.CEL`／`VILLAGE.CEL` 与三部 `.VID` 均为 320×200；`FDPS.EXE` 含 181 处 `0xA0000`，无 VESA `0x4F02`） | 完全复用 320×200 虚拟 VGA、调色板、GLSL 滤镜与窗口呈现层。 |
| 归档容器 | `LLLLLL` 索引 `.DAT`（11 个顶层文件） | 命名目录 `VFS`（`VFS\x01\x00`，目录偏移 `0x23`，每项 26 字节：13 B 文件名 + 两 u32 长度 + u8 标志 + u32 偏移，支持嵌套） | 需新写 `vfs.{c,h}`；硬盘 8 个 `.VFS` 与光盘 `PACK.VFS` 已核对所有条目 `flag = 0` 且未压缩。 |
| 图像与动画 | 4 B 头 RLE、LMI1、`FIGANI` part 目录、AFM V1.00（`ANI.DAT`） | `CEL`（`CEL\x01\x00` 帧表，如 `FACE.CEL` 125×100×160、`ICON.CEL` 24×24×1920）、`SAF`（`SAF\x06\x00`，用于背景、角色动作、法术、过场图标动画）、AFM V1.00（`FD1.VID` 873 帧、`FD2.VID` 623 帧、`END.VID` 1,291 帧） | 抽出共用 AFM V1.00 播放核；新写 `cel.{c,h}`、`saf.{c,h}` 及音画同步过场播放。 |
| 字体与文本 | `FDOTHER[4]` 16×16 1bpp（32 B／字）+ `FDTXT.DAT`（u16 偏移表 + u16 token） | `FIELD.VFS/FDETXT.FON`（57,344 B = 1,792 × 32 B 16×16 1bpp）+ `FDETXT00..65.TXT`（u16 偏移表 + u16 token） | 可共用 16×16 字模绘制原语；控制码与对话流程需按 `FDPS.EXE` 逐项核实。 |
| 地图与数值表 | 地图在 `FDFIELD.DAT`；物品／法术／职业等冷表硬编码在 `FD2.EXE` | 地图拆为 `FIELD.VFS`（`MAP*.DAT`／`MAP*.COD`／`SHOP*.DAT`）、`FIELD1.VFS`（`*.DTL`／`*.CEL`／`*.MPL`）、`FIELD2.VFS`（`ATTR*.DAT`／`DSC*.DAT`）；9 张核心数值表外置为 `MISC.VFS`（及 `PACK.VFS/DATA.VFS`）中的 `.DAT`（如 `ITEM.DAT` 251×23 B、`MAGICDAT.DAT` 40×7 B） | 大部分数值表可直接从原版 `.VFS` 读取，减少手工提取；需逆向确认 `FDPS.EXE` 内是否仍有硬编码事件与曲目表。 |
| 存档文件 | `FD2.SAV`，22,987 字节（`0x59cb`），对称 XOR 密钥流 + 末尾 u32 求和校验 | `FDE.SAV`，22,987 字节，实测使用完全相同的 XOR 密钥流（初值 `0x00a5`、`+0x9014`、循环左移 3 位）和末尾 u32 求和校验（实查样本校验和 `0x002f8831` 吻合），明文开头即 `MAP00.DAT` 元数据 | 抽出共用存档加解密与校验原语；槽位细节、新增字段和跨盘记录待逆向确认。 |
| 数字音效（SFX） | 嵌套原始 8-bit 11,025 Hz 无头样本，双 AIL handle | RIFF WAV（`MISC.VFS/BASEWAV.VFS` 9 个、`BONUS.WAV`、`EARQU.WAV` 与三部 `.AUD` 为 11,025 Hz 8-bit 单声道；`LEVUP.WAV` 为 22,050 Hz 8-bit 单声道） | 复用统一音频宿主与 PCM 捕获，按 WAV 头识别 11,025／22,050 Hz。过场 `Icon%04d.wav` 的指令和使用范围已核对。[过场脚本的 WAV 指令](../fdps/cd-and-audio.md#过场脚本的-wav-指令) |
| 背景音乐（BGM） | XMIDI + `SAMPLE.AD`（Nuked OPL3 + OPL AIL model） | 红皮书 CD 音轨（MSCDEX `INT 2Fh` `AX=0x1500/0x1510`）；CD1 有 21 条音轨（Track 02–22），CD2 有 15 条音轨（Track 02–16），两盘音轨哈希互不相同 | `fdpssdl` 不链接 OPL3／XMIDI；改用独立转储工具输出 `.ogg`，运行时通过 `stb_vorbis` 流式解码接入 `MUSIC` 总线。 |

### 2.3 硬盘安装、CD1 与 CD2 文件分布实查

核对 CD1 中的 `INSTALL.BAT`、硬盘目录 `D:\DOS\FDPS` 以及两张 CD 镜像的 ISO9660 文件清单，结果如下：

1. **官方 `INSTALL.BAT` 拷贝到硬盘的文件**：`DOS4GW.EXE`、`FDPS.EXE`、`FACE.CEL`、`ICON.CEL`、`FIELD.VFS`、`FIELD1.VFS`、`FIELD2.VFS`、`BACKGRND.VFS`、`FIGHT.VFS`、`FIGACT.VFS`、`ICONANI.VFS`、`MISC.VFS`、`*.DIG`、`SETSOUND.EXE`、`AILDRVR.LST`，并生成 `Disk.No`。`INSTALL.BAT` **未**拷贝 `FD.EXE`、`FD1/FD2/END.{VID,AUD}` 与 `PACK.VFS`（本机 `D:\DOS\FDPS` 中另存有三部 `.VID`/`.AUD` 和 `FD.EXE` 的副本，但 `fdpssdl` 必须按原版光盘路径兼容仅运行官方安装后的目录）。
2. **CD1（`FDPS1.bin`，卷标 `DISK_1`，32 个文件 + 21 条音轨）**：包含上述全部安装源、三部 FMV 文件（`.VID`/`.AUD` 与 `FD.EXE`），以及 CD1 版 `PACK.VFS`（82,658,897 字节，24 个条目，内含 `PASS.DAT = "1\r\n"`）。
3. **CD2（`FDPS2.bin`，卷标为空，9 个文件 + 15 条音轨）** 包含相同的三部 FMV 文件与 `FD.EXE`、CD2 版 `PACK.VFS`（82,658,243 字节，24 个条目，内含 `PASS.DAT = "2\r\n"`）。盘上另有 139,466,029 字节的 `PACK1.VFS`，经目录与 CRC 核验为含 1 个加密成员的 ARJ 档案。
4. **CD1 与 CD2 的 `PACK.VFS` 差异**：除 `PASS.DAT`（`"1\r\n"` 与 `"2\r\n"`）外，两盘 `PACK.VFS` 内的 `FIELD.VFS`（含 `FDETXT.FON` 及多章对白文本）、`ICONANI.VFS`（含 `WIN29.DAT`、`WINGA26.DAT`）、`FDE.EXE` 和 `FDE.SAV` 内容不同。硬盘上的 `FIELD.VFS`／`ICONANI.VFS` 与两盘 `PACK.VFS` 内部版本也存在字节差异。因此，`FDPS.EXE` 在何处读取硬盘 `.VFS`、在何处读取 `%s\Pack.vfs` 内部条目，以及切盘触发条件，必须由第 6 节的逆向分析给出确切代码依据，不得凭文件列表猜测。

## 3. 仓库重组与共用架构设计

### 3.1 目标目录结构

为使 `fd2sdl` 与 `fdpssdl` 平级并存、清晰隔离游戏专属逻辑与共用基础设施，规划如下目录布局：

```text
CMakeLists.txt
CMake/
  SDL3.cmake                  # 共用：SDL3 查找与 CPM 回退
  BuildOptions.cmake          # 共用：C11/C++14、静态运行库、LTO、警告选项
  Common.cmake                # 新增：构建共用库（fd_host / fd_clock / fd_video / fd_audio_core / fd_launcher）
  FD2.cmake                   # 从原 StaticData.cmake / Application.cmake 迁出：fd2sdl 冷数据与目标
  FDPS.cmake                  # 新增：fdpssdl 专属目标与 stb_vorbis CD 音轨后端
  Web.cmake                   # 按游戏目标生成 Web 产物（保留 fd2sdl 现有 web/ 输出契约）
  Tests.cmake                 # 统一分发共用、FD2、FDPS 测试
  FD2OriginalTests.cmake      # 原 OriginalResourceTests.cmake
  FDPSOriginalTests.cmake     # 新增：依赖本机 FDPS 原版数据的测试（-DFDPSSDL_TEST_ORIGINAL=ON）
  NativeTests.cmake           # 复用 Windows WGC／Linux Xvfb 原生测试驱动，分别挂接两作测试
src/
  common/                     # 两作共用的引擎与宿主实现（不含 FD2/FDPS 专属业务）
    game_profile.h            # 游戏描述表：目标名、配置/存档默认值、环境变量、资源校验与只读根列表
    clock/                    # bios_clock.{c,h}、ail_timer.{c,h}
    input/                    # SDL 窗口 events.{c,h}、通用 bindings.{c,h}
    video/                    # vga_core.{c,h}、palette.{c,h}、glsl.{c,h}、afm.{c,h}
    audio/                    # audio.{c,h}、audio_pcm_capture.{c,h}、audio_dig.{c,h}、sb_*.{c,h}、audio_sb.{c,h}、mixdown_dc.{c,h}、cdda_vorbis.{c,h}
    fs/                       # host_files.{c,h}、game_zip.{c,h}
    settings/                 # settings_core.{c,h}（通用表驱动解析、写回、范围校验、一致性判定）
    save/                     # save_crypto.{c,h}（共用 0x59cb XOR 密钥流与校验和）
    font/                     # glyph16.{c,h}（共用 16×16 1bpp 32 B 字模与阴影绘制）
    pacing.h                  # 共用等待缩放接口
  launcher/                   # 共用 SDL3 引导界面与字形渲染（按 game_profile 动态呈现路径页与规则页）
  platform/                   # 共用各平台入口与系统适配（windows/linux/posix/macos/ios/android/mobile/web）
  third_party/
    miniz/                    # 共用 ZIP 解压（MIT）
    nukedopl3.* / model_ail.c # 仅链接到 fd2sdl（LGPL-2.1-or-later / MIT）
    stb/                      # 新增：stb_vorbis.c 与 LICENSE.stb，仅链接到 fdpssdl（MIT / Public Domain）
    setup-glyphs.hex          # 共用启动字形（OFL-1.1）
  fd2/                        # FD2 专属模块（input/bindings/archive/image/shape/figani/bgm/field_*/scene_*/title/save/static_data/main.c）
  fdps/                       # 新增 FDPS 专属模块（vfs/cel/saf/wav/fmvideo/disc/cd_audio/table_data/text/map/save/title/field_*/town_*/main.c）
data/
  static/                     # 保持 FD2 既有路径不变，避免冲击现有冷数据生成器与历史测试
  fdps/                       # 若 FDPS 存在内置于 FDPS.EXE 的冷表或事件图，按同规范存放 JSON
docs/
  plans/fdpssdl.md            # 本计划文档
  fdps/                       # 新增 FDPS 格式、逆向语义、原版参照身份与工具说明
  generated/fdps-ida/         # 新增 FDPS 的 IDA 规范产物与 SHA256SUMS（与 FD2 的 ida-canonical 互不干扰）
tests/
  common/                     # 共用层单元测试（输入、VGA、AFM 等）
  fd2/                        # FD2 专属回归（保留既有 CTest 测试名）
  fdps/                       # FDPS 专属回归（VFS/CEL/SAF/AFM+WAV/三目录与换盘/Ogg 音轨/FDE.SAV/玩法）
  platform/                   # 共用原生 GUI 与音频捕获驱动
tools/
  fdps/                       # 新增：dump_cd_audio.py、资源检视器、IDA 导出/标注脚本、DOSBox 对照脚本
```

保留 `docs/` 下既有 FD2 文档与 `data/static/` 的现有路径，原因有两点：第一，现有 `docs/` 内部和 `docs/generated/ida-canonical/SHA256SUMS` 存在大量既有相对引用与校验绑定，原地保留可避免无谓大面积改动；第二，新游戏资料集中在 `docs/fdps/`、`docs/generated/fdps-ida/` 与 `tools/fdps/`，边界清晰且零回归风险。

### 3.2 模块共用、拆分与许可证隔离

| 层级 | 模块 | 处理策略 |
|---|---|---|
| 直接共用 | `bios_clock`、`ail_timer`、`palette`、`glsl`、`pacing.h`、`platform/*`、`miniz`、`setup_font`、`audio_pcm_capture`、`mixdown_dc` | 迁入 `src/common/`，保持原有语义与测试不变。 |
| 拆出纯核心后共用 | `vga` | 将 320×200 显存、6 位调色板、8 位 DAC、SDL／GLSL 呈现与帧定时抽为 `fd_vga_core`。`src/fd2/vga_fd2.h` 包装该核心和 FD2 的战场视觉状态（`field_water_*`、`dialog_visual`、`field_page`、`field_visual` 等）。 |
| 拆出纯核心后共用 | `animation` → `afm` | 剥离对 FD2 `fd2_archive` 的耦合，抽出按内存块或流式帧读取的 AFM V1.00 字节码播放器 `src/common/video/afm.{c,h}`，供 FD2 `ANI.DAT` 和 FDPS `FD1/FD2/END.VID` 共用。 |
| 拆出纯核心后共用 | `font` → `glyph16`、`save` → `save_crypto` | 抽出 16×16 1bpp 32 B 字模绘制原语，以及 `0x59cb` XOR 密钥流与求和校验原语；上层文本控制码与存档槽位业务各自归 `src/fd2/` 与 `src/fdps/`。 |
| 参数化后共用 | `settings`、`host_files`、`launcher` | 引入 `fd_game_profile`，由各游戏在入口处提供：应用标识、默认配置文件名（`fd2sdl.cfg`／`fdpssdl.cfg`）、默认存档名（`FD2.SAV`／`FDE.SAV`）、环境变量名（`FD2SDL_*`／`FDPSSDL_*`）、设置项表（共享 H／P 项 + 各游戏专属 R 项与路径项）、受保护只读目录列表及资源完整性检查回调。`setup_font.py` 同时扫描 `src/launcher/`、`src/common/settings/`、`src/fd2/profile.c` 与 `src/fdps/profile.c`，确保两作引导界面字形无遗漏。 |
| 参数化后共用 | `bindings`、`input` | `fd_host_input` 处理窗口事件归属、首次按键、重绘与关闭请求，并按各游戏登记的虚拟键和手柄默认值读写配置。FD2 在 `src/fd2/input.c` 负责 BIOS 按键队列与长按时序。 |
| 音频核心共用、后端隔离 | `audio`、`audio_dig`、`cdda_vorbis`、`bgm` | 两作共用 `audio.c` 的主线程唯一 owner、设备选择、主音量、静音、PCM 取证与 `MUSIC`/`SFX` 总线调度。**许可证隔离**：`nukedopl3.c`（`LGPL-2.1-or-later`）与 `bgm.cpp` 仅链接到 `fd2sdl`；`stb_vorbis.c`（MIT／Public Domain）与 `cdda_vorbis.c` 仅链接到 `fdpssdl`。`fdpssdl` 因此不携带 LGPL 静态链接约束，同时两作分别在 `THIRD_PARTY_NOTICES.md` 与对应发布清单中准确登记各自依赖。 |

### 3.3 根 CMake 开关与发布工具联动

- 根 `CMakeLists.txt` 提供两个目标开关：`FD_BUILD_FD2`（默认 `ON`）与 `FD_BUILD_FDPS`（默认 `ON`）。常用命令 `cmake -S . -B build/windows -A x64` 默认可同时构建 `fd2sdl` 与 `fdpssdl`，单目标迭代可使用 `--target fd2sdl` 或 `--target fdpssdl`。
- 同步更新以下受目录重组影响的文件：
  - `CMake/*.cmake` 与 `tools/static_data/setup_font.py` 的源文件列表和 `DEPENDS`。
  - `tools/package_windows_release.py` 与 `tools/record_windows_release.py` 的源码白名单。Windows 源码快照通过 `--target` 选择 `fd2sdl` 或 `fdpssdl`，打包时核对目标、实际程序和 SDL SDK。[FDPS-SDL 本地包](../tools/windows-release.md#fdps-sdl-本地包)
  - `.github/workflows/release.yml` 与平台工程（如 `src/platform/android/app/build.gradle`）对源码路径的引用。
  - `tests/` 中直接 `#include` 生产 `.c` 文件的单测路径，以及 `tools/tests/` 的路径断言。

## 4. 三目录配置、固定布局与双 CD 切换设计

### 4.1 三目录逻辑模型与第一版固定布局

由于 FDPS 的硬盘安装文件、CD1 数据与音轨、CD2 数据与音轨三者独立且存在同名异容文件（两张 CD 均有 `PACK.VFS` 与各自独立的 `track02..NN` 音轨），运行时内部统一持有三个只读资源根目录：

| 逻辑目录 | 对应内容 | 第一版固定布局默认路径 |
|---|---|---|
| 硬盘安装数据（`hdd_dir`） | `BACKGRND.VFS`、`FIELD.VFS`、`FIELD1.VFS`、`FIELD2.VFS`、`FIGACT.VFS`、`FIGHT.VFS`、`ICONANI.VFS`、`MISC.VFS`、`FACE.CEL`、`ICON.CEL` | `<game_dir>` 本身（与原版安装目录一致） |
| CD1 数据与音轨（`cd1_dir`） | CD1 的 `PACK.VFS`、FMV 文件（`.VID`/`.AUD`）及转储音轨 `audio/track02.ogg` 至 `audio/track22.ogg` | `<game_dir>/cd1` |
| CD2 数据与音轨（`cd2_dir`） | CD2 的 `PACK.VFS`、FMV 文件（`.VID`/`.AUD`）及转储音轨 `audio/track02.ogg` 至 `audio/track16.ogg`。提取工具可一并保留 `PACK1.VFS`。 | `<game_dir>/cd2` |

配置文件 `fdpssdl.cfg` 的 `[paths]` 节定义如下：

```ini
[paths]
game_dir = .
cd1_dir =
cd2_dir =
save_path = FDE.SAV
```

解析与交互规则：

1. **第一版固定布局（开箱即用）**：当 `cd1_dir` 或 `cd2_dir` 为空时，自动分别解析为 `<game_dir>/cd1` 和 `<game_dir>/cd2`（目录名在大小写敏感文件系统上按小写 `cd1`/`cd2` 优先，兼容匹配已存在的 `CD1`/`CD2`）。玩家在启动设置的「路径」页只需选择一个 `game_dir`，即可同时指向游戏安装目录和两个 CD 子目录。
2. **三目录独立覆盖（向前兼容）**：配置文件同时完整支持独立填写 `cd1_dir` 与 `cd2_dir`，供将两张 CD 文件放在独立目录或只读卷的场景使用；引导界面可在「路径」页实时显示推导后的三个实际路径与各自完整度，并按需开放单独编辑或选择。
3. **环境变量与优先级**：沿用 `fd2sdl` 的既有优先级（命令行 > 环境变量 > 配置文件 > 默认值）。配置路径环境变量为 `FDPSSDL_CONFIG`（`none` 等同 `--no-config`），存档覆盖环境变量为 `FDPSSDL_SAVE_PATH`。开发默认目录探测优先检查工作目录，其次检查本机只读参照（自动化测试显式传入路径，不在生产代码中硬编码 `D:\DOS\FDPS`）。

### 4.2 资源校验与只读写保护

- **分级校验**：引导界面与启动检查分别核验三项状态：
  1. **硬盘核心文件**（必需）：10 个硬盘 `.VFS`/`.CEL` 文件齐全且非空，缺失时阻止启动并列出文件名。
  2. **CD1／CD2 数据文件**（必需／按盘核验）：核验 `cd1_dir/PACK.VFS` 存在且内部 `PASS.DAT` 为 `"1"`，核验 `cd2_dir/PACK.VFS` 存在且内部 `PASS.DAT` 为 `"2"`，并检查 FMV 文件是否齐全（若硬盘目录已含相同 FMV 副本，是否允许回退读取须按原版行为明确规则，避免掩盖 CD 目录配置错误）。
  3. **CD 音轨文件**（独立状态提示）：统计 `cd1_dir/audio/track02..22.ogg`（21 首）与 `cd2_dir/audio/track02..16.ogg`（15 首）的齐全数量。音轨缺失时在引导界面明确提示「缺少 CD 音轨（将静音播放音乐）」，但不阻断无音轨条件下的基础游戏逻辑测试。
- **三根写保护**：扩展 `host_files.c` 的写保护检查，使 `fdpssdl.cfg`、`FDE.SAV` 与 PCM 取证输出经符号链接和 junction 解析后，均不得写入 `cd1_dir`、`cd2_dir` 或任何受保护的原版数据文件。当工作目录与 `game_dir` 重合时，允许写入 `fdpssdl.cfg` 与 `FDE.SAV`，同时继续禁止覆盖任何游戏资源文件与 `cd1`/`cd2` 子目录内文件。

### 4.3 运行时虚拟光驱与双 CD 切换机制

新增 `src/fdps/disc.{c,h}` 维护单一的虚拟光驱状态（`fdps_disc_state`），所有光盘数据访问与 CD-DA 音轨播放均通过该模块路由，不直接拼接 `cd1`/`cd2` 路径：

- **状态模型**：持有 `hdd_dir`、`cd1_dir`、`cd2_dir`、`active_disc`（`FDPS_DISC_1` 或 `FDPS_DISC_2`）及当前挂载光盘的 `PACK.VFS` 句柄。
- **盘片身份核验**：每次切换到 `target_disc` 时，读取目标目录下 `PACK.VFS` 内的 `PASS.DAT`，验证其首字符与目标盘号（`'1'` 或 `'2'`）一致；不一致或文件缺失时返回明确错误并保持原状态，绝不静默读另一张盘的文件。
- **切换提交顺序**：
  1. 打开候选盘的 `PACK.VFS`，用该句柄校验 `PASS.DAT`。校验失败时关闭候选句柄，保留旧盘资源。
  2. 校验通过后，请宿主停止当前 CD-DA 音轨并释放旧盘的外部资源借用。宿主拒绝时保留当前挂载。
  3. 关闭旧 `PACK.VFS`，提交候选句柄与 `active_disc`。后续光盘文件和音轨路径使用新盘目录。
- **触发切换的场景**：
  - **流程中跨盘**：复现 `FDPS.EXE` 换盘检测点（具体触发章节、是否弹出原版换盘提示画面待逆向确认）。当原版要求放入另一张光盘时，宿主可按原版提示节奏呈现并在确认后自动完成虚拟换盘（或无打断切换，保留配置项或按原版确认键推进，待逆向查清原版提示界面后定稿）。
  - **读档跨盘**：从 `FDE.SAV` 读取属于另一张光盘进度的存档时，按存档章节／盘片需求自动切换到对应光盘并验证，再加载场景资源与对应光盘的 CD 音轨。

## 5. CD 音轨转储工具与 `stb_vorbis` 播放方案

### 5.1 独立 CD 音轨转储工具（`tools/fdps/dump_cd_audio.py`）

工具用于从自备原版光盘镜像本地准备音轨和光盘数据。仓库和发布包均排除转储的资源。

- **输入与只读约束**：
  - 接受单盘 `--cue <路径> --output <音轨输出目录>`，或双盘批处理模式 `--cd1-cue <路径> --cd2-cue <路径> --game-dir <目标目录>`（直接写入 `<game-dir>/cd1/audio/` 与 `<game-dir>/cd2/audio/`）。
  - 严格只读访问 `.cue` 与 `.bin`；输出路径经真实路径解析后若落入原 `.cue`/`.bin` 所在目录（如 `D:\DOS\FDPS\CD`），直接拒绝执行。
- **CUE／BIN 精确切片**：
  - 纯 Python 3.9+ 标准库解析 `FILE`、`TRACK NN AUDIO`、`INDEX 00`（pregap）与 `INDEX 01`（正式起点，按 `MM:SS:FF` 换算 `LBA = (MM*60 + SS)*75 + FF`）。
  - 每条音轨的起止扇区为 `[track.index01, next_track.index00_or_01)`，末轨止于 `.bin` 总扇区数（每扇区 2,352 字节，44,100 Hz、16-bit signed LE、立体声 PCM）。
  - 校验 `.bin` 字节数为 2,352 的整数倍、扇区单调递增且不越界；任何格式异常直接报错并停止。
- **Ogg Vorbis 编码与输出约定**：
  - 默认通过管道将原始 PCM 送给本机 `ffmpeg`（`-f s16le -ar 44100 -ac 2 -i pipe:0 -vn -c:a libvorbis -q:a 6`，质量等级通过 `--quality` 可调，支持 0–10），并兼容 `--encoder oggenc`（调用 `oggenc -r -B 16 -C 2 -R 44100 -q <q>`）。
  - 文件名严格采用物理轨号两位补零：`track02.ogg` 至 `track22.ogg`（CD1，21 首）、`track02.ogg` 至 `track16.ogg`（CD2，15 首），与原版 MSCDEX 轨号一一对应，不需要额外映射表。
  - `--manifest` 生成 `tracks.json`，记录源 `.cue`/`.bin` 摘要、轨道范围、时长、原始 PCM SHA-256 和编码参数。
  - 双盘模式可加 `--extract-data`，从 `TRACK 01 MODE1/2352` 只读提取各盘的归档和影片文件，并将对应音轨写入各盘的 `audio/` 目录。工具核验 `PASS.DAT` 和两盘轨号。[从双盘镜像准备资源](../fdps/cd-and-audio.md#从双盘镜像准备资源)
- **工具回归**：在 `tools/tests/` 新增基于合成小体积 `.cue`/`.bin` 夹具的单元测试，覆盖扇区切片、`INDEX 00/01` 处理、拒绝写入源目录和参数校验。

### 5.2 运行时 `stb_vorbis` 流式解码后端

- **第三方引入与合规**：
  - 将固定上游提交版本的单文件 `stb_vorbis.c` 放入 `src/third_party/stb/stb_vorbis.c`，附原文件头与 `LICENSE.stb`（MIT／Public Domain 双许可），并在 `THIRD_PARTY_NOTICES.md` 登记来源提交与许可。
  - 仅由 `fdpssdl` 相关目标编译链接，不进入 `fd2sdl` 目标。在独立 CMake 源文件属性中收敛第三方代码在 `/W4`／`-Wall -Wextra` 下的非错误警告，业务代码继续维持严格警告。
- **流式解码与混音接入（`src/common/audio/cdda_vorbis.{c,h}`）**：
  - 通过 `fd_open_read()` 以 UTF-8 路径打开 `.ogg`（Windows 上底层为 `_wfopen`，确保中文路径可用），将 `FILE *` 移交给 `stb_vorbis_open_file(..., close_handle_on_close = 1, ...)`，避免将整首解压后的数十 MB PCM 一次性常驻内存。
  - 实现统一的 `fd_audio_source` 渲染回调，运行在现有 `audio.c` 唯一 App 主线程模型下：增量调用 `stb_vorbis_get_samples_float_interleaved`，将解码的 44,100 Hz 立体声浮点采样重采样至 `audio.c` 目标输出率（默认 48,000 Hz），再交由 `MUSIC` 总线和主音量／静音／PCM 捕获路径统一输出。
  - 复现 `FDPS.EXE` 的 MSCDEX 音频控制接口（具体行为以逆向结果为准）：按「当前盘 + 轨号」播放、循环播放（曲末 `stb_vorbis_seek_start` 无缝重播，或按原版轮询停止后重播）、停止、暂停／恢复、查询是否仍在播放，以及游戏内音乐开关控制。
  - 当目标 `.ogg` 缺失或损坏时记录一次警告并安全静音返回，不崩溃、不阻塞场景等待、不消耗游戏 RNG。

### 5.3 数字音效（WAV / AIL V3.02）适配

- 实查确认 FDPS 音效为标准 RIFF WAVE（8-bit 无符号单声道 PCM），且已观测到 **11,025 Hz**（`BASEWAV.VFS` 全部 9 个音效、`BONUS.WAV`、`EARQU.WAV`、`FD1/FD2/END.AUD`）与 **22,050 Hz**（`LEVUP.WAV`）两种采样率。
- 在 `src/fdps/wav.{c,h}` 解析 RIFF WAVE 头（校验 `RIFF`/`WAVE`/`fmt `/`data` 块、声道数、采样率、位深），复现 `FDPS.EXE` 中 AIL V3.02 数字音效句柄数量、重播替换、音量／声像和停止语义；接入共用 `audio.c` 的 `SFX` 总线，保留 `audio_pcm_capture` 离线与自动化取证能力。

## 6. 逆向取证与原版对照策略

### 6.1 `FDPS.EXE` 与 `FD.EXE` 的 IDA 分析基线

严格沿用仓库既有逆向规则（`AGENTS.md` 与 [IDA 操作说明](../tools/ida.md)）：

1. 使用 `ida-domain-api` 与 `ida-domain-scripting` 的无头 `idalib` 流程，在被 Git 忽略的 `tools/ida-out/fdps/` 隔离目录中分别从原始 `FDPS.EXE`（CD1 一致版）和 `FD.EXE` 建库、导出段／fixup／函数／字符串与反编译伪 C；不自动化调用 `ida` 或 `idat`，不保存猜测的 Hex-Rays 类型。
2. 沿用项目的独立 LE parser 与 fixup 校验流程（验证 `FDPS.EXE` 3 个 object 与 `FD.EXE` 2 个 object 的 raw／relocated 镜像），记录规范 relbase VA 坐标与 Watcom 栈检查函数，避免误命名 `__chkstk`。
3. 在 `docs/fdps/` 下维护 FDPS 专属的格式规范、函数命名表与系统逆向文档，在 `docs/generated/fdps-ida/` 下以 LF 字节和 `SHA256SUMS` 管理受控导出证据。
4. 首批逆向优先级清单（按依赖顺序）：
   - **启动与配置链**：`Disk.No` 读取、MSCDEX 检测与 CD-DA 调用封装、`%s\Pack.vfs`／`Pass.Dat` 校验、`FD.EXE` 调起方式与参数、`FD1/FD2/END` 过场时机。
   - **资源格式与读盘路由**：`VFS`、`CEL`、`SAF`、`MPL`、`DTL`、`ATR`、`COD` 解码细节；确认 HDD `.VFS` 与 CD `PACK.VFS` 的真实加载优先级，以及 CD2 `PACK1.VFS` 是否存在任何代码引用。
   - **字体、文本与输入**：`FDETXT.FON` 渲染参数、`FDETXT*.TXT` 控制码表、BIOS 键盘缓冲与快捷键映射（确认是否与 FD2 一致）。
   - **存档与双 CD 边界**：`FDE.SAV` 完整偏移表、手工槽与活动战场快照差异、CD1→CD2 切换的精确章节／事件入口与换盘提示流程。
   - **玩法系统**：9 张外部数值表布局、战场主循环／移动／寻路／战斗／法术／物品／AI／RNG／升级转职、城镇准备页与剧情脚本（`ICON*.DAT`、`WIN*.DAT`、`GOODEND.DAT`、`MAP*.DAT`）。

### 6.2 基于 `D:\DOS\fdps.conf` 的原版对照

- **隔离副本原则**：绝不直接以 `D:\DOS\fdps.conf` 写入 `D:\DOS\FDPS`。对照工具在临时目录建立硬盘数据的隔离副本（供原版写入 `FDE.SAV` 与 `*.TMP`），动态生成临时 DOSBox 配置，只读挂载 `D:\DOS\FDPS\CD\FDPS1.cue`（双盘场景使用 `imgmount I "...FDPS1.cue" "...FDPS2.cue" -t iso` 并记录切盘操作）。
- **捕获与收据规范**：沿用 Windows WGC 单窗口截图、后台窗口消息投递、串行图形测试与进程树清理规则，保留用户混音器静音设置；每份对照收据记录实际模拟器、配置、镜像摘要、输入序列与游戏响应。

## 7. 分阶段实施路线与里程碑

遵循「每小阶段验证后独立提交、大阶段完成后整体审查精简」的工作流，共划分为 7 个阶段。

按系统合并子阶段及其验收。子阶段只运行直接相关的回归，各大阶段收尾时再运行完整回归。

| 阶段 | 范围与核心交付 | 验收标准与提交门 |
|---|---|---|
| **P0：逆向基线与格式锁定** | 建立 `FDPS.EXE` 与 `FD.EXE` 的 `idalib` 数据库与 LE 静态校验；完成首批核心逆向（启动、MSCDEX、`PACK.VFS`／`PASS.DAT`、双 CD 切换边界、`VFS`/`CEL`/`SAF`/`MPL`/`DTL`/`ATR`/`COD`、`FDE.SAV`、`FDETXT`），输出 `docs/fdps/data-formats.md`、`docs/fdps/cd-and-audio.md` 与 `docs/generated/fdps-ida/`。 | 独立 LE 校验全部通过；用纯 Python 解码器无报错解析本机全部 HDD `.VFS`/`.CEL`/`SAF`/`MAP`/`FDE.SAV` 及两盘 `PACK.VFS`，并形成只读身份清单。 |
| **P1：目录重组与共用层抽离** | 按 3.1 节重组 `src/common/`、`src/fd2/`、`CMake/` 与 `tests/`；引入 `fd_game_profile`，将 `vga_core`、`afm`、`settings_core`、`host_files`（多根写保护）、`save_crypto`、`glyph16` 抽离为共用层；同步更新 `setup_font.py`、发布白名单与测试引用。 | 仅做结构重构、不改 FD2 玩法。当前平台 `fd2sdl` 构建通过，原有全部 CTest（含原版资源测试与 WGC 图形测试）100% 通过，Windows 发布包白名单校验通过。 |
| **P2：CD 音轨转储工具、`stb_vorbis` 与三目录／换盘框架** | 实现 `tools/fdps/dump_cd_audio.py`（`.cue`/`.bin` → `.ogg` 编解码与只读保护）；接入 `src/third_party/stb/stb_vorbis.c` 与 `src/common/audio/cdda_vorbis.{c,h}`；建立 `fdpssdl` 最小 CMake 目标、`fdps_profile`（三目录配置 + 第一版固定布局）、引导界面适配与 `src/fdps/disc.{c,h}` 虚拟光驱换盘机制。 | `tools/tests/` 新增转储工具单测通过；本机实测对 `FDPS1.cue`/`FDPS2.cue` 转储到临时目录可生成全部 21+15 首 `.ogg` 并可被 `stb_vorbis` 正常解码；`fdpssdl` CTest 覆盖三目录解析、固定布局推导、写保护拒绝、`PASS.DAT` 校验、CD1↔CD2 切换与缺轨安全降级；启动设置窗口 WGC 检查通过。 |
| **P3：资源解码器、片头过场与标题流程** | 实现 `vfs`、`cel`、`saf`、`wav` 与 `fmvideo`（共用 AFM V1.00 + RIFF WAV 音画同步，播放 `FD1`/`FD2`/`END`）；实现 `fdpssdl` 启动片头、标题画面、主菜单（新游戏／继续／读档）与标题 CD 音轨播放。 | 全量原版资源扫描单测通过（覆盖全部 HDD `.VFS`/`.CEL` 与两盘 `PACK.VFS`）；Windows 上完成 `fdpssdl` 与 DOSBox 原版标题菜单的 WGC 画面对照及音效／CD 音轨触发验证。 |
| **P4：地图渲染、文字对话与基础战场主循环** | 实现 `FDETXT.FON`/`FDETXT*.TXT` 对话系统、`MAP`/`MPL`/`DTL`/`ATR`/`COD` 地图加载与 24×24 地形／单位渲染、`FDE.SAV` 完整读写与活动快照恢复；接入战场浏览、光标、镜头、移动寻路、回合推进与首关开场流程。 | `FDE.SAV` 保留式读改写回归通过（与原版双向兼容、保留未知字节）；首关开场、地图浏览与移动取消完成无窗口回归及 DOSBox 画面／存档对照。 |
| **P5：战斗、法术、物品、AI、准备页与事件系统** | 基于 9 张外部 `.DAT` 数值表与逆向结论实现完整物理攻击、`SAF` 战斗动画、法术与物品效果、敌方 AI、升级与转职、商店／教堂／酒馆准备页、关卡事件（`ICON*.DAT`、`WIN*.DAT` 等）及战场 CD 音轨切换。 | 覆盖战斗计算、RNG 顺序、AI 决策、物品／法术提交、准备页服务和存档往返的定向回归；选取代表性战斗与准备场景完成 DOSBox 对照。 |
| **P6：双 CD 全流程通关、结局与收尾验收** | 贯通 CD1 到 CD2 换盘点、跨盘读档、全关卡事件、最终结局与 `END.VID/AUD` 播放；执行大阶段代码审查、精简共用接口、完善用户文档与更新日志（`CHANGELOG.md`、`README.md`、`docs/README.md`、`THIRD_PARTY_NOTICES.md`）。 | `fd2sdl` 与 `fdpssdl` 两套完整保留回归全绿；完成 CD1→CD2 虚拟换盘、跨盘读档与换盘后文件／音轨读取的端到端验收；如实标注未实测平台与待验范围。 |

### 2026-12-01 实施记录

- P0 完成[参照身份、容器索引与 LE 静态复核](../fdps/data-formats.md)。两份程序和 IDA 的 LE 对象虚拟区字节一致。严格 DOSBox 装载态对照、帧体与玩法格式仍待验。
- P1 将存档 XOR 与字节求和移至 `src/common/save/`。Windows x64 Debug 构建、`save_synthetic`、`field_manual_slot` 和两个使用本机原版数据的存档测试通过。Windows 发布源码清单已核对。其余共用模块迁移和整套图形回归待验。
- P1 将 16×16 字模、清底和阴影绘制移至 `src/common/font/`。Windows x64 Debug 的 `font`、`dialog_flow`、`tool_regressions` 及使用本机资源的无窗口 `battle_animation` 通过。Windows 发布源码清单已包含共用字模源文件。
- P1 将 BIOS 时钟和 AIL 定时器移至 `src/common/clock/`，由 `CMake/Common.cmake` 构建。迁移前后四个时钟文件内容一致，Windows x64 的时钟、节奏和音频定向回归 9 项通过。
- P1 将 GLSL 缩放与调色板移到 `src/common/video/`。Windows x64 Debug 构建及标题、字模、时钟等待和工具回归通过，Windows 发布源码清单已收录四个视频文件。
- P1 将宿主文件访问与 ZIP 资源读取移到 `src/common/fs/`。Windows x64 Debug 的资源入口、ZIP、配置、存档、换盘、Vorbis 和工具回归通过，发布源码清单已更新。
- P1 将 FD2 默认资源保护规则移到设置层。共用写入和取证接口从调用方接收资源名与只读目录。
- P1 将 ZIP 必需资源清单改为由调用方传入。FD2 设置层提供默认清单，回归覆盖自定义清单和候选包加载失败时保留原挂载。
- P1 将 INI 解析、选项校验、配置来源选择和原子写回移入 `src/common/settings/`。FD2 设置层提供默认值与键位映射。Windows x64 Debug 回归覆盖 BOM、未知行保留、覆盖优先级和写入失败后的快照恢复。
- P1 将 AFM 帧头、调色板和像素指令的解码移入 `src/common/video/afm.c`。FD2 保留归档读取、逐帧等待、回调和输入处理。Windows x64 Debug 构建及 47 项已注册 CTest 通过，另以摘要匹配的 `ANI.DAT` 和 `FDOTHER.DAT` 通过无窗口动画回归。发布源码清单已收录共用配置及 AFM 源码。原版引导 WGC、DOSBox 对照及其他平台待验。
- P1 将索引显存、6 位调色板、SDL 与 GLSL 输出和帧期限移入 `fd_vga_core`。FD2 通过回调采样同一个输入队列，战场视觉状态仍由 FD2 持有。独立 SDL 软件渲染回归覆盖像素输出、调色板更新和纹理重建，Windows 发布源码清单已收录共用 VGA 源码。
- P1 Windows x64 Debug 和 Release 均构建通过，分次通过各自的 68 项 CTest，含使用原版资源的战场与启动器 WGC。Debug 首轮的 GLSL 地图预览收到空白帧，迁移前的 Debug 和 Release 构建也复现。临时保持显示后，两种构建的启动器均通过复测。保持需求已释放，测试窗口和进程已关闭，15 个原版文件的摘要一致。另用白名单的 280 个源码文件和本机 SDL3 SDK 构建了 Release。DOSBox 对照及其他平台待验。
- P2 新增 [CUE/BIN 转储工具与独立 Vorbis 后端](../fdps/cd-and-audio.md)。两份合成介质产生的 4 首 Ogg 通过 FFmpeg 解码。独立后端已通过合成音轨的离线混音回归。两张原盘核验了轨号、扇区边界和归档身份。
- P2 实现三目录路径推导、可选独立盘目录和虚拟换盘提交。合成介质回归覆盖双向切换、坏盘保留旧挂载和宿主拒绝换盘。共用文件接口支持补充只读根。原版换盘时机待核实。
- P2 新增 [三目录介质检查](../fdps/data-formats.md#三目录介质检查)，独立读取 `fdpssdl.cfg` 与 `FDPSSDL_*`。合成回归覆盖路径覆盖、归档标记和缺轨计数。本机只读安装检查找到全部 10 个必需文件，解包后的光盘目录待核验。
- P2 将三目录介质状态提为可供启动器调用的只读接口，复用换盘的归档检查。Windows x64 Debug 和 Release 的合成回归覆盖错误盘、空文件和缺轨计数，核对探测前后的挂载、读位置和释放回调。
- P2 新增独立 `fdpssdl` [桌面启动设置](../fdps/data-formats.md#桌面启动设置)。它与 FD2 共用字形、目录选择器和原子配置写入。设置可推导或覆盖两个光盘目录，显示缺失文件、盘号和音轨状态。Windows x64 独立 Release 的 10 项 CTest 通过，包含合成介质 WGC、保存重开、放弃编辑和只读模式。
- P2 Windows x64 双目标 Debug 分次通过全部 69 项 CTest，含两款启动设置和 FD2 战场 WGC。音频降级用例在清除测试进程的静音覆盖后通过。15 个原版文件的摘要一致，图形用例的进程均已关闭。FD2 的 281 个白名单源码文件通过离线 Release 重建，FDPS 也通过独立 Release 构建。DOSBox 和其他平台本轮未运行。
- P2 接通 [CD 音轨试听](../fdps/cd-and-audio.md#桌面试听与换盘)。两程序共用混音和设备调度，由调用方提供设备选项与取证路径规则。合成介质回归核对换盘后的同轨号读取、坏盘保留旧流、暂停音轨时继续混音 SFX，以及缺轨和无效音轨的静音处理。
- P2 Windows x64 的独立 Release 通过 12 项 CTest，双目标 Debug 通过 69 项。两种构建的试听均通过 WGC 和 48 kHz 双声道应用混音取证。独立生产构建支持 `--cd-audio`，FD2 的 283 个白名单文件通过离线 Release 重建。FD2 的 15 个本机原版文件摘要一致。FDPS 原盘完整转储、原版播放触发与 DOSBox 音频对照待验。
- P3 新增 [RIFF WAVE 解析和 SFX 接入](../fdps/cd-and-audio.md)。Windows x64 回归覆盖两种采样率、对齐、截断、异常块、48 kHz 离线混音和停止。15 份本机样本通过只读解析。具体音效触发和 AIL 句柄语义仍待核验。
- P3 换盘与 [VFS 检查工具](../fdps/data-formats.md#vfs-与-cel) 共用目录校验。Windows x64 上 8 个安装归档的 1,190 条记录通过检查。两盘原始归档的 C 版检查待验。
- P3 新增 CEL 帧索引检查。Windows x64 上 99 个安装 CEL 的 28,467 帧索引通过只读核验，其中 8 个输入的索引表与首帧之间有间隔。帧体解码未验。
- P3 新增 SAF 段索引检查。Windows x64 上 525 个安装 SAF 的 246,148 条索引通过只读核验。验证覆盖空段、段范围和递增偏移。段内记录语义待验。

### 2026-12-02 实施记录

- P3 接通 [AFM/WAV 过场预览](../fdps/data-formats.md#afmwav-过场预览)。画面和音轨共用混音采样时间轴，按序追赶到期增量帧，跳过时解绑影片音源。Windows x64 的合成回归覆盖帧率与帧界校验、短音轨和长音轨、跳过、坏帧及时钟失效后的清理。
- P3 只读核验三组本机 AFM/WAV 样本的完整解码，累计 2,787 帧。Windows WGC 合成用例记录播放画面、结束、跳过及 48 kHz 应用混音，验证影片目录的取证写保护。原版启动播放顺序与 DOSBox 对照仍待验。
- P3 Windows x64 独立 Release 的 14 项 CTest 和双目标 Debug 的 71 项 CTest 均通过。FD2 的 283 个白名单源码文件通过离线 Release 重建，15 个本机 FD2 参照文件通过摘要复核。
- P3 实现两种 [CEL 帧体解码](../fdps/data-formats.md#cel-帧体)，格式 2 复用 FD2 的索引 RLE。Windows x64 上全部 99 个安装 CEL 的 28,467 帧通过 C 与 Python 解码校验，10 个安装来源文件的 SHA-256 一致。格式 1 的原版绘制入口和 DOSBox 画面对照待验。
- P3 Windows x64 独立 Release 的 14 项 CTest 通过。双目标 Debug 首轮 70 项通过，工具回归把 FDPS 地址注释交给了 FD2 地址审计。注释补充可执行文件与 LE VA 后，CEL 和工具回归复测通过。15 个 FD2 参照文件的 SHA-256 一致，图形进程均已结束。从 285 个白名单源码文件和本机 SDL3 SDK 离线重建 FD2 Release 通过。
- P3 在 525 个安装 SAF 中核对了[段 0、1、3 的记录长度关系](../fdps/data-formats.md#saf-段索引)。段 2 的编码与各段的播放语义待验。
- P3 实现 [SAF 帧、图层、网格、图块与 PCM 记录读取](../fdps/data-formats.md#saf-帧体与样本)，检查段间引用并复用共用索引 RLE。525 个安装 SAF 的 246,148 条记录全部通过，229,238 个图块的 C 与 Python 校验值逐文件一致。两盘 `PACK.VFS` 各有 525 个 SAF，额外核验了 8 个与安装版不同的文件。8 个安装归档和两盘 CUE/BIN 的 SHA-256 一致。
- P3 Windows x64 独立 Release 的 14 项 CTest 和双目标 Debug 的 5 项定向回归通过，包含 FDPS 启动设置与合成过场的 WGC。图形进程均已结束。SAF 的播放时序、DOSBox 对照和其他平台待验。
- P3 新增 [`--intro` 启动片头入口](../fdps/data-formats.md#启动片头)。先核验安装文件和 CD1，再从同一目录自动播放 `FD1.VID` 与 `FD1.AUD`。播完或跳过后打开资源设置，关闭播放窗口时退出。静态确认首次影片路径，两张光盘的影片和音轨与本机安装副本的 SHA-256 一致。
- P3 Windows x64 独立 Release 的 15 项 CTest 和双目标 Debug 的 4 项定向回归通过。合成片头用例以 WGC 核对自然播放、跳过和设置页交接，并检查缺文件、错误盘号、写保护与窗口清理。启动主菜单、原版 CD 音轨触发、DOSBox 对照和其他平台待验。
- P3 `fdpssdl` 默认打开独立的桌面启动菜单。菜单接通路径设置和 CD1 片头，保存的目录立即生效，片头播完或跳过后回到菜单。静态核对首段影片结束后原程序请求物理轨 02，菜单从核验通过的 CD1 循环播放本地音轨。共用时钟在进程退出时关闭，各窗口在切换时释放音源。参见[启动菜单用法](../fdps/data-formats.md#桌面启动菜单)和[音轨依据](../fdps/cd-and-audio.md#启动菜单音轨)。
- P3 Windows x64 独立 Release 的 16 项 CTest 和双目标 Debug 的 5 项定向回归通过，关闭测试选项的独立 Release 也构建成功。合成介质用例以 WGC 核对菜单、片头和设置交接，以 48 kHz 双声道应用混音检查音轨循环。Debug 首轮在窗口交接时捕获超时，增加窗口尺寸检查后复测通过。进程均已正常退出。新游戏、继续、读档及 DOSBox 对照和其他平台待验。
- P3 C 检查器与 Python 只读扫描均核验了安装目录的 8 个 VFS 和两盘的 `PACK.VFS`，合计 1,238 条记录。8 个安装归档和两组 CUE/BIN 的 SHA-256 一致。
- P4 安装目录与两盘 `PACK.VFS` 中的三份 `FDE.SAV` 均通过只读长度和外层校验和核验。存档槽和活动战场快照的布局待验。
- P4 通过 `FDPS.EXE` 的读取与选择入口核对活动快照头和三个手工槽，确认空槽由关卡字节 `0xff` 标记。新增 `fdpssdl --check-save`，分别报告文件校验、快照和手工槽头部。Windows x64 上三份本机样本的 C 与 Python 输出逐项一致，原始安装存档和两盘 CUE/BIN 的 SHA-256 一致。见[存档布局与检查用法](../fdps/data-formats.md#fdesav-存档)。
- P4 Windows x64 独立 Release 的 17 项 CTest 与双目标 Debug 的 4 项定向回归通过，独立生产构建支持 `--check-save`。合成用例检查空槽、保留区、损坏文件、计数上限和路径优先级。手工槽写回、活动快照恢复、DOSBox 对照及其他平台待验。
- P4 新增 `fdpssdl --merge-save`。按原程序的两个写入范围合并所选手工槽或活动快照，将基底存档的其余字节保留到新文件。安装版与两盘归档的三个合并用例逐字节匹配独立 Python 结果，参照存档和两组 CUE/BIN 的 SHA-256 一致。见[保留式合并](../fdps/data-formats.md#保留式存档合并)。
- P4 Windows x64 独立 Release 的 18 项 CTest 和双目标 Debug 的 5 项定向回归通过，独立生产构建支持 `--merge-save`。合成用例覆盖保留区、损坏或空源条目、受保护目录、junction 和同名输出并发。图形用例的进程均正常退出。战场内存取档和其他平台待验。
- P0 静态核对活动快照恢复末段的盘号检查。原始关卡编号 17 与 18 之间切换 CD1 和 CD2。手工槽与自然流程的检查时机待验。见[活动快照的盘号检查](../fdps/data-formats.md#活动快照的盘号检查)。
- P4 新增 `fdpssdl --check-resume`，校验活动快照与安装归档后核验并挂载目标盘。核对了原版读取的 `DSC` 分组以及每组的 `MPL`、`CEL` 和 `ATTR` 依赖。Windows x64 独立生产构建通过三份参照存档和 30 个常规关卡的资源预检，10 个来源文件的 SHA-256 一致。见[活动快照预检](../fdps/data-formats.md#活动快照预检)。
- P4 Windows x64 独立 Release 的 19 项 CTest 和双目标 Debug 的 7 项定向回归通过。合成用例覆盖双向切盘、错盘、缺少资源和挂载失败时保留旧盘及读取位置。图形进程均已退出。地图和单位记录解码、战场恢复、DOSBox 对照和其他平台待验。
- P2 补齐两张参照盘的全量音轨验证。Windows x64 上用 `libvorbis` 转储 21 首 CD1 音轨和 15 首 CD2 音轨，再用生产后端离线解码。36 首均符合 48 kHz 双声道预期帧数，两组 CUE/BIN 的 SHA-256 一致。见[转储音轨](../fdps/cd-and-audio.md#转储音轨)。
- P4 读档预检交接活动快照头、关卡元数据、持久角色区、有效活动单位及地图状态。核对了镜头和光标格坐标、单位坐标及精灵缓存编号的读取方式。三份本机存档的五个区域通过 C Release、C Debug 和独立 Python 的 CRC32 对照。见[活动快照的记录与坐标](../fdps/data-formats.md#活动快照的记录与坐标)。
- P4 对 `MPL` 与 `DTL` 检查网格长度和覆盖范围。30 个本机关卡的 33 个 `MPL` 和 30 个 `DTL` 通过独立生产构建的预检，10 个来源文件的 SHA-256 一致。Windows x64 独立 Release 19 项和双目标 Debug 定向 7 项 CTest 通过。合成用例另核对容量上限、坏网格、错盘或挂载失败时保留原快照与挂载。图块状态应用、战场内恢复、DOSBox 对照和其他平台待验。[地图网格](../fdps/data-formats.md#地图网格)。
- P4 预检按组查验 `MPL` 图块、`CEL` 帧索引和 `ATTR` 记录，第 0 组同时验证 `DTL` 对地图状态的引用及当前快照选中的后继图块。合成用例核对越界坐标，确认失败保留原快照、挂载和读取位置。[图块引用检查](../fdps/data-formats.md#地图网格)
- P4 Windows x64 独立 Release 19 项和双目标 Debug 定向 8 项 CTest 通过，图形用例的进程均已退出。三份本机存档和 30 个关卡的全零、全非零状态均通过生产预检，10 个输入文件的 SHA-256 一致。99 个安装 `CEL` 的 28,467 帧已复核 C 与 Python 像素摘要。战场内恢复、DOSBox 对照与其他平台待验。
- P0/P4 新增 `fdps_map_inspect`，按文件检查 `MAP` 模板范围和 `COD` 部署坐标。安装版及两盘归档共 189 对文件、5,970 条坐标的 C Release、C Debug 与独立 Python 结果一致。读档预检同时检查安装 `MAP` 和存档内元数据的模板范围，合成用例核对损坏记录时保留原快照和挂载。[MAP 与 COD 格式](../fdps/data-formats.md#map-元数据与-cod-坐标)
- P4 Windows x64 独立 Release 20 项和双目标 Debug 定向 9 项 CTest 通过，图形进程已退出。独立生产构建通过三份本机存档和 30 个常规关卡的复验，10 个输入文件的 SHA-256 一致。模板应用、游戏内恢复、DOSBox 对照与其他平台待验。
- P0/P4 核对 `FDETXT` 字模槽、片段偏移和控制字。新增 `fdps_text_inspect`，安装版及两盘归档的 198 个文本条目、5,248 个片段通过 C Release、C Debug 与独立 Python 的计数对照。读档预检用同一安装归档的字库校验文字片段。合成用例验证控制字缺参，以及字形越界时保留原快照和挂载。[FDETXT 字库与片段](../fdps/data-formats.md#fdetxt-字库与片段)
- P4 Windows x64 独立 Release 的 21 项 CTest 和双目标 Debug 的 12 项定向回归通过。独立生产构建通过三份本机存档和 30 个常规关卡的预检，10 个输入文件的 SHA-256 一致。对话呈现、游戏内恢复、DOSBox 对照和其他平台待验。
- P4 读档预检核对 `ICON.CEL` 的帧索引和活动单位引用、`FDE.PAL` 的 6 位分量及通用文字表 `FDETXT00.TXT`。`FDPS.EXE` 的图标读取入口按每组 12 帧寻址。独立 Python 检查确认安装库有 160 组，三份原版存档的 109 条活动单位引用均有效。[活动快照预检](../fdps/data-formats.md#活动快照预检)
- P4 Windows x64 独立 Release 的 21 项 CTest 和双目标 Debug 的 10 项定向回归通过，图形进程均已退出。合成用例覆盖不完整图标帧组、索引截断、非法分量和损坏的通用文字表，并核对拒绝越界单位后保留旧快照与挂载。独立生产构建通过三份原版存档和 30 个常规关卡的预检，10 个输入文件的 SHA-256 前后一致。战场内恢复、DOSBox 对照和其他平台待验。
- P5 核对九张外置数值表的定长记录和安装归档读取入口。新增 `fdps_tables_inspect`，支持直接检查 `PACK.VFS` 的 `DATA.VFS`。安装版与两盘共 27 个表条目、1,944 条记录通过 C Release、C Debug 与独立 Python 的计数和 CRC32 对照。两盘的 `ITEM.DAT` 相同，与安装版在 2 条记录中相差 9 字节。[外置数值表](../fdps/data-formats.md#外置数值表)
- P5 Windows x64 独立 Release 的 22 项 CTest 和双目标 Debug 的 12 项定向回归通过。合成用例覆盖缺表、缺整条记录、截断和子归档越界。两套构建复核安装目录 8 个 VFS 的 1,190 条顶层记录，生产构建通过三份存档和 30 个关卡的预检。原版输入的 SHA-256 核验前后一致。字段语义、跨表引用、DOSBox 对照和其他平台待验。
- P5 `fdps_tables_inspect --shops` 按 `ITEM.DAT` 的记录范围检查 `SHOP00.DAT` 至 `SHOP29.DAT`。安装版和两盘共 90 个条目、2,088 个有效物品引用和 1,152 个空槽通过 C Release、C Debug 与独立 Python 对照。7 个原版输入的 SHA-256 前后一致。[商店物品引用](../fdps/data-formats.md#商店物品引用)
- P5 Windows x64 独立 Release 的 8 项和双目标 Debug 的 9 项定向回归通过。损坏用例覆盖缺表、不足或超出 36 字节、物品表少一条记录及末槽越界。九表总览仍与独立 Python 检查逐表一致。其余字段与跨表引用、商店交互、DOSBox 对照和其他平台待验。
- P5 `fdps_tables_inspect --references` 核对初始职业和物品，以及 `FRILEVUP.DAT` 经 `GETMGTAB.DAT` 指向 `MAGICDAT.DAT` 的引用。安装版及两盘的 948 条引用通过 C Release、C Debug 与独立 Python 对照，6 个原版输入的 SHA-256 前后一致。[角色与法术引用](../fdps/data-formats.md#角色与法术引用)
- P5 Windows x64 独立 Release 的 8 项和双目标 Debug 的 9 项定向回归通过。合成用例覆盖无习得记录、空习得槽、初始装备与随身物品的空值差异、缺表和末行越界。九表总览及商店检查通过三份归档复验。转职表引用、游戏内习得与装备交互、DOSBox 对照和其他平台待验。
- P5 `fdps_tables_inspect --references` 继续检查转职目标角色、目标职业，以及敌方职业编号加一后对应的地形表行。安装版和两盘共 108 个转职槽及 273 条地形引用通过 C Release、C Debug 与独立 Python 对照。三份归档各有 8 个全零转职槽，6 个原版输入的 SHA-256 前后一致。[转职与敌方职业引用](../fdps/data-formats.md#转职与敌方职业引用)
- P5 Windows x64 独立 Release 全部 22 项和双目标 Debug 定向 9 项 CTest 通过，图形用例进程均已退出。合成用例覆盖末槽越界、敌方职业索引边界、缺少地形表、转职表截断和旧的六表输入。游戏内转职与地形行为、DOSBox 对照及其他平台待验。
- P4/P5 `fdps_tables_inspect --templates` 核对常规地图模板的角色编号、装备、随身物品和法术位图。安装版与两盘的 90 张地图共 4,176 个模板、8,763 条物品引用和 735 条法术引用通过 C Release、C Debug 与独立 Python 对照，7 个原版输入的 SHA-256 前后一致。每份归档另有 8 条非常规地图模板超出当前敌方表范围。[地图模板的数值表引用](../fdps/data-formats.md#地图模板的数值表引用)
- P4/P5 Windows x64 独立 Release 全部 22 项和双目标 Debug 定向 4 项 CTest 通过，图形用例进程均已退出。合成用例覆盖角色编号边界、装备和随身槽的空值规则、法术位图分段、缺表及地图模板截断。全归档的 189 对 `MAP`/`COD` 已重新对照。非常规地图的编号语义、游戏内模板应用、DOSBox 对照及其他平台待验。
- P4/P5 从原始 LE 重定位及 IDA 确认主线的 30 个分派入口。`fdps_events_inspect` 核对过场换图，安装版及两盘共 204 个脚本和 164 条引用通过 C Release、C Debug 与独立 Python 对照，10 个原版输入的 SHA-256 前后一致。三份归档都引用地图 `46`、`52`、`55`，两盘各有 3 条字面目标 `255` 缺少 `MAP`/`COD`。[过场脚本的换图引用](../fdps/data-formats.md#过场脚本的换图引用)
- P4/P5 Windows x64 独立 Release 全部 23 项和双目标 Debug 定向 5 项 CTest 通过，图形进程均已退出。测试覆盖变长指令、截断、缺失地图条目以及主线范围外存档拒绝时保留快照、挂载和读取位置。90 张常规地图的模板检查通过复验。8 条分组 `0` 模板所用的运行期属性、盘内目标 `255` 的来源、DOSBox 对照及其他平台待验。
- P0/P5 核对 CD1 安装文件和两盘内层 `FDE.EXE`。安装版三个脚本末条指令为停曲 `0x07 0xff`，两盘内层归档在同一偏移为换图 `0x11 0xff`。两份内层程序都将 `255` 原样传给地图文件名生成。7 个参照输入的 SHA-256 前后一致。[过场脚本的换图引用](../fdps/data-formats.md#过场脚本的换图引用)
- P0/P5 Windows x64 隔离运行 DOSBox-X，在初次载入数值表后核验九张表与安装 `MISC.VFS` 逐字节一致。敌方表末尾与 `PROMAP.DAT` 间隔 6 字节，邻接区的 60 字节通过独立复核。29 个原版文件与 6 个运行输入的摘要一致，进程正常退出。三个目标过场的实读地址和属性值待验。
- P0/P5 Windows x64 独立 Release 全部 23 项和双目标 Debug 定向 4 项 CTest 通过，图形用例进程均已退出。补充回归核对工具能区分带相同 `0xff` 参数的停曲与换图指令。其他平台待验。
- P0/P5 Windows x64 上通过新游戏进入隔离的 `ICON00.DAT` 换图用例。DOSBox-X 捕获地图 `46`、`52`、`55` 共 8 条模板的实读地址和属性写入，逐项通过独立原码对照。索引 91 至 96 使用敌方表后的 6 字节间隔及 `PROMAP.DAT`。WGC 确认菜单，后台输入与原版分支分别通过验证。48 个来源及运行输入的 SHA-256 一致，进程正常退出。Windows 独立 Release 构建及 23 项 CTest 通过，双目标 Debug 定向 4 项 CTest 通过。自然剧情、两盘内层程序和其他平台待验。[异常敌方索引的运行期取值](../fdps/data-formats.md#异常敌方索引的运行期取值)
- P0 新增 `tools/fdps/check_le.py`，两套解码一致解析安装版 `FDPS.EXE` 与 `FD.EXE` 共 9,308 条重定位记录。静态对象摘要与 IDA 一致，生成清单已核验。Windows x64 的 DOSBox-X 在首次写栈前取得两个 L0，443,757 字节全部一致。按原指令和 L0 数据独立重建栈写入后，两个 L1 的完整对象亦零差异。工具定向 18 项、注册的 `tool_regressions` 及原版 `FD2.EXE` 的 7,959 条重定位复核均通过。进程均已退出，其他平台待验。[装载与入口核验](../fdps/data-formats.md#dosbox-装载态与实际入口)
- P2 双盘工具新增 `--extract-data`。Windows x64 的两张参照盘生成 15 个数据文件和 36 首音轨。数据文件逐字节匹配镜像，产物通过盘号检查和全部音轨的离线解码。4 个 CUE/BIN 的 SHA-256 前后一致。工具定向 13 项和 Windows Debug 定向 3 项 CTest 通过。其他平台和 `oggenc` 待验。[双盘镜像工具](../fdps/cd-and-audio.md#从双盘镜像准备资源)
- P0 核对安装版与两盘内层程序的归档路径。11 个安装文件与 CD1 根目录副本一致，两盘 `PACK.VFS` 各有 5 个同名资源与安装版不同。CD2 `PACK1.VFS` 的 ARJ 目录、头部 CRC32 和镜像摘要通过验证。Windows x64 上，4 份程序的 1,352 条所采指令与独立 LE 装载字节一致。DOSBox-X 启动时打开的 `MISC.VFS` 和 `FIELD.VFS` 共 431 条目录记录与安装版逐字节一致。原始输入摘要一致，进程已清理，Debug 的 3 项定向 CTest 通过。其他平台待验。[归档读取路径](../fdps/data-formats.md#安装目录与光盘归档的读取路径)
- P0/P4 在 Windows x64 的 DOSBox-X 中用 CD2 原样存档走「继续」。先读取并核对 4 项安装资源，再在 CD1 读到盘号 `1` 并提示换盘。主机切换 CD2 后重读盘号 `2`，在原始关卡编号 26 返回恢复流程。WGC 核对 4 帧，进程均已清理。同一存档的 SDL 预检通过错盘拒绝及正确盘接纳，Debug 的 3 项定向 CTest 通过。手工槽、过关触发的换盘和其他平台待验。[继续时的盘号检查](../fdps/data-formats.md#活动快照的盘号检查)

- P0/P6 复核过关的两张分派表及 3,141 条原始指令。关卡 17 的胜利脚本先于编号更新，关卡 18 入口返回后检查 CD2。7 份原样存档均无编号 17 或 18 的可用条目。自然过关的运行期换盘及其他平台待验。[过关后的盘号检查](../fdps/data-formats.md#过关后的盘号检查)
- P0/P4 在 Windows x64 的 DOSBox-X 读入 `DEBUG.SAV` 手工槽 3，核对 12 页开场对话后实测 CD2 换到 CD1。程序重读 `PASS.DAT` 后返回关卡 1，18 个 WGC 检查点零差异，原始输入及隔离存档一致，进程已清理。Windows Debug 的 `fdps_disc`、`fdps_resume`、`fdps_events`、`fdps_wav` 和 `tool_regressions` 共 5 项通过。[手工槽的盘号检查](../fdps/data-formats.md#手工槽的盘号检查)
- P0 核对 `0x08` 过场 WAV 指令的归档路径和播放调用。安装版与两盘共 204 个原版脚本均无该指令，三份 `ICONANI.VFS` 均无 `.WAV` 条目。数字音效的 8 个 AIL 句柄、满载返回和播放参数顺序通过指令复核。[数字音效句柄分配](../fdps/cd-and-audio.md#数字音效句柄分配)
- P4 新增 `fdpssdl --check-slot`。校验手工槽和目标关卡的 `MAP`、`COD`、初始图块及角色图标，再核验目标光盘。Windows x64 Debug 与独立 Release 对 7 份原样存档完成 42 次槽位检查，18 个有效槽的字节范围与独立 Python 一致，12 个来源文件的 SHA-256 前后一致。Debug 定向 7 项和独立 Release 全部 23 项 CTest 通过，覆盖错盘和释放失败后的旧挂载及槽位数据保留。[手工槽预检](../fdps/data-formats.md#手工槽预检)
- P4/P6 制作关卡 17 和 18 的隔离手工槽副本。Windows x64 Debug 与独立 Release 均在实际安装资源上接受对应光盘并拒绝错盘。原版入场、战场存档和胜利条件的 2,950 条指令通过独立 LE 字节核对，Debug 的 5 项存档、换盘及工具回归通过。[关卡边界测试副本](../fdps/data-formats.md#关卡边界测试副本)
- P0/P4 在 Windows x64 的 DOSBox-X 从测试槽进入原版关卡 17，确认 33 页对话和 CD1 盘号，再从战场菜单保存第 1 回合。22,987 字节文件与原版写入缓冲区逐字节一致，手工槽字节保持一致。Debug 与独立 Release 均通过原版快照回读预检。42 个 WGC 检查点通过，60 个来源摘要一致，进程已清理。自然过关换盘和游戏内恢复待验。[关卡 17 的原版入场与战场存档](../fdps/data-formats.md#关卡-17-的原版入场与战场存档)
- P0/P4 使用原版写出的关卡 17 快照核对标题「继续」和战场内读档。两次恢复的单位、地图元数据、角色区、状态块及镜头坐标一致。取消读档保留移动后的光标，确认后回到存档位置。8 次安装归档实读、15 个 WGC 检查点以及 Windows Debug 的 6 项定向 CTest 均通过，59 个来源和运行输入的摘要一致，进程已清理。[关卡 17 的原版战场内读档](../fdps/data-formats.md#关卡-17-的原版战场内读档)
- P0/P6 用 15 条敌方离场标志构造受控残局，原版结束回合后写入胜利结果并进入关卡 18。Windows x64 的 DOSBox-X 核对 `WIN17.DAT`、`ICON18.DAT`、12 次安装归档读取及 35 个 WGC 检查点。换盘后 `PASS.DAT` 返回 `2\r\n`，MSCDEX 接受物理轨 07 的播放请求。SDL 离线解码同轨通过，`cdda_vorbis` CTest 通过，68 个来源摘要一致，进程已清理。[关卡 17 到 18 的受控过关换盘](../fdps/data-formats.md#关卡-17-到-18-的受控过关换盘)
- P4 活动快照预检一并交接恢复后的 `MPL` 图层和 `DTL` 网格。合成回归覆盖后继图块、细节编号清零、同盘重读、第二图层跨读取分块，以及资源或挂载检查失败时保留旧地形。Windows x64 的 Debug、Release 和独立 Python 对照 30 个常规关卡的 33 组地形及 4 份本机快照均一致，状态全开用例更新 304 格。独立生产构建通过 4 份快照和受控关卡 17 快照的预检。[地图网格](../fdps/data-formats.md#地图网格)
- P4 在 Windows x64 的 DOSBox-X 用受控关卡 17 快照核对地图状态应用。原版恢复前后的完整网格确认 9 个图块递增和 1 个非零 `DTL` 字节清零，与独立 Python 字节和两个 C 构建的网格摘要一致。4 个 WGC 检查点通过，61 个来源摘要一致，进程已清理。双目标 Debug 定向 10 项和独立 Release 全部 23 项 CTest 通过。SDL 战场内读档显示、自然过关及其他平台待验。[地图网格](../fdps/data-formats.md#地图网格)
- P4 活动快照预检重建单位图标索引并保留原始记录。关卡 17 存档副本的 28 个缓存槽置为 `0xff` 后，DOSBox-X 和两个 Windows 构建均得到 18 个共享槽。4 个 WGC 检查点通过，60 个来源摘要一致，进程正常退出。合成回归覆盖重复图标、96 个槽的预检容量、零活动单位和失败后保留旧索引。双目标 Debug 定向 10 项和独立 Release 全部 23 项 CTest 通过。[活动快照预检](../fdps/data-formats.md#活动快照预检)
- P4/P6 活动快照恢复支持准备、取消和确认。合成回归验证缺盘、坏归档、错盘与资源占用时保留候选、旧场景和离线播放进度，修复介质后可重试。Windows x64 用原版关卡 17 和 26 快照在同一进程完成 CD1 → CD2 → CD1，15 个来源摘要一致。双目标 Debug 定向 10 项和独立 Release 全部 23 项 CTest 通过。SDL 战场内读档入口、自然过关换盘及其他平台待验。[分步读档与跨盘提交](../fdps/data-formats.md#分步读档与跨盘提交)
- P4 增加活动快照从内存写入新文件的接口，并与合并命令共用编码逻辑。合成回归核对回合、光标、单位记录及地图状态的写回和保留字节。Windows x64 的 Debug、Release 与独立编码核对 6 份 22,987 字节文件，均通过生产构建预检。12 个输入摘要一致。双目标 Debug 定向 10 项和独立 Release 全部 23 项 CTest 通过。[从内存写入活动快照](../fdps/data-formats.md#从内存写入活动快照)
- P0/P6 在 Windows x64 的 DOSBox-X 完成原版战场内跨盘读档。关卡 17 的读档确认框取消后保留光标，换盘提示按 `Esc` 会再次读盘。盘号依次为 `1`、`1`、`2`，确认后进入关卡 26。8 次安装归档实读、17 个 WGC 检查点和 61 个来源摘要通过，进程正常退出。SDL 无窗口读回的 67 条单位记录和 21 个图标槽与原版取证一致。[原版战场内从 CD1 读档到 CD2](../fdps/data-formats.md#原版战场内从-cd1-读档到-cd2)
- P0/P4 增加手工槽的内存写入接口。原版从关卡 1 准备菜单保存到槽 1，确认角色区末尾的状态字、分、时、日、月及槽头写入范围。两个 Windows 构建从同一基底生成的文件均与原版的 22,987 字节逐字节一致，生产构建读回预检通过。1,109 条指令和 8 个调用目标匹配原版 LE。10 个 WGC 检查点和 59 个来源摘要通过，进程正常退出。双目标 Debug 定向 10 项和独立 Release 全部 23 项 CTest 通过。[从内存写入手工槽](../fdps/data-formats.md#从内存写入手工槽)
- P0/P4 支持活动快照和手工槽无基底首次保存。539 条原版指令通过独立 LE 核验。DOSBox-X 核对两条原版新建分支，共通过 19 个 WGC 检查点，两轮各 60 个来源摘要一致，进程正常退出。SDL 首次手工保存逐字节匹配原版，首次活动保存保留活动区和四个标记，并将未指定字节清零。生产预检、连续写入和并发首次发布均通过。双目标 Debug 定向 10 项和独立 Release 全部 23 项 CTest 通过。[首次保存](../fdps/data-formats.md#首次保存)
- P4 增加 `--update-save` 和内存存档写回接口。更新在文件锁内读取最新存档，只替换所选区域及校验和。Windows x64 双目标 Debug 定向 12 项、独立 Release 全部 23 项和 WSL Ubuntu 全部 15 项 CTest 通过。大小写不敏感的挂载按文件系统身份保护资源目录。8 次连续写回通过独立字节核对，其中 2 次与已归档的 DOSBox-X 输出完全一致。关卡 1、17、25 和 26 均通过读回预检，13 个来源摘要一致。[更新当前存档](../fdps/data-formats.md#更新当前存档)
- P0/P4 用 DOSBox-X 原版验证生产 Release 写回的两份活动快照。原版从 CD1 的关卡 17 入场，取消读档时保留光标。再次读档并换入 CD2 后恢复关卡 26。8 次归档读取、35 张 WGC 截图及 63 个来源摘要通过核对，进程正常退出。[更新当前存档](../fdps/data-formats.md#更新当前存档)
- P4 启动菜单新增活动存档页。读取、确认换盘、取消和失败重试通过 15 个合成 WGC 检查点。独立生产 Release 用原版关卡 17、26 存档副本通过 11 个 WGC 检查点，光标写回逐字节核对，12 个来源摘要一致。Windows 双目标 Debug 定向 9 项、独立 Release 全部 24 项和 WSL Ubuntu 无窗口 15 项 CTest 通过。SDL 战场内入口和自然过关换盘待验。[桌面活动存档页](../fdps/data-formats.md#桌面活动存档页)
- P4 桌面存档页接入三个手工槽的确认、取消、跨盘重试及槽位复制。合成窗口回归通过 23 个 WGC 检查点。独立生产 Release 使用两盘原版手工槽组成的存档副本通过 11 个 WGC 检查点，槽 2 写入槽 3 后的完整文件与独立编码一致，槽 3 和活动快照均通过读回。14 个来源摘要一致。Windows x64 Debug 定向 9 项、独立 Release 全部 24 项和 WSL Ubuntu 无窗口 15 项 CTest 通过。[桌面手工槽](../fdps/data-formats.md#桌面手工槽)
- P0/P6 在 Windows x64 的 DOSBox-X 从原版快照正常推进关卡 17 的两个回合。完成单位移动、待机和敌方阶段，第 3 回合最近敌我单位相距 1 格，15 名敌人仍在场。两个回合的原版存档均匹配写入缓冲区并通过 Debug 和独立 Release 读回预检。两轮共 36 个 WGC 检查点通过，来源摘要一致，进程正常退出。Debug 定向 7 项和 Release 定向 6 项 CTest 通过。[关卡 17 的原版自然回合](../fdps/data-formats.md#关卡-17-的原版自然回合)
- P0/P4/P5 在 Windows x64 的 DOSBox-X 中实测关卡 17 的普通攻击与保存条件。敌方编号 13 的生命从 392 降到 0，敌方在场数减至 14。行动后「保存」禁用，菜单按键保留原档。第 4 回合恢复保存，原版写入缓冲、离场状态和手工槽字节均通过核对，Debug 与独立 Release 通过读回预检。26 个 WGC 检查点与 61 个来源摘要一致，进程正常退出。[关卡 17 的原版普通攻击与保存条件](../fdps/data-formats.md#关卡-17-的原版普通攻击与保存条件)
- P0/P4/P6 在 Windows x64 的 DOSBox-X 中从关卡 17 第 4 回合继续作战。第 5 至第 7 回合原版各新增四名敌人，活动单位记录依次为 32、36 和 40 条。三个原版存档均通过独立字节核对，Debug 和独立 Release 的读回预检通过。第 7 回合剩三名敌人时结束回合，外层测试在下一次保存前达到时限并清理了进程。[关卡 17 的增援与连续战场存档](../fdps/data-formats.md#关卡-17-的增援与连续战场存档)
- P0/P4/P6 从原版第 7 回合存档续跑，确认第 8 回合第四批增援。活动单位增至 44 条，七名敌人在场。第 8 回合原版存档通过逐字节核对，以及 Debug 和独立 Release 读回预检。57 个 WGC 检查点与 62 个来源摘要通过，进程正常退出。Windows x64 的 Debug 定向 7 项和 Release 定向 6 项 CTest 通过。自然过关换盘和 SDL 战场内存取档待验。[关卡 17 的增援与连续战场存档](../fdps/data-formats.md#关卡-17-的增援与连续战场存档)
- P0/P4/P6 核对关卡 17 的增援表和自动结束回合分支。从第 8 回合继续并保存至第 13 回合，验证自动进入第 11 和第 12 回合，第 12 回合结束时无新增单位。第 13 回合存档有 60 条活动单位记录，剩一名敌人。第 9 至第 13 回合的原版存档通过字节核对与 Windows Debug、独立 Release 读回预检。Windows x64 的 Debug 定向 10 项和 Release 定向 9 项 CTest 通过。[关卡 17 的增援与连续战场存档](../fdps/data-formats.md#关卡-17-的增援与连续战场存档)
- P0/P6 从原版第 13 回合存档完成最后一击，验证关卡 17 自然胜利后换盘至关卡 18。`WIN17.DAT` 和 `ICON18.DAT` 的 25 页对话、12 次安装归档实读、CD1 换盘提示、CD2 盘号和物理轨 07 请求均通过。36 个 WGC 检查点与 62 个来源摘要一致，进程正常退出。SDL 战场内存取档、过关交接和其他平台待验。[关卡 17 到 18 的自然过关换盘](../fdps/data-formats.md#关卡-17-到-18-的自然过关换盘)
- P4/P6 接入内存快照交接，文件读档共用场景校验。取消、资源占用、重试和保留式写回均通过合成回归，原版关卡 17 和 26 的快照通过 Windows 双向交接，14 个来源摘要一致。Windows x64 Debug 定向 10 项、独立 Release 全部 24 项和 WSL Ubuntu 无窗口全部 15 项 CTest 通过。[从内存准备快照交接](../fdps/data-formats.md#从内存准备快照交接)
- P4 从已载入的活动快照打开战场状态页，并在当前场景保存或读取。合成回归通过 28 个 WGC 检查点，覆盖坏档拒绝、取消、错盘重试和跨盘返回。独立生产 Release 用原版关卡 17、26 的存档副本通过 15 个 WGC 检查点，写回与独立编码逐字节一致，13 个来源摘要一致。Windows x64 Debug 定向 10 项、独立 Release 全部 24 项和 WSL Ubuntu 无窗口全部 15 项 CTest 通过。[战场状态页的活动存档](../fdps/data-formats.md#战场状态页的活动存档)
- P1/P6 Windows x64 本地打包按实际目标选择源码和许可，分别核对 FDPS 的 188 个文件及 FD2 的 374 个文件，并从两份独立副本离线重建。FDPS 的启动脚本通过存档读取和错误退出码检查，重建程序通过 16 个 WGC 检查点及音轨试听。36 项打包工具回归及 `tool_regressions` 通过。[FDPS-SDL 本地包](../tools/windows-release.md#fdps-sdl-本地包)
- P1 接入 `fd_game_profile`。两套程序分别登记配置名、存档名、环境变量和必需文件，资源检查和输出保护共用这份描述。Windows x64 双目标 Debug 无窗口 56 项、FD2 原版资源副本 20 项、FDPS 独立 Release 24 项、WSL Ubuntu 无窗口 15 项及打包工具 36 项通过。两套 Windows Release 均从各自的白名单源码离线重建通过。[共用应用描述](../../src/common/game_profile.h)
- P1 将 SDL 设备、音源调度和 PCM 取证迁入 `fd_audio_core`，两套程序分别链接 FD2 固定 48 kHz 混音和 FDPS Vorbis 后端。Windows x64 双目标无窗口 56 项、FD2 原版资源 20 项、FDPS 独立版 24 项和打包工具 36 项通过。WSL Ubuntu 的 FD2 音频定向 8 项及 FDPS 无窗口 15 项通过。两套 Windows Release 离线重建成功。双盘六组 AFM/WAV 完成离线混音，FD2 与 DOSBox-X 的标题菜单各通过 5 个 WGC 按键检查点。[共用音频接口](../../src/common/audio/audio.h)
- P1 将 SDL 窗口事件处理和键位读写迁入 `fd_host_input`。FD2 登记虚拟键和手柄默认值，并由 `src/fd2/input.c` 管理 BIOS 按键队列。Windows x64 双目标 Debug 无窗口 57 项、FD2 Release 64 项（含 20 项原版资源用例）、FDPS 独立 Release 无窗口 20 项及 WGC 5 项通过。WSL Ubuntu 的 FD2 定向 7 项（含 Xvfb 窗口）与 FDPS 无窗口 16 项通过。Windows 打包工具 36 项通过，两套 Release 从各自的白名单源码离线重建通过。FD2 与 DOSBox-X 的标题菜单各通过 5 个 WGC 按键检查点。验收记录存于 `build/inputcore-20261202/`。[共用输入接口](../../src/common/input/)
- P4/P6 将 FDPS 存档页与战场状态页接入同一个会话。合成回归验证文件和内存快照的取消、占用后重试、跨盘提交及写回完整性。Windows x64 Debug 定向 4 项、FDPS 独立 Release 全部 25 项及 WSL Ubuntu 全部 16 项通过。发布工具 36 项通过，从 108 个白名单源码离线重建的 Release 用原版关卡 0、26 的存档副本通过 14 个 WGC 检查点。关卡 0 的写回文件与独立编码一致并通过读回，13 个原版来源摘要一致。战斗循环接入和自然过关换盘仍待验收，记录存于 `build/fdps-session-20261202/`。[会话存取档与换盘交接](../fdps/data-formats.md#会话存取档与换盘交接)
- P4 战场状态页增加可随光标滚动的格坐标视图，并显示恢复后的 `DTL` 格值。合成窗口回归通过 30 个 WGC 检查点，核对跨盘读档、边界和横纵滚动。离线重建的 Release 用原版关卡 0、26 的存档副本通过 14 个 WGC 检查点，网格尺寸、选中格及保存坐标与独立解析一致，13 个原版来源摘要一致。Windows x64 Debug 定向 5 项、FDPS 独立 Release 全部 25 项、WSL Ubuntu 无窗口 16 项及发布工具 36 项通过。验收记录存于 `build/fdps-grid-20261202/`。[战场状态页](../fdps/data-formats.md#战场状态页的活动存档)

- P1 完成 FD2 专属源码和两作专属测试的目录迁移，同步 CMake、Web 回归和 Windows 发布白名单。227 个迁移文件中 209 个逐字节一致，其余更新引用或构建路径。FD2 原有 64 个 CTest 名称全部保留。Windows x64 双目标 Debug 62 项和 FD2 独立 Release 64 项通过，其中 20 项使用原版资源。SDL 与 DOSBox-X 的标题流程各通过 6 个 WGC 检查点，22 项原版输入摘要一致。WSL 的 FD2、FDPS 无窗口回归分别通过 41、16 项，Web 资源和存档回归通过 2 项。发布工具回归通过 36 项，两作从各自的 297、108 个白名单文件离线重建成功。验收记录保存在 `build/fd2-layout-20261202/`。

- P0/P3 将只读原版资源扫描接入可选 CTest。安装目录与两盘共核对 10 个顶层 VFS、63 对安装版 MAP/COD、297 个 CEL 和 1,575 个 SAF，并检查存档头和两份 LE 程序。85,401 个 CEL 帧与全部 SAF 图块的 C 和独立 Python 校验值一致，15 个参照文件的 SHA-256 前后一致。错盘和缺目录均返回失败。Windows x64 独立 Release 全部 26 项、双目标 Debug 定向 2 项和 WSL 无窗口全部 17 项通过。日志保存在 `build/fdps-original-20261202/`。[FDPS 原版资源回归](../tools/README.md#fdps-原版资源回归)

- P4/P6 在读档确认页接入会话内的光盘目录选择。合成用例覆盖取消、错盘、占用、原挂载读取位置、目录写保护及替代目录音轨。Windows x64 独立 Release 26 项、双目标 Debug 定向 5 项、WSL Ubuntu 无窗口 16 项及发布工具 36 项通过。以 108 个白名单文件离线重建的 Release 用原版关卡 0、26 的存档副本通过 9 个 WGC 检查点，14 个来源摘要一致。退出存档会话后恢复使用启动配置。验收记录存于 `build/fdps-disc-picker-20261202/`。[分步读档与跨盘提交](../fdps/data-formats.md#分步读档与跨盘提交)

- P4 战场状态页显示在场单位和选中格的图块编号，支持点击格子及按 `PgUp`、`PgDn` 循环定位。合成回归通过 38 个 WGC 检查点，覆盖离场、卷屏、跨盘恢复和光标写回。以 108 个白名单文件离线重建的 Release 用原版关卡 0、26 的存档副本通过 11 个 WGC 检查点，单位位置与图块编号匹配独立解析，14 个来源摘要一致。Windows x64 独立 Release 26 项、双目标 Debug 定向 2 项、WSL Ubuntu 无窗口 16 项及发布工具 36 项通过。验收记录存于 `build/fdps-field-view-20261202/`。[战场状态页](../fdps/data-formats.md#战场状态页的活动存档)

- P4 战场状态页新增基于 `DTL` 四邻域的最短路线预览，使用独立的预览光标。合成回归通过 46 个 WGC 检查点，覆盖占位绕行、不可达目标、取消复位、跨盘恢复和保留式保存。以 108 个白名单文件离线重建的 Release 用原版关卡 0、26 的存档副本通过 8 个 WGC 检查点，两条路线均与独立计算一致，14 个来源摘要一致。Windows x64 独立 Release 26 项、双目标 Debug 定向 3 项、WSL Ubuntu 无窗口 16 项、ASan 与 UBSan 定向 1 项及发布工具 36 项通过。验收记录存于 `build/fdps-route-20261202/`。[路线预览](../fdps/data-formats.md#路线预览)

- P3/P4 在启动菜单接入「继续」。同盘直接打开活动快照的战场状态，跨盘先确认，可取消或选择目录重试。合成回归通过 54 个 WGC 检查点，含缺档返回、错盘重试和退出会话后恢复启动配置。以 108 个白名单文件离线重建的 Release 用原版关卡 0、26 的存档副本通过 7 个 WGC 检查点，14 个来源摘要一致。Windows x64 独立 Release 26 项（含原版资源扫描）、双目标 Debug 定向 3 项、WSL Ubuntu 无窗口 16 项及发布工具 36 项通过。本轮 DOSBox 运行对照与其他平台待验。验收记录存于 `build/fdps-continue-20261202/`。[桌面启动菜单](../fdps/data-formats.md#桌面启动菜单)

- P4 场景随图层交接四字节 `ATTR` 记录，战场状态页显示选中格恢复后的底层图块标志。合成回归覆盖后继图块、图层边界、错盘和资源占用后保留已加载属性。原版安装归档与 60 份受控快照完成 66 次图层检查，49,490 格的记录摘要与独立解析一致，覆盖 304 个恢复图块。离线重建的 Release 用关卡 0、26 的受控快照通过 6 个 WGC 检查点，14 个来源摘要一致。Windows x64 独立 Release 26 项、双目标 Debug 定向 3 项、WSL Ubuntu 无窗口 16 项、ASan 与 UBSan 定向 1 项及发布工具 36 项通过。本轮 DOSBox 运行对照与其他平台待验。验收记录存于 `build/fdps-terrain-attrs-20261202/`。[地图网格](../fdps/data-formats.md#地图网格)

- P4 根据活动单位记录显示「已行动」，在仍有在场单位带行动标志时暂停保存。56 个合成 WGC 检查点覆盖禁存、取消读档保留状态及跨盘恢复写入。用原版关卡 0、26 的存档副本构造受控状态后，离线重建的 Release 通过 8 个 WGC 检查点。禁存时原档字节一致且未创建写入锁，恢复后写回与独立编码逐字节一致，14 个来源摘要一致。安装目录与两盘附带的三份原版存档均符合保存条件。Windows x64 独立 Release 26 项、双目标 Debug 定向 3 项、WSL Ubuntu 无窗口 16 项、ASan 与 UBSan 定向 1 项及发布工具 36 项通过。本轮 DOSBox 运行对照与其他平台待验。验收记录存于 `build/fdps-save-gate-20261202/`。[战场状态页的活动存档](../fdps/data-formats.md#战场状态页的活动存档)

- P3/P6 新增 `--cd-fmv`，从验证通过的 CD1 或 CD2 自动播放 `FD1`、`FD2` 或 `END`。合成回归通过 10 个 WGC 检查点，覆盖片头交接、播完与跳过，并核对错盘、缺文件和取证写保护。两盘六组影片全部解码，共 5,574 帧，4 个 CUE/BIN 输入与 14 个解包文件的摘要一致。用 108 个白名单文件离线重建的 Release 实播 CD1 的 `FD2` 与 CD2 的 `END`，两个 WGC 检查点与离线帧样本一致。首次 `END` 取证在开头的单色画面结束前超时，延长等候后通过。Windows x64 独立 Release 26 项、双目标 Debug 定向 3 项、WSL Ubuntu 无窗口 16 项及发布工具 36 项通过。本轮 DOSBox 运行对照与其他平台待验。验收记录存于 `build/fdps-cd-fmv-20261202/`。[从光盘目录播放](../fdps/data-formats.md#从光盘目录播放)

- P4 战场状态页显示选中格恢复后的底层 CEL 图块。提交快照前用安装版 `FDE.PAL` 解码已引用的预览帧。合成回归核对透明区、不透明色号 `0` 和 `255`、地形状态变化、越界清空，以及坏帧拒绝后保留旧光盘和预览。56 个合成 WGC 检查点通过，其中 6 个核对预览像素。用 108 个白名单文件离线重建的 Release 通过 30 张常规地图的 60 次预检。关卡 0、26 的存档副本通过 7 个 WGC 检查点，4 个预览共 9,216 个像素与独立解码一致，14 个来源摘要一致。Windows x64 独立 Release 26 项、双目标 Debug 定向 3 项、WSL Ubuntu 无窗口 16 项、ASan 与 UBSan 定向 1 项及发布工具 36 项通过。本轮 DOSBox 运行对照及其他平台窗口测试待验。验收记录存于 `build/fdps-tile-preview-20261202/`。[战场状态页](../fdps/data-formats.md#战场状态页的活动存档)

- P4 战场状态页在可滚动格网显示底层地形与在场单位的静态图标。图标使用各 12 帧组的首帧，读档在提交换盘前准备图块与图标。56 个合成 WGC 检查点通过，其中 7 个核对格网像素，覆盖透明叠加、取消、跨盘和滚动。用 108 个白名单文件离线重建的 Release 通过 30 张常规地图的 60 次预检及 160 组图标的首帧检查。关卡 0、26 的存档副本通过 9 个 WGC 检查点，六个格网与四个图块预览共 996,576 个像素与独立解码一致，14 个来源摘要一致。Windows x64 独立 Release 26 项、双目标 Debug 定向 3 项、WSL Ubuntu 无窗口 16 项、ASan 与 UBSan 定向 1 项及发布工具 36 项通过。本轮 DOSBox 运行对照及其他平台窗口测试待验。验收记录存于 `build/fdps-scene-art-20261202/`。[战场状态页](../fdps/data-formats.md#战场状态页的活动存档)

- P4 路线预览以底层 `MPL` 和 `DTL` 的重叠区域为范围，在格子下沿标出可达格。光标仍可浏览完整 `DTL`。合成窗口通过 58 个 WGC 检查点，其中 8 个核对可达标记，覆盖占用格、越界目标、取消和跨盘。载入 30 张原版地图并在内存设置占用格，逐格核对 116,990 个坐标，验证路线不会绕入地图边缘的空区。用 108 个白名单文件离线重建的 Release 读取关卡 0、26 的存档副本，通过 13 个 WGC 检查点。10 张格网的 1,645,600 个像素与独立计算一致，14 个来源摘要一致。Windows x64 独立 Release 26 项、双目标 Debug 定向 3 项、WSL Ubuntu 无窗口 16 项、ASan 与 UBSan 定向 1 项及发布工具 36 项通过。本轮 DOSBox 运行对照及其他平台窗口测试待验。验收记录存于 `build/fdps-route-bounds-20261202/`。[路线预览](../fdps/data-formats.md#路线预览)

- P4 路线预览读取活动单位的职业和移动力，并用安装版 `PROMAP.DAT` 和恢复后的 `ATTR` 计算最低耗费。界面用 `MOV` 显示已用点数和总移动力。用本地 IDA 数据库确认了存档字段、行索引和地形类别的取值指令，原程序和数据库各自的摘要前后一致。30 张原版地图的两种地形状态及 40 个职业共完成 2,400 次交叉核验，覆盖 1,599,600 格。合成窗口通过 59 个 WGC 检查点。用 108 个白名单文件离线重建的 Release 读取关卡 0、26 的存档副本，通过 15 个 WGC 检查点，12 张格网共 1,974,720 个像素与独立计算一致，14 个来源摘要一致。Windows x64 独立 Release 26 项、双目标 Debug 定向 3 项、WSL Ubuntu 无窗口 16 项、ASan 与 UBSan 定向 1 项及发布工具 36 项通过。本轮 DOSBox 运行对照及其他平台窗口测试待验。验收记录存于 `build/fdps-route-costs-20261202/`，指令记录存于 `tools/ida-out/fdps/move-preview-20261202-0916/`。[路线预览](../fdps/data-formats.md#路线预览)

- P4 路线预览显示同阵营可经过格和控制区停留格，对方占用格阻挡路线。原版指令的 4 个范围共 2,363 个字节与独立生成的重定位 LE 镜像一致。30 张地图、两种地形状态和 40 个职业共做 2,400 次交叉核验，覆盖 1,599,600 格，其中 1,720 格仅可经过，4,822 格属于控制区停留格。合成窗口通过 60 个 WGC 检查点。用 108 个白名单文件离线重建的 Release 读取关卡 0、26 的受控存档副本，通过 15 个 WGC 检查点，12 张格网共 1,974,720 个像素与独立计算一致，14 个来源摘要一致。Windows x64 独立 Release 26 项、双目标 Debug 定向 3 项、WSL Ubuntu 无窗口 16 项、ASan 与 UBSan 定向 1 项及发布工具 36 项通过。本轮 DOSBox 运行对照及其他平台窗口测试待验。验收记录存于 `build/fdps-route-occupancy-20261202/`，指令记录存于 `tools/ida-out/fdps/route-occupancy-20261202-0924/`。[路线预览](../fdps/data-formats.md#路线预览)

- P4/P6 活动快照确认页显示目标关卡与回合。战场状态页读档成功后直接显示新格网，取消或失败后可恢复原路线，保存使用快照光标。DOSBox-X 从关卡 17 第 13 回合自然过关，换入 CD2 并保存关卡 18 第 1 回合。原版写入的 22,987 字节与写入缓冲区一致，43 个窗口检查点和 63 个来源摘要通过。用 108 个白名单文件离线重建的 Release 读回两份原版存档，覆盖取消、错盘、重试及候选冻结。9 个 WGC 检查点和 16 个来源摘要通过，两张格网共 329,120 个像素与独立解码一致。首次合成窗口用例完成 62 个检查点后触及 70 秒进程时限，调整为 90 秒后复测通过。Windows x64 独立 Release 26 项、双目标 Debug 定向 3 项、WSL Ubuntu 无窗口 16 项、ASan 与 UBSan 定向 1 项及发布工具 36 项通过。其他平台窗口测试待验。验收记录存于 `build/fdps-field-handoff-20261202/`，原版存档取证存于 `tools/ida-out/fdps/stage17-entry-20261202-audit/natural-battle-victory-save-20261202/`。[关卡 18 的入场存档与 SDL 读回](../fdps/data-formats.md#关卡-18-的入场存档与-sdl-读回)

- P3/P5 FDPS WAV 音效最多同时播放八条，满载时保留在播音源。合成回归核对第九条请求被拒绝、通道在自然结束后复用，以及停止音效时音乐继续播放。安装版和两盘各 12 个 WAV 的对应摘要一致。Windows x64 与 WSL Ubuntu 的原版资源回归各核对 2,560,581 个 48 kHz 双声道帧和 36 个结尾静音帧，15 个输入摘要在测试前后一致。Windows 独立 Release 26 项、双目标 Debug 音频定向 8 项、WSL Ubuntu 无窗口 17 项、ASan 与 UBSan 定向 2 项及发布工具 36 项通过。用 108 个白名单文件离线重建 Release。DOSBox 实时音效和其他平台窗口测试待验。验收记录存于 `build/fdps-wav-voices-20261202/`。[数字音效容器](../fdps/cd-and-audio.md#数字音效容器)

- P3/P5 WAV 从已校验的 VFS 条目提交给混音器。合成回归覆盖缺项、截断、无效 RIFF 和通道满载，验证读取位置恢复以及关闭归档后继续播放。Windows x64 和 WSL Ubuntu 均由 C 版 VFS 直接读取安装版与两盘的 36 个 WAV 条目，每个平台核对 2,560,581 个 48 kHz 双声道帧和 36 个结尾静音帧。15 个参照文件的 SHA-256 前后一致。Windows 独立 Release 26 项、双目标 Debug 定向 5 项、WSL Ubuntu 无窗口 17 项、ASan 与 UBSan 定向 2 项及发布工具 36 项通过。ASan 与 UBSan 还通过了同一批归档样本的逐帧核对。用 108 个白名单文件离线重建 Release。DOSBox 实时音效对照和其他平台窗口验证待验。验收记录存于 `build/fdps-wav-vfs-20261202/`。[归档音效读取](../fdps/cd-and-audio.md#归档音效读取)

- P3/P5 归档 WAV 支持按介质与条目名取样。合成用例用不同样本核对安装目录、CD1 和替换后的 CD2，覆盖缺项、坏样本、错盘、释放失败和重试。关闭归档后，新旧盘的已提交样本可同时播放。Windows x64 和 WSL Ubuntu 各核对 36 个条目、2,560,581 个 48 kHz 双声道帧和 36 个结尾静音帧，15 个参照文件的 SHA-256 前后一致。Windows 独立 Release 26 项、双目标 Debug 定向 6 项、WSL 无窗口 17 项、ASan 与 UBSan 定向 3 项及发布工具 36 项通过。ASan 与 UBSan 也通过了全部 36 个条目的逐帧核对。使用 108 个白名单文件离线重建 Release。DOSBox 实时音效对照及其他平台窗口测试待验。验收记录存于 `build/fdps-misc-wav-20261202/`。[归档音效读取](../fdps/cd-and-audio.md#归档音效读取)

- P3 桌面试听的 `F3` 和 `F4` 分别从安装目录及当前挂载盘播放 `BEEP.WAV`，`Delete` 同时停止音轨和音效。Windows 合成介质回归通过 11 个音效 WGC 检查点，核对了 338,532 个 48 kHz 双声道应用混音帧，覆盖无盘试听、错盘重试、换盘叠播、停止和坏样本。早期窗口用例曾在保存设置时超时，增加选中状态核验后通过复测。用 108 个白名单文件离线重建的 Release 从本机安装归档和两张参照盘通过 6 个 WGC 检查点，三份归档摘要前后一致。Windows 独立 Release 26 项、双目标 Debug 定向 6 项、WSL 无窗口 17 项及发布工具 36 项通过。DOSBox 实时音效对照及其他平台窗口测试待验。验收记录存于 `build/fdps-wav-preview-20261202/`。[桌面试听与换盘](../fdps/cd-and-audio.md#桌面试听与换盘)

- P3/P4/P6 Linux 新增 `fdps_desktop_window`。WSL Ubuntu 的独立 Xvfb 用例通过 16 个窗口检查点，核对了 16,516 个 48 kHz 双声道应用混音帧和实际写出的 22,987 字节存档。用例覆盖安装与光盘音效、换盘叠播、停止、光标写回、取消读取、错盘和重试后恢复原候选。8 个夹具来源的 SHA-256 前后一致，两次应用进程均正常退出。首轮读档夹具覆盖了调色板，将条目合并后复测通过。WSL 独立 Release 18 项、双目标原生窗口定向 2 项和 Windows 独立 Release 26 项通过。模拟缺少 `xdotool` 时，常规配置跳过该用例，要求图形测试的配置报错。108 个发布白名单文件的摘要与上一轮一致。DOSBox 运行时对照和其他桌面平台待验。验收记录存于 `build/fdps-linux-desktop-20261202/`。[Linux FDPS 桌面窗口](../tools/gui-testing.md#fdps-桌面窗口)

- P3/P5 已核对安装版的 6 个 WAV 提交调用、49 个基础音效调用及 2 个全部停止调用。安装版和两盘的 `FIGHT.VFS` 各含 116 段 SAF PCM 和 123 处帧引用。独立 LE 重定位复核 12,657 条指令及 72 个调用点，7 个输入摘要前后一致。SDL 支持直接提交单声道 8 位 PCM，以及按播放编号停止单条音效。回归覆盖坏输入、满载、自然结束、通道复用、换盘后停止旧样本和音乐续播。Windows Release 首轮 26 项通过，增加 PCM 入口后 6 项直接相关用例通过，含 WGC 和原版资源只读回归。WSL Ubuntu 独立 Release 18 项、双目标定向 12 项及 ASan 与 UBSan 定向 3 项通过。DOSBox 实时音效对照和其他平台待验。取证与验收记录存于 `tools/ida-out/fdps/sfx-callers-20261202-audit/`。[WAV 与 SAF 的播放调用](../fdps/cd-and-audio.md#wav-与-saf-的播放调用)

- P3/P5 SAF 帧可按已校验的样本索引提交 PCM，与 WAV 共用八路混音。合成回归覆盖静音帧、越界、立体声拒绝、满载、释放输入缓冲区后续播和指定音效停止。Windows x64 与 WSL Ubuntu 的原版资源回归各核对安装版及两盘的 369 个 SAF 帧引用、14,112,807 个 48 kHz 双声道 PCM 帧和 369 个结尾静音帧。15 个参照文件的 SHA-256 前后一致。Windows Release 定向 7 项通过，含 WGC 窗口。WSL 独立 Release 18 项、双目标定向 13 项、ASan 与 UBSan 定向 3 项及 Windows 发布工具 36 项通过。战斗循环内的触发时序、DOSBox 实时音效和其他平台待验。验收记录存于 `build/fdps-saf-audio-20261202/`。[WAV 与 SAF 的播放调用](../fdps/cd-and-audio.md#wav-与-saf-的播放调用)

- P5 SAF 音效按进入帧提交。重复当前帧与跳过的帧均无新音效，满载时该帧的请求只尝试一次。结束或跳过动画时，同一采样边界停止该段音效，其他动画、普通音效和音乐续播。独立 LE 复核了原版的 75 个 SAF 绘制调用及音效分支，共 610 条指令。合成回归覆盖重绘、跳帧、静音、满载、非法帧、分组关闭和重开。Windows x64 与 WSL Ubuntu 各对 369 个原版 SAF 帧引用重复提交，再比对 14,112,807 个双声道帧及 369 个结尾静音帧，15 个参照文件的 SHA-256 前后一致。Windows Release 定向 8 项、WSL 独立 Release 18 项、双目标定向 13 项及 ASan 与 UBSan 定向 3 项通过。战斗流程接线、DOSBox 实时对照及其他平台待验。验收记录存于 `build/fdps-saf-cues-20261202/`，指令记录存于 `tools/ida-out/fdps/saf-draw-audio-20261202-audit/`。[帧推进与停播](../fdps/cd-and-audio.md#帧推进与停播)

- P5 SAF 播放接口按调用方指定的帧率和混音采样时钟推进。合成用例逐帧核对图块像素和 PCM，覆盖分数帧边界、重复轮询、逾期跳帧、到期、提前结束和时钟错误。Windows x64 Release 定向 8 项通过，含两个 WGC 窗口用例。WSL Ubuntu 独立 Release 18 项通过，含 16 个 X11 窗口检查点。双目标定向 11 项、ASan 与 UBSan 定向 3 项、Windows 发布工具 36 项通过。两平台的只读回归各核对 369 个原版 SAF 帧引用与 14,112,807 个双声道 PCM 帧，15 个参照文件的 SHA-256 前后一致。110 个白名单源文件离线重建 Release 通过，图形进程已清理。战斗循环接线、DOSBox 实际触发时序和其他平台待验。验收记录存于 `build/fdps-saf-playback-20261202/`。[帧推进与停播](../fdps/cd-and-audio.md#帧推进与停播)

- P5 SAF 普通图层可按帧内图层顺序叠画到索引色画布，覆盖四边裁切、透明位置、隔点指令和合法色号 `0`、`255`。同步播放回归用合成接口核对帧切换。4,096 组合成画布与独立像素结果一致。含模式 1 的帧返回明确错误并保留画布。安装目录和两盘各有 559 帧使用模式 1。Windows x64 独立 Release 26 项、WSL Ubuntu 独立 Release 18 项、双目标定向 12 项和 ASan 与 UBSan 定向 5 项通过。两平台各复核 687,734 个 SAF 图块与 85,401 个 CEL 帧的 C 和 Python 解码校验值，15 个参照文件的 SHA-256 前后一致。110 个白名单源文件离线重建通过，图形进程已清理。模式 1 绘制、战斗接线、DOSBox 对照和其他平台待验。验收记录存于 `build/fdps-saf-blit-20261202/`。[SAF 普通图层合成](../fdps/data-formats.md#saf-普通图层合成)

- P5 SAF 模式 1 已接入图层合成。调用方从场景 6 位 RGB 调色板生成最近色表，图块与底色按帧参数混合，裁切及透明位置沿用普通绘制规则。缺少调色板时保留画布。独立 LE 复核 1,438 条指令、4,646 字节和 18 项加权系数。用两份原版调色板及一份合成调色板执行原指令，各核对 4,096 项最近色和 4,608 个加权颜色，合计 3,342,336 个色号组合和 102 个完整及裁切 RLE 用例与 C 输出一致。四份原版缓存与生成表逐字节一致，7 个取证输入的 SHA-256 前后一致。Windows x64 Release 定向 10 项、WSL Ubuntu 独立 Release 18 项、双目标定向 12 项、ASan 与 UBSan 定向 5 项通过，含 Windows WGC 及 Linux X11 窗口用例。110 个白名单源文件离线重建通过。战斗流程接线、DOSBox 场景对照及其他平台待验。回归记录存于 `build/fdps-saf-mode1-20261202/`，原指令记录存于 `tools/ida-out/fdps/saf-mode1-20261202-audit/`。[SAF 索引色混合](../fdps/data-formats.md#saf-索引色混合)

- P4 战场状态页可提交移动并待机或原地待机。会话在确认时复核路线，失败时保留场景与预览。回合交接接口递增回合号并清除有效活动记录的行动位，保存结果与独立编码逐字节一致。合成窗口通过 66 个 WGC 和 19 个 X11 检查点，其中 7 个覆盖待机流程。原版 LE 核对 86 条指令及 270 字节，执行 24 组命令资格、256 种标志值和 255 个回合号。Windows x64 独立 Release 26 项和 WSL Ubuntu Release 18 项分批通过，ASan 与 UBSan 定向 1 项通过。战斗动画、对方阶段、SDL 自然过关换盘、DOSBox 场景对照及其他平台待验。验收记录存于 `build/fdps-action-20261202/`。[移动、待机与回合交接](../fdps/data-formats.md#移动待机与回合交接)

- P4 已确认的移动沿路线播放单位图标和阵营标记，格网视图跟随演出位置。确认时提交待机结果，播放中可跳到终点或关闭窗口。Windows 合成窗口通过 66 个 WGC 检查点及 14 帧连续取证，逐帧核对图标和标记的 11 个中间位置。WSL Ubuntu 通过 23 个 X11 检查点，覆盖跳过、演出期间的存档输入、关闭与存档字节核对。Windows x64 Release 26 项和 WSL Ubuntu Release 18 项分批通过。ASan 与 UBSan 的会话和 X11 定向回归通过，X11 复测仅抑制 SDL 的 `X11_InitKeyboard` 和 `GetGlobalContentScale` 泄漏栈。SAF 战斗演出、对方行动、SDL 自然过关换盘、DOSBox 场景对照及其他平台待验。验收记录存于 `build/fdps-movement-20261202/`。[移动、待机与回合交接](../fdps/data-formats.md#移动待机与回合交接)

- P4/P5 载入活动快照后首次打开战场，可播放安装归档的 SAF 入场片段。独立 LE 重定位核对 241 条指令、808 字节。安装归档和两盘的 `PLYPHASE.SAF` 摘要一致。Windows 合成窗口通过 68 个 WGC 检查点，另从 43 帧连续取证核对普通图层、混色与返回格网。用本机安装资源和关卡 0 存档副本捕获到全部 35 帧入场画面，9 个来源摘要一致。WSL Ubuntu 合成窗口通过 37 个 X11 检查点，核对自然播完、跳过、关闭、截断片段及混音尾部静音。Windows x64 Release 26 项和 WSL Ubuntu Release 18 项分批通过。ASan 与 UBSan 定向 4 项通过，X11 使用已有的两个 SDL 初始化泄漏抑制项。图形进程均已清理。攻击演出、对方行动、SDL 自然过关换盘、DOSBox 节拍对照及其他平台待验。验收记录存于 `build/fdps-phase-saf-20261202/`。[活动快照的 SAF 入场](../fdps/data-formats.md#活动快照的-saf-入场)

- P5 新增 `--battle-saf`，可按参数顺序预览 `FIGACT.VFS` 和 `FIGHT.VFS` 的片段。片段共用采样时间轴，换段时释放上一段的音效。合成回归核对三段的累积时长、跨段追赶及音乐和普通音效续播。Windows 合成窗口捕获 50 帧，逐像素对应 4 个检查画面，两组 PCM 按序播放。用本机两个归档捕获的 45 帧均与独立 Python 解码一致，三份来源归档摘要一致。WSL Ubuntu 通过全部 18 项 CTest，调色板改用 `FIGHT.PAL` 后定向复测 4 项通过，窗口共 42 个 X11 检查点。Windows Release 定向 7 项、ASan 与 UBSan 定向 4 项通过，X11 沿用已有的 SDL 初始化泄漏抑制。窗口已清理。战场攻击触发、对方行动、SDL 自然过关换盘、DOSBox 演出节拍及其他平台待验。记录存于 `build/fdps-battle-saf-20261202/`。[战斗 SAF 连续预览](../fdps/data-formats.md#战斗-saf-连续预览)

- P5 在战场状态页从预定落点选敌并播放攻击方的 SAF。目标和演出只修改预览状态。取消读档时保留路线与目标，读档成功后清除。独立 LE 检查核对 196 条指令、540 字节。关卡 17 第 3 回合存档副本实测得到 `[13, 20]`，与已归档的 DOSBox-X 目标列表一致。Windows 合成用例通过 7 个 WGC 检查点，连续采集命中 20 帧预期的 SAF 图像。用本机安装归档播放 `ACT019.SAF` 时捕获 22 个不同画面，10 个来源摘要一致。Windows Release 定向 8 项、WSL Ubuntu Release 全部 18 项、ASan 与 UBSan 定向 2 项通过。X11 沿用已有的 SDL 初始化泄漏抑制，图形进程已清理。攻击结算、反击、对方行动、SDL 自然过关换盘和其他平台待推进，DOSBox 演出节拍待对照。记录存于 `build/fdps-target-preview-20261202/`。[攻击目标与动作预览](../fdps/data-formats.md#攻击目标与动作预览)

- P5 会话可一次提交规则层给出的攻击与反击伤害、归零时的离场位、落点和行动位。合成回归覆盖无伤、非致命攻防、两种致命结算、取消、读档待确认、过期路线与射程、无效结果和重复提交。回合交接后的 22,987 字节存档与独立 Python 编码一致。战场显示当前单位的生命值，Windows WGC 和 Linux X11 均核对切换目标时的数值。Windows Release 定向 6 项、WSL Ubuntu Release 定向 5 项、ASan 与 UBSan 定向 4 项通过。独立检查了第 17 关的两份原版存档与四份历史 DOSBox-X 转储，核对 28 条活动记录和双方生命值，6 个来源摘要一致。本轮原版对照使用既有转储。规则调用、反击演出、对方行动、自然过关换盘和其他平台待推进。记录存于 `build/fdps-attack-commit-20261202/`。[攻击结果提交](../fdps/data-formats.md#攻击结果提交)

- P5 战场 `F7` 预览与会话结算共用路线和目标复核。防守方武器覆盖落点时，两段 SAF 按攻击、反击顺序播放。Windows 合成用例通过 8 个 WGC 检查点，核对 20 个攻击帧、24 个反击帧及无效反击 SAF 的拒绝。WSL Ubuntu 通过 52 个 X11 检查点，确认重复输入、反击取消以及两段音效按采样顺序播放。用本机安装资源和第 17 关存档副本实测，目标 13 播放 22 个攻击帧，目标 20 依次播放 22 个攻击帧和 15 个反击帧，9 个来源摘要一致。Windows Release 定向 7 项、WSL Ubuntu Release 定向 5 项、ASan 与 UBSan 定向 5 项通过。X11 沿用既有 SDL 初始化抑制，图形进程已清理。实际战斗规则调用、结算驱动的反击、对方行动、自然过关换盘及 DOSBox 演出节拍待验。记录存于 `build/fdps-counter-preview-20261202/`。[攻击目标与动作预览](../fdps/data-formats.md#攻击目标与动作预览)

- P4/P5 战场状态页接通 `F8` 回合交接。仅在在场单位均已行动、有己方单位在场且回合号未到上限时开放。一次提交回合递增并清除行动位，复用 SAF 阶段演出。可跳过演出，也可在片段缺失或损坏后返回已提交的回合。显式保存的 22,987 字节活动快照与独立编码一致。Windows x64 Release 定向 6 项通过，回合交接有 6 个 WGC 检查点和 40 帧 SAF 命中。WSL Ubuntu Release 与 ASan、UBSan 各通过 5 项，窗口回归各有 59 个 X11 检查点。X11 的泄漏检查沿用两处 SDL 初始化抑制。只读 LE 复核覆盖 86 条指令和 255 次回合递增，原版程序摘要一致。本轮窗口取证使用合成资源。实际战斗规则、对方行动、自然过关换盘、DOSBox 场景对照和其他平台待验。日志存于 `build/fdps-round-handoff-20261202/`。[移动、待机与回合交接](../fdps/data-formats.md#移动待机与回合交接)

- P6 修复 CD1 → CD2 → CD1 读档后返回菜单时的静音。返回菜单时根据挂载盘与实际播放状态恢复 CD1 的 02 号音轨。合成回归通过 17 个 WGC 检查点，采集 473,601 个 48 kHz 双声道应用混音帧，核对循环、取消待确认的读档、换盘后停播和返回菜单后恢复播放。18 个介质文件摘要一致。Windows x64 Release 通过 16 项，WSL Ubuntu Release 通过 15 项，两者均包含原版资源只读检查。ASan 与 UBSan 定向 5 项通过，X11 沿用两处 SDL 初始化泄漏抑制。图形测试进程已退出。本轮使用读档触发换盘，战斗过关触发与 DOSBox 音频对照待验。日志存于 `build/fdps-menu-disc-return-20261202/`。[启动菜单音轨](../fdps/cd-and-audio.md#启动菜单音轨)

- P5 攻防提交可返回双方图标编号和结算确定的反击状态，覆盖零伤害反击、未反击及致命结果。会话接收当前关卡和回合的显式敌方指令，复用地形、阵营、射程及攻防提交检查。合成回归验证敌方移动后攻击和待机、过期及重复指令、阻挡、读档和预览冲突。交接下一回合后，22,987 字节活动存档与独立编码一致。Windows x64 Release 定向 6 项、WSL Ubuntu Release 和 ASan、UBSan 各定向 5 项通过，含 WGC／X11 预览回归。X11 沿用两处 SDL 初始化泄漏抑制。只读复核了归档中的 28 条活动记录及双方生命字段，并核对 86 条 LE 指令的行动位和回合行为。桌面战斗规则调用、实际结算演出、敌方调度、自然过关换盘及 DOSBox 运行验收待推进。日志存于 `build/fdps-attack-animation-result-20261202/`。[攻击结果与敌方指令](../fdps/data-formats.md#攻击结果提交)

- P5 桌面战场可接收调用方提供的结算函数和敌方指令。先提交落点、生命值和行动位，再播放结果对应的演出。演出失败会保留已提交状态并暂停敌方阶段，重试时从当前快照继续。Windows 合成用例通过 22 个 WGC 检查点，两份 22,987 字节回合存档与独立编码一致。WSL Ubuntu Release 和 ASan、UBSan 构建各通过 66 个 X11 检查点，同样核对了失败后重试的存档。检测器复测在独立 Xvfb 中关闭客户端之间的显示重置，沿用两处 SDL 初始化泄漏抑制。Windows x64 独立 Release 29 项通过，其中原版资源只读检查的 15 个输入摘要一致。WSL Ubuntu Release 通过 17 项，本轮原版资源检查在 Windows 执行。发布工具 36 项通过，112 个白名单文件可离线重建，重建产物通过第 17 关第 6 回合合成活动快照预检。发行入口提供战场预览，实际规则绑定、自然过关换盘、DOSBox 场景对照和其他平台待推进。日志存于 `build/fdps-desktop-battle-rules-20261202/`。[攻击结果与敌方指令](../fdps/data-formats.md#攻击结果提交)

- P5/P6 桌面战斗循环在行动或回合提交、演出结束后接收下一关候选。同盘直接入场，跨盘复用光盘校验、确认和重试。取消后回到已结算的战场，按 `F8` 可继续过关。合成最后一击触发关卡 17 → 18 跨盘及 18 → 27 同盘推进。Windows 通过 41 个 WGC 检查点，四份 22,987 字节存档与独立编码一致。同盘首轮的候选使用了故意损坏的关卡 26 地图，预检拒绝后用有效合成地图复测通过。WSL Ubuntu Release 和 ASan、UBSan 各通过 76 个 X11 检查点，核对跨盘重试和下一关存档。Windows Release 定向 8 项、WSL Ubuntu Release 17 项及检测器定向 5 项通过。检测器沿用两处 SDL 初始化泄漏抑制。Windows 原版资源只读核验的 15 个输入摘要一致。112 个白名单文件通过离线重建，两个过关存档均通过读回预检。发行入口的战斗规则、过关剧情和曲目触发待接入，DOSBox 场景对照及其他平台待验。日志存于 `build/fdps-stage-handoff-20261202/`。[过关交接](../fdps/data-formats.md#过关交接)

- P5/P6 战场入场可按已提交的快照选择当前盘曲目。合成回归验证错盘和取消期间旧曲持续循环、换盘确认后播放新曲、同盘换曲、缺轨时保留战斗音效，以及返回菜单后恢复 CD1 的 02 号音轨。Windows x64 Release 定向 8 项通过，战场用例通过 45 个 WGC 检查点，四份 22,987 字节存档与独立编码一致。WSL Ubuntu Release 17 项及 ASan、UBSan 定向 6 项通过，两个构建的窗口用例均通过 77 个 X11 检查点。检测器沿用两处 SDL 初始化泄漏抑制。Windows 原版资源只读核验的 15 个输入摘要一致。112 个白名单文件通过离线重建，重建产物可预检第 18 关合成活动快照。发行入口的战斗规则、过关剧情、曲目绑定和阵营阶段选曲待接入，DOSBox 运行对照及其他平台待验。日志存于 `build/fdps-stage-music-20261202/`。[战场入场曲目](../fdps/cd-and-audio.md#战场入场曲目)

- P5/P6 桌面战场可在敌方阶段开始和新回合提交后按快照选择曲目。合成用例核对同曲交接、演出资源损坏后 `F8` 重试的续播，以及提交新回合后切回玩家曲目。Windows x64 Release 定向 8 项通过，战场用例通过 45 个 WGC 检查点，四份活动存档与独立编码逐字节一致。WSL Ubuntu Release 17 项及 ASan、UBSan 定向 3 项通过，两次窗口回归各有 78 个 X11 检查点。检测器沿用两处 SDL 初始化泄漏抑制。Windows 原版资源只读核验的 15 个输入摘要一致。112 个白名单文件通过离线重建，重建产物可预检第 18 关合成活动快照。发行入口的战斗规则、过关剧情和正式曲目绑定仍待接入，DOSBox 运行对照和其他平台待验。日志存于 `build/fdps-phase-music-20261202/`。[阵营阶段曲目](../fdps/cd-and-audio.md#阵营阶段曲目)

- P5/P6 过关候选通过预检后，桌面战场可播放调用方从安装归档选择的 SAF 片段。演出播完或跳过后才交接，错盘和取消后的重试沿用本次演出结果。片段缺失时保留已结算战场，修复后可重试。Windows x64 Release 定向 8 项通过，战场用例通过 48 个 WGC 检查点和四份逐字节一致的存档。跨盘片段完整播完，同盘修复后按「继续过关」并跳过片段，两者的片段音效各播放一次。WSL Ubuntu Release 17 项和 ASan、UBSan 定向 4 项通过，两次窗口回归各有 80 个 X11 检查点。检测器沿用两处 SDL 初始化泄漏抑制。Windows 原版资源只读核验的 15 个输入摘要一致。112 个白名单文件通过离线重建，产物可预检第 18、27 关的合成存档。发行入口的剧情脚本、战斗规则和正式曲目绑定待接入，DOSBox 运行对照及其他平台待验。日志存于 `build/fdps-stage-outro-20261202/`。[过关演出](../fdps/data-formats.md#过关演出)

- P4/P6 过关演出可接续显示调用方选定的文字片段。读取时校验整段，显示时用安装归档的字模绘制，支持换行、分页、续排及跳过。坏文本保留当前战场，修复后可重试。Windows x64 Release 定向 9 项通过，战场用例核对 53 个 WGC 检查点和四份逐字节一致的存档。首轮发现空纹理清理覆盖了文本错误，修正后通过复测。WSL Ubuntu Release 17 项及 ASan、UBSan 定向 5 项通过，两次窗口回归均有 82 个 X11 检查点。检查器首轮取证的静音段过短，复测将取证时长补足到一个音轨循环，沿用两处 SDL 初始化泄漏抑制。安装版及两盘的 198 个文字条目、5,248 个片段由 C 与独立 Python 复核，Windows 原版资源检查的 15 个输入摘要一致。112 个白名单文件通过离线重建，产物通过第 18、27 关合成存档的读回预检。人物、数值及替换控制字的呈现、发行入口的剧情脚本、战斗规则和正式曲目绑定待推进，DOSBox 运行对照及其他平台待验。日志存于 `build/fdps-stage-dialogue-20261202/`。[过关对白](../fdps/data-formats.md#过关对白)

- P4/P6 过关对白支持 `-4`、`-5` 插入通用片段，`-6` 显示调用方提供的有符号十进制数。插入片段保留换行和分页，同一控制字重复出现时复用读取结果。缺少绑定、循环引用和越界字模在演出前报错。无窗口用例覆盖最小有符号 32 位整数、重复插入、空片段和失败后原对白保留。Windows x64 Release 定向 9 项通过，战场用例核对 53 个 WGC 检查点及四份逐字节一致的存档，其中包含插入片段内翻页和循环引用修复后重试。WSL Ubuntu Release 17 项和 ASan、UBSan 定向 5 项通过，两次窗口回归各有 82 个 X11 检查点。检测器沿用两处 SDL 初始化泄漏抑制。安装版与两盘的 198 个文字条目、5,248 个片段通过 C 与独立 Python 只读复核。原版资源检查的 15 个输入摘要一致。112 个白名单文件通过离线重建，产物通过第 18、27 关合成存档的读回预检。说话单位的呈现、发行入口的剧情、战斗规则和曲目绑定待接入，DOSBox 运行对照及其他平台待验。日志存于 `build/fdps-dialogue-inserts-20261202/`。[过关对白](../fdps/data-formats.md#过关对白)

- P4/P6 过关对白支持 `-17` 按标识查找和 `-18` 按活动单位索引查找。使用战场图标和编号显示说话单位，续页保持当前单位，换人另起一页。无窗口用例覆盖插入片段内换人、控制字参数跨缓冲区边界、绑定缺失或冲突、索引越界及末尾切换。Windows x64 Release 定向 9 项通过，战场用例核对 54 个 WGC 检查点及四份逐字节一致的存档，包含四页对白和越界引用修复后重试。WSL Ubuntu Release 17 项及 ASan、UBSan 定向 5 项通过，两次窗口回归各有 84 个 X11 检查点。检测器沿用两处 SDL 初始化泄漏抑制。安装版和两盘的 198 个文字条目、5,248 个片段通过 C 与独立 Python 只读复核，原版资源检查的 15 个输入摘要一致。112 个白名单文件通过离线重建，产物通过第 18、27 关合成存档的读回预检。发行入口的单位标识映射、剧情、战斗规则和曲目绑定待接入，DOSBox 运行对照及其他平台待验。日志存于 `build/fdps-dialogue-speakers-20261202/`。[过关对白](../fdps/data-formats.md#过关对白)

- P4/P5 桌面程序支持在 `fdpssdl.cfg` 中按关卡配置入场对白、说话单位与当前盘曲目。活动快照提交后才应用配置。合成用例核对四页对白、两个说话单位、换盘取消后旧曲连续播放、确认后换曲、对白缺失和 CD2 轨号越界的提示。返回菜单恢复 CD1 的 02 号音轨。Windows x64 Release 的 7 项定向回归通过，菜单用例首轮漏做同盘读档确认，补齐后通过，其中新增 13 个 WGC 检查点。WSL Ubuntu Release 17 项和 ASan、UBSan 定向 5 项通过，两次窗口回归均有 97 个 X11 检查点。检测器沿用两处 SDL 初始化泄漏抑制。Windows 原版资源只读检查的 15 个输入摘要一致，发布工具 36 项通过。114 个白名单文件可离线重建，产物通过关卡 18、27 合成存档的只读预检。发行战斗规则、过关剧情和预设曲目绑定仍待接入，DOSBox 运行对照及其他平台本轮待验。日志存于 `build/fdps-entry-cues-20261202/`。[入场对白与曲目配置](../fdps/data-formats.md#入场对白与曲目配置)

- P5/P6 桌面程序支持自定义普通攻击伤害、过关 SAF 和对白、下一关活动快照。合成战场首击将目标生命值从 48 降至 24，第二击触发过关。用例核对同关卡候选拒绝、修复后播放四页过关对白、错盘与取消，以及 `F8` 重试时沿用已完成的演出。进入 CD2 后显式保存的 22,987 字节与独立编码一致。Windows 用例改用后台按钮投递攻击和继续过关，单独核对测试替换的 `PACK.VFS` 内容。Windows x64 Release 定向 7 项通过，配置场景覆盖 27 个 WGC 检查点。WSL Ubuntu Release 17 项和 ASan、UBSan 定向 5 项通过，两次窗口回归各有 111 个 X11 检查点。检测器沿用两处 SDL 初始化泄漏抑制。应用混音核对过关音效仅播放一次、确认后切换 CD2 曲目。Windows 原版资源只读检查的 15 个输入摘要一致，发布工具 36 项通过。114 个白名单文件完成离线重建，产物通过本次保存的 CD2 快照预检。发行战斗规则、敌方行动、完整剧情和预设曲目仍待接入，DOSBox 运行对照和其他平台本轮待验。日志存于 `build/fdps-configured-handoff-20261202/`。[自定义战斗与过关配置](../fdps/data-formats.md#自定义战斗与过关配置)

- P5/P6 桌面程序可按关卡配置敌方原地待机或按射程攻击，在进入敌方阶段和新回合时分别选曲。合成场景中敌方命中后，己方生命值从 600 降至 576。关卡 17 第 6 回合和关卡 18 第 1 回合的两份 22,987 字节快照均与独立编码一致。Windows x64 Release 定向 7 项通过，菜单场景核对 49 个 WGC 检查点，其中 32 个覆盖自定义战斗与过关。首轮混音阈值误把攻击与背景音乐的叠加峰值计为过关音效，修正后复核 1,491,690 个双声道 PCM 帧，过关音效只出现一次。WSL Ubuntu Release 17 项与 ASan、UBSan 定向 5 项通过，两次窗口回归各核对 116 个 X11 检查点。检测器沿用两处 SDL 初始化泄漏抑制。Windows 原版资源只读检查的 15 个输入摘要一致，发布工具 36 项通过。114 个白名单文件完成离线重建，产物通过两份新快照的读回预检。发行战斗规则、完整剧情和预设曲目仍待接入，DOSBox 运行对照和其他平台本轮待验。日志存于 `build/fdps-configured-enemy-20261202/`。[自定义战斗与过关配置](../fdps/data-formats.md#自定义战斗与过关配置)

- P5/P6 自定义关卡可按提交后到达指定格或达到指定回合过关。无窗口用例核对默认清敌、配置范围、取消路线预览、候选未提交和己方生存条件。合成桌面用例在关卡 17 第 6 回合取消预览后继续战斗，提交到达行动后才播放过关演出并交接到 CD2。关卡 18 在第 2 回合同盘进入关卡 27。三份 22,987 字节的快照均与独立编码一致，Windows 与 WSL 的输出摘要相同。窗口用例修正了保存时新活动记录与旧档保留范围的预期。Windows x64 Release 定向 8 项通过，菜单场景核对 50 个 WGC 检查点，其中 33 个覆盖自定义战斗和过关。WSL Ubuntu Release 17 项与 ASan、UBSan 定向 5 项通过，两次窗口回归分别核对 117 个 X11 检查点。检测器沿用两处 SDL 初始化泄漏抑制。Windows 原版资源只读检查的 15 个输入摘要一致，发布工具 36 项通过。114 个白名单文件完成离线重建，产物通过三份快照的读回预检。剧情事件编排和发行规则仍待接入，DOSBox 运行对照及其他平台本轮待验。日志存于 `build/fdps-victory-20261202/`。[自定义战斗与过关配置](../fdps/data-formats.md#自定义战斗与过关配置)

- P5/P6 自定义关卡可在新回合提交后执行配置中的 SAF 和对白步骤。正常结束与跳过分别沿 `next` 和 `skip` 继续，活动读档不重播已到达回合的事件。无窗口用例核对默认分支、终止步、重复步骤号、缺失引用和反向跳转。合成桌面用例核对跳过动画后的另一段对白、缺少资源时保留当前回合，以及对白确认后才同盘过关。首轮构建发现错误提示用了现有字库缺少的字，调整文字后通过。Windows x64 Release 定向 8 项通过，菜单用例核对 54 个 WGC 检查点，其中 5 个直接覆盖回合演出及分支。WSL Ubuntu Release 17 项与 ASan、UBSan 定向 5 项通过，两次窗口回归各核对 121 个 X11 检查点，沿用两处 SDL 初始化泄漏抑制。三份 22,987 字节的快照与独立编码一致，Windows 和 WSL 输出摘要相同。Windows 原版资源只读检查的 15 个输入摘要一致，发布工具 36 项通过。114 个白名单文件完成离线重建，产物读回三份快照。行动触发事件、剧情对战场状态的修改和发行规则仍待接入，DOSBox 运行对照和其他平台本轮待验。日志存于 `build/fdps-round-events-20261202/`。[回合剧情事件](../fdps/data-formats.md#回合剧情事件)

- P5/P6 自定义关卡可在己方单位提交移动加待机或移动加攻击后按落点执行剧情。核对路线取消、载入和原地行动均保持既有流程，过关格的剧情结束后才准备下一关。回合和到达格事件均可增减活动快照资金。无窗口用例核对分支、数值进位、上下界和失败后的原字节。合成战斗确认对白后增加 275，显式保存后从快照读回该值。下一关的资金从候选快照载入。

  Windows x64 Release 定向 8 项通过，菜单用例核对 57 个 WGC 检查点。首轮修正夹具语法，随后在一次 WGC 抓帧失败后重跑通过。WSL Ubuntu Release 17 项和 ASan、UBSan 定向 5 项通过，两次窗口回归各核对 124 个 X11 检查点，沿用两处 SDL 初始化泄漏抑制。三份 22,987 字节快照在三次运行中逐字节一致，且通过 114 个白名单文件重建的独立产物读回。Windows 原版资源的 15 个输入摘要一致，发布工具 36 项通过。其他剧情效果和发行规则仍待接入。DOSBox 运行对照及其他平台本轮未执行。日志存于 `build/fdps-cell-events-20261202/`。[到达格剧情与资金步骤](../fdps/data-formats.md#到达格剧情与资金步骤)

- P5/P6 自定义回合与到达格事件新增 `unit_damage` 和 `if_unit_alive`。伤害沿用战斗的生命值与离场位写入，存活条件按更新后的活动记录选择 `next` 或 `otherwise`。无窗口用例覆盖下标、伤害范围、无效分支、待提交操作和已离场单位。合成战斗中，同一单位在 CD1 从 24 点生命值降至 16 点并继续行动，在 CD2 第 2 回合降至 0 点并触发离场分支。过关候选失败后可保存当前战场，读回核对生命值、离场位和原有字节，再修复候选继续过关。

  Windows x64 Release 定向 8 项通过，菜单用例核对 60 个 WGC 检查点。首轮 60 个画面检查通过，来源校验因测试改写候选夹具的时间戳失败。改用独立候选副本后重跑通过。WSL Ubuntu Release 17 项与 ASan、UBSan 定向 5 项通过，两次窗口回归各核对 127 个 X11 检查点，沿用两处 SDL 初始化泄漏抑制。四份 22,987 字节快照在三次回归中逐字节一致，均可由 114 个白名单文件重建的独立产物读回。Windows 原版资源的 15 个输入摘要一致，发布工具 36 项通过。发行入口与其余玩法仍待推进。DOSBox 运行对照和其他平台本轮未执行。日志存于 `build/fdps-unit-events-20261202/`。[伤害与存活分支](../fdps/data-formats.md#伤害与存活分支)

- P3/P4/P6 自定义战役可由「新游戏」只读打开 `start_save`，由 `ending` 在过关演出后从当前盘播放影片。合成战役从 CD1 起步，核对跨盘取消和重试，在 CD2 显式保存。缺少结局音轨时保留已结算战场，补齐后按 `F8` 播放。核对播完和跳过后返回菜单、继续已存快照，以及阻止保存覆盖起始快照。

  Windows x64 Release 定向 12 项通过。首轮合成画面因颜色不足被 WGC 过滤，改用多色夹具后通过，调整影片渲染重置处理后复跑战役和读档 2 项通过，战役核对 23 个 WGC 检查点。WSL Ubuntu 的 FDPS Release 17 项和 ASan、UBSan 定向 5 项通过，两次各核对 150 个 X11 检查点，沿用 SDL 初始化泄漏抑制。三次战役运行的完整影片均产生 192,000 个双声道采样帧，跳过后停止片中音轨。起始快照与游戏内保存的快照分别逐字节一致，由 114 个白名单文件重建的独立产物均能读回。Windows 原版资源的 15 个输入摘要一致，发布工具 36 项通过。DOSBox 运行对照与其他平台本轮未执行。发行战役预设和其余玩法仍待推进。[自定义战役的开始与结局](../fdps/data-formats.md#自定义战役的开始与结局)

  同轮 FD2 无窗口回归发现地址检查误将 FDPS 注释交给 FD2 函数表。检查和迁移工具改为使用同一源码扫描规则后，WSL 的 FD2 无窗口 41 项通过。901 条地址均为规范入口，迁移预演无改写。日志存于 `build/fdps-campaign-20261202/`。

- P5 自定义敌方回合支持 `enemy = pursue`。原地没有可攻击目标时，敌方按当前移动力、地形耗费和控制区选择可停留格，到达后复核武器射程。无窗口用例核对五组移动力及耗费、最小射程、落点顺序、行动重复拒绝和回合交接。

  合成战役在 CD2 核对敌方从 `(0,1)` 移到 `(1,1)`，玩家生命值从 600 降至 576。三次运行的起始、下一关及第 2 回合存档逐字节一致。读回后核对攻击和结局，应用混音验证三次攻击音效及影片的完整播放和跳过。Windows x64 Release 定向 9 项通过，战役核对 26 个 WGC 检查点。WSL Ubuntu 的 FDPS Release 17 项和 ASan、UBSan 定向 5 项通过，两次窗口回归各核对 153 个 X11 检查点。Windows 原版资源的 15 个输入摘要一致，发布工具 36 项通过。114 个白名单源文件离线重建产物通过三份快照的读回。DOSBox 运行对照及其他平台本轮未执行。战斗规则、法术、物品和发行战役预设仍待推进。日志存于 `build/fdps-enemy-pursuit-20261202/`。[自定义战斗与过关配置](../fdps/data-formats.md#自定义战斗与过关配置)

- P5 自定义关卡支持单目标法术。在路线预览时用 `F9` 选敌，再次确认后一次提交落点、行动位、MP 和目标生命值。定向用例核对配置范围、取消、普通攻击与法术的选择隔离、确认前 MP 或目标变化的拒绝，以及致死后的离场位。

  Windows x64 Release 定向 10 项通过，战役核对 30 个 WGC 检查点。WSL Ubuntu 的 FDPS Release 17 项和 ASan、UBSan 定向 5 项通过，两次窗口回归各核对 157 个 X11 检查点。合成战役确认取消后 MP 保持 6，施法后 MP 为 2、目标生命值为 300，读档后 MP 不足时拒绝施法。三次运行的起始、下一关和第 2 回合存档逐字节一致，第 2 回合的 MP 上限保持 8。

  核对历史指令与 DOSBox 证据的 8 条初始化记录，以及关卡 17 的第 9、13 回合存档，确认当前 MP 与上限独立。独立离线重建的程序读回三份合成快照和两份原版快照，输入摘要均一致。Windows 原版资源只读检查的 15 个输入摘要一致，发布工具 36 项通过。共用字库增加的 3 个字形与已有许可来源一致，WSL 的 FD2 无窗口 41 项通过。本轮未执行新的 DOSBox 法术对照及其他平台测试。其余法术效果、演出、物品和发行预设仍待推进。日志存于 `build/fdps-spell-20261202/`。[自定义单目标法术](../fdps/data-formats.md#自定义单目标法术)

- P5 自定义关卡可通过 `heal_item` 配置自用回复物品。战场用 `F10` 预览实际回复量，确认时复核随身槽和路线，并一次提交 HP、物品消耗、落点和行动位。无窗口用例核对八个槽位、取消、重复确认、物品标志或槽位变化以及 HP 上限。独立比对原版 LE 映像的 77 条指令，并检查关卡 17 的两份历史快照，确认空槽标志及移除后末槽编号的保留方式。

  合成战役中，取消后 HP 保持 576，确认后回复到上限 600。第 3 回合的活动存档记录新库存、HP 576 和 MP 2。读档后再次使用会提示没有匹配物品，战役可继续到结局。三份 22,987 字节快照在三次运行中逐字节相同。

  Windows x64 Release 定向 10 项通过，战役核对 35 个 WGC 检查点。WSL Ubuntu Release 定向 17 项和 ASan、UBSan 定向 5 项通过，两次窗口回归各核对 162 个 X11 检查点，检测器沿用两处 SDL 初始化泄漏抑制。FD2 无窗口回归 41 项通过，发布工具 36 项通过。114 个白名单源文件完成离线重建，产物读回三份合成快照及两份原版历史快照。Windows 原版资源只读检查的 15 个输入摘要一致。本轮未执行新的 DOSBox 场景对照或其他平台测试。其余物品效果、法术演出和发行预设仍待开发。日志存于 `build/fdps-recovery-item-20261202/`。[自定义回复物品](../fdps/data-formats.md#自定义回复物品)

- P5 自定义单目标法术可用 `spell_animation` 选取安装归档 `MISC.VFS` 的 SAF。行动结算后播放画面和帧音效。合成战役在 CD1 核对演出期间的保存与施法按键、跳过后出现落点对白，以及对白结束后才提示换入 CD2。CD2 核对首帧、叠色和自然结束。缺少 SAF 时提示具体条目，已扣除的 MP 和行动位继续生效。三次运行各记录两次施法音效，短片段随跳过停止，完整片段随演出停止。

  Windows x64 Release 定向 21 项通过，其中战役核对 42 个 WGC 检查点。WSL Ubuntu Release 18 项和 ASan、UBSan 定向 5 项通过，两次窗口回归各核对 169 个 X11 检查点。检测器沿用两处 SDL 初始化泄漏抑制。首轮战役按关卡 18 的底图修正叠色预期后通过。旧战斗回归遇到窗口已关闭时的松键错误，保留返回菜单检查，改用窗口关闭消息后复跑通过。三份 22,987 字节的存档在三次战役运行中逐字节一致。

  Windows 与 WSL 的原版资源只读检查、36 项发布工具回归均通过。114 个白名单源文件完成离线重建，产物读回三份合成快照及两份原版历史快照。DOSBox 法术场景对照及其他平台本轮待验。其余法术和物品效果、发行预设仍待开发。日志存于 `build/fdps-spell-animation-20261202/`。[自定义单目标法术](../fdps/data-formats.md#自定义单目标法术)

- P5 自定义单目标法术支持 `spell = heal 4, 3, 60`，在预定落点选择同阵营的受伤单位或自身。预览显示实际回复量，确认时复核目标、MP 和路线，再一次提交回复、MP 消耗、落点和行动位。无窗口场景验证阵营筛选、取消、五种目标变化、自疗落点和 `65535` 的 HP 上限。

  合成战役在 CD1 验证伤害法术。CD2 验证取消后仍可预览 `HP +30`，确认后目标从 420 回复到上限 450，施法者 MP 从 6 降到 2。第 3 回合保存并读回后，友军 HP 为 450，MP 不足时拒绝重复施法。三份 22,987 字节存档在三次运行中逐字节一致。

  Windows x64 Release 定向 19 项通过，其中战役核对 45 个 WGC 检查点。WSL Ubuntu Release 18 项与 ASan、UBSan 定向 5 项通过，两次窗口回归各核对 172 个 X11 检查点，检测器沿用两处 SDL 初始化泄漏抑制。Windows 与 WSL 的原版资源只读检查及发布工具 36 项通过。114 个白名单源文件完成离线重建，产物读回三份合成快照及两份原版历史快照。DOSBox 法术场景对照及其他平台本轮待验。日志存于 `build/fdps-heal-spell-20261202/`。[自定义单目标法术](../fdps/data-formats.md#自定义单目标法术)

- P5 自定义伤害与回复法术支持第四个参数作为范围半径。战场分别标记可选中心和受影响单位。确认后一次提交 MP、落点、行动位和各单位的效果。无窗口用例核对中心失效、取消、对射程外单位的范围伤害、致死离场、按预定落点计算的自疗和各单位的回复上限。共用字库补齐三个范围提示所需字形。

  合成战役在 CD1 核对两个伤害标记、一名存活敌人的 HP 300，以及另一名敌人离场触发的落点对白。CD2 核对取消后 HP 574、MP 6，确认后施法者和选中的友军分别回复到 600 和 450，MP 降至 2。三次运行的三份 22,987 字节存档逐字节一致，独立解码确认第 3 回合友军 HP 为 450，施法者 MP 为 2，上限保持 8。

  Windows x64 Release 定向 19 项通过，其中战役通过 47 个 WGC 检查点。WSL Ubuntu Release 18 项与 ASan、UBSan 定向 5 项通过，两次窗口回归各通过 174 个 X11 检查点。检测器沿用两处 SDL 初始化泄漏抑制。图形测试进程均正常退出。Windows 和 WSL 的 15 个原版资源输入摘要一致，FD2 无窗口回归 41 项、发布工具 36 项通过。114 个白名单源文件离线重建后读回三份合成快照和两份原版历史快照。其余法术和物品效果、发行预设仍待开发，DOSBox 法术对照及其他平台本轮待验。日志存于 `build/fdps-area-spell-20261202/`。[自定义范围法术](../fdps/data-formats.md#自定义范围法术)

- P5 `heal_item` 的可选第三个参数支持回复 MP，可与 HP 回复同时配置。预览按存档中各自的上限计算回复量，确认时复核物品槽和路线。一次确认同时提交回复、单件物品消耗和行动。无窗口用例核对从零 MP 回复、`65535` 上限、回复量变为零、路线失效和保留式库存写入。

  双盘合成战役在 CD1 预览 `MP +2` 后取消，在 CD2 核对 `HP +24` 与 `MP +1`。取消时两项保持 576 和 2，确认后分别变为 600 和 3。经历下一次敌方攻击后，第 3 回合存档读回的当前 HP 为 576，MP 为 3，上限为 8。重复使用时提示匹配物品已用尽。三份 22,987 字节存档在三次运行中逐字节一致，独立解码也核对了消耗后的库存槽和 MP 上限。

  Windows x64 Release 定向 19 项通过，战役核对 48 个 WGC 检查点。WSL Ubuntu Release 18 项和 ASan、UBSan 定向 6 项通过，两次窗口回归各核对 175 个 X11 检查点。检测器沿用两处 SDL 初始化泄漏抑制。图形测试进程均正常退出。Windows 和 WSL 的原版资源只读检查及发布工具 36 项通过。114 个白名单源文件离线重建后读回三份合成快照及两份原版历史快照，后者的当前 MP 和 MP 上限与历史取证一致。其余物品操作、法术效果、准备页与发行预设仍待推进，DOSBox 物品使用对照及其他平台本轮待验。日志存于 `build/fdps-item-mp-20261202/`。[自定义回复物品](../fdps/data-formats.md#自定义回复物品)

- P5 自定义回复物品可通过第四个参数设置射程。从预定落点按四向格距选择同阵营单位或自己，预览读取目标的 HP 和 MP 上限。无窗口用例核对移动前后的目标变化、取消、失效目标、使用者失去 HP，以及回复、库存消耗和落点的一次提交。

  双盘合成战役在 CD2 用 `Tab` 和点击选择友军，核对目标标记及选择期间的存档和施法按键。确认后友军从 480 HP、0 MP 回复至 510 HP、1 MP。使用者的库存扣除一件，选中格返回使用者的落点。第 3 回合读回保留两项回复、使用者库存变化和友军原库存，三份 22,987 字节存档在三次运行中逐字节一致。

  Windows x64 Release 定向 19 项通过，其中战役核对 50 个 WGC 检查点。WSL Ubuntu Release 18 项与 ASan、UBSan 定向 6 项通过，两次窗口回归各核对 177 个 X11 检查点。检测器沿用两处 SDL 初始化泄漏抑制。原版资源只读检查的 15 个输入摘要一致，发布工具 36 项通过。114 个白名单源文件离线重建后读回三份合成快照和两份历史快照。图形测试进程均正常退出。其余物品操作、法术效果、准备页及发行预设仍待推进，DOSBox 物品使用对照及其他平台本轮待验。日志存于 `build/fdps-item-target-20261202/`。[自定义回复物品](../fdps/data-formats.md#自定义回复物品)

- P5 自定义战斗配置 `give_item = 6, 4` 可与回复物品并用。交接从预定落点选择有空槽的同阵营单位，确认时复核来源物品、接收对象、空槽和路线。接收单位的首个空槽写入未装备物品，来源仅移除一件并提交行动。无窗口用例核对满包、来源槽变化、目标离场、取消和快照读回。[自定义物品交接](../fdps/data-formats.md#自定义物品交接)

  双盘合成战役在 CD2 读档后预览交接对象，核对预览期间保存和回复按键被拦截。取消时光标回到预定落点，存档保持原值。确认交接后验证活动快照保存受限，第 4 回合保存并逐字节核对双方库存。完整播放和跳过结局两条路径均覆盖敌方行动，应用混音核对六次攻击音效。

  Windows x64 Release 定向 19 项通过，战役核对 57 个 WGC 检查点。WSL Ubuntu Release 18 项和 ASan、UBSan 定向 6 项通过，两次窗口回归各核对 184 个 X11 检查点。检测器配置沿用两处 SDL 初始化泄漏抑制。图形进程均正常退出，Windows 按钮与 WSL 的 `F11` 和按钮均已验收。三次战役的三份 22,987 字节快照逐字节一致。原版资源只读检查的 15 个输入摘要一致，发布工具 36 项通过。114 个白名单源文件离线重建后读回三份合成快照和两份原版历史快照。其余物品操作、法术效果、准备页和发行预设仍待推进，DOSBox 物品交接对照及其他平台本轮待验。日志存于 `build/fdps-item-give-20261202/`。

- P5 自定义战场换装通过 `equip_item` 指定武器。确认前核对安装 `ITEM.DAT` 的类别和射程、`PROEQU.DAT` 的职业许可，以及预览槽位和路线。提交时切换装备位，保留防具、物品编号和其他标志。无窗口用例覆盖非武器、无效射程、职业越界、职业不符、装备记录损坏、来源槽变化、路线失效与取消。[自定义战场换装](../fdps/data-formats.md#自定义战场换装)

  合成场景在同一格核对旧武器无目标。确认换装后，保存页显示本回合保存受限。推进到第 6 回合后保存并确认读档，原地可选中两个目标。安装归档复核覆盖 36 个职业的 74 个合成单位用例，实际读取结果与独立解析的 36 个接受和 38 个拒绝一致，安装文件的 SHA-256 一致。

  Windows x64 Release 定向 19 项通过，换装场景核对 13 个 WGC 检查点。WSL Ubuntu Release 17 项、ASan 和 UBSan 定向 6 项通过，两次窗口回归各核对 197 个 X11 检查点，其中各有 13 个换装检查点。ASan 首轮战役混音报告 `audio_backlog_dropped`，单独复跑通过，泄漏检测沿用两处 SDL 初始化抑制。三次换装写出的 22,987 字节存档一致，图形进程均退出。原版资源只读检查的 15 个输入摘要一致，发布工具 36 项通过。114 个白名单源文件离线重建后读回换装快照和两份历史快照。其余物品操作、法术效果、准备页和发行预设仍待开发，DOSBox 换装对照及其他平台本轮待验。日志存于 `build/fdps-item-equip-20261202/`。

- P5 自定义战场丢弃通过 `discard_item` 指定物品。预览按槽位顺序选择第一个可见副本，并提示装备状态。确认复核原槽位和路线后移除一件物品并提交行动。无窗口用例覆盖空槽、取消、槽位编号或标志变化、落点失效、重复编号和末槽写回。[自定义战场丢弃](../fdps/data-formats.md#自定义战场丢弃)

  合成场景从第 6 回合的换装存档继续。取消丢弃后仍可选中两个敌人。确认丢弃唯一已装备武器后，保存菜单在当回合拦截写入。进入第 7 回合后保存及读回，攻击选敌提示无武器。同编号的备用件仍可预览。两份快照与独立编码逐字节一致。

  Windows x64 Release 定向 18 项通过，丢弃场景核对 11 个 WGC 检查点。WSL Ubuntu Release 17 项、ASan 和 UBSan 定向 6 项通过，两次窗口回归各核对 208 个 X11 检查点，其中各有 11 个丢弃检查点。泄漏检测沿用两处 SDL 初始化抑制，图形进程均正常退出。两份 22,987 字节快照在三次运行中分别一致。独立解码核对了回合号和两个库存槽的标志变化。发布工具 36 项通过。114 个白名单源文件离线重建后读回两份合成快照和两份原版历史快照。原版全量资源复验、DOSBox 丢弃对照及其他平台本轮待验。其余物品和法术效果、准备页与发行预设仍待开发。日志存于 `build/fdps-item-discard-20261202/`。

- P5 自定义战前商店通过 `shop.<物品编号>` 配置买价和卖价。新游戏和过关交接在快照与光盘提交后开放商店。交易操作当前活动单位的库存和资金，显式保存后可读回。无窗口用例覆盖配置重复、价格范围、缺表、满包、已装备物品、资金上下界以及等待行动或换盘时的拒绝路径。[自定义战前商店](../fdps/data-formats.md#自定义战前商店)

  合成战役在 CD1 核对买入预览、取消、确认、卖出和活动快照读回。在 CD2 核对盘号、选中另一名己方单位以及取消买入后进入战场。下一关的入场资金和库存由目标快照提供。源快照只读。

  Windows x64 Release 和 WSL Ubuntu Release 各通过 18 项定向回归，ASan 与 UBSan 通过 6 项。Windows 的 71 个 WGC 检查点及两次 WSL 的各 222 个 X11 检查点中均有 14 个商店检查点。Windows 核对了买入按钮和卖出键。首次 WGC 颜色判据不足，调整页面后通过。WSL 两个构建各有一次混音积压记录，复跑通过，泄漏检查沿用两处 SDL 初始化抑制。图形进程均正常退出。

  三次运行的 `shop.sav` 均为 22,987 字节且逐字节一致。独立解码确认资金从 150 变为 117，另有两个库存字节变化。Windows 和 WSL 的原版资源检查各核对 15 个输入摘要。发布工具 36 项通过。114 个白名单源文件离线重建后读回两份合成快照及两份原版历史快照。其他准备服务、法术效果和发行预设仍待开发，DOSBox 商店对照及其他平台待验。日志存于 `build/fdps-preparation-shop-20261202/`。

- P5 自定义战前回复通过 `heal_service` 配置单次费用和 HP、MP 回复上限。回复可单独开放，也可与商店共用准备页。预览按单位缺口计算报价，确认时复核单位状态、实际回复量和余额，再一次提交费用与回复。无窗口用例覆盖配置范围、等待换盘、单位已行动、无商品表、回复上限、报价失效、余额不足和存档往返。[自定义战前回复](../fdps/data-formats.md#自定义战前回复)

  合成战役在 CD1 先完成买卖，再预览、取消和确认回复。费用为 30，HP 从 600 回复到 620，MP 从 5 回复到 6，余额从 117 变为 87。存档读回直接进入战场。换入 CD2 后切换到另一名己方单位，预览并取消回复。仅配置回复的入口另核对余额不足及起始快照写入拒绝。

  Windows x64 Release 与 WSL Ubuntu Release 各通过 18 项回归，ASan 与 UBSan 通过 6 项。Windows 的 77 个 WGC 检查点及两次 WSL 的各 228 个 X11 检查点均包含 7 个回复与读回检查点。检测器首轮窗口回归在战役混音中报告积压，复跑通过。泄漏检查沿用两处 SDL 初始化抑制，图形进程均正常退出。

  三次写出的 `preparation.sav` 各为 22,987 字节且逐字节一致。独立解码核对了资金、两个库存字节及当前 HP、MP。Windows 和 WSL 的原版资源检查各核对 15 个输入摘要。发布工具 36 项通过。用 114 个白名单源文件离线重建后，读回两份合成快照和两份原版历史快照。其他准备服务、法术效果和发行预设待开发，DOSBox 回复对照及其他平台待验。日志存于 `build/fdps-preparation-recovery-20261202/`。

- P5 自定义战前酒馆通过 `tavern_dialogue` 选择安装归档内的文字条目，通过 `tavern_fragment` 选择片段。酒馆可独立配置，也可与商店、回复服务同页使用。对白沿用战场文本的分页和说话单位映射。无窗口回归覆盖重复键、无效条目名、片段边界、默认片段和入场配置独立性。[自定义战前酒馆](../fdps/data-formats.md#自定义战前酒馆)

  合成战役在 CD1 买卖和回复后打开两页对白，翻页时切换说话单位。换入 CD2 后读取下一关的配置并跳过对白。退出后核对商店商品、选中单位和资金。仅配置酒馆的入口另核对缺条目提示、重试及开战。交谈期间不写存档，继续或读档直接进入战场。

  Windows x64 Release 通过 20 项定向回归，WSL Ubuntu Release 通过 18 项，ASan 与 UBSan 通过 6 项。Windows 战役通过 88 个 WGC 检查点，另通过原有的菜单和过关窗口用例。首轮仅启用酒馆的页面未达到 WGC 色数判据，加入关卡、盘号和资金区底色后复测通过。WSL 两个构建各通过 239 个 X11 检查点。三次战役均核对 11 个酒馆检查点，图形进程正常退出。泄漏检查沿用两处 SDL 初始化抑制。

  三次写出的 `preparation.sav` 各为 22,987 字节且逐字节一致。独立解码确认仅买卖和回复改变了活动快照。Windows 和 WSL 的原版资源只读检查各核对 15 个输入摘要。发布工具 36 项通过。用 114 个白名单源文件离线重建后，读回两份合成快照和两份原版历史快照。升级转职、其余法术效果和发行预设仍待开发。本轮未执行 DOSBox 酒馆场景对照及其他平台测试。日志存于 `build/fdps-preparation-tavern-20261202/`。

- P5 自定义战前转职通过 `promotion` 选择 `RANKUP.DAT` 的槽号和最低等级。确认按基础角色编号复核活动单位与唯一名册记录，应用图标、职业、等级、移动力和 HP、MP，按新职业解除不合资格的装备。确认失败保留两份记录和旧图标。无窗口用例覆盖配置范围、空槽和越界槽、资格不足、等待行动或换盘、重复名册、数值溢出、报价过期和目标图标修复后重试。[自定义战前转职](../fdps/data-formats.md#自定义战前转职)

  合成战役以战场等级 20、名册等级 19 的角色开始。按键预览后取消，再用鼠标确认。新职业为 3，等级为 1，移动力从 3 增至 5，HP 与上限各增加 10。确认解除一件不合资格装备并保留其库存槽位。显式保存后直接读回战场，核对图标 12 和两份角色记录。后续换盘继续使用目标快照。

  Windows x64 Release 和 WSL Ubuntu Release 各通过 18 项定向回归，ASan 与 UBSan 通过 6 项。Windows 战役通过 91 个 WGC 检查点，实际战场像素核对了新图标及其读回。WSL 两个构建各通过 242 个 X11 检查点。三次运行共同核对转职及读回的 4 个检查点，图形进程均正常退出。首轮无窗口测试的文件清单漏登记新存档，补齐独立编码比对后通过。检测器首轮报告战役混音积压，串行复跑通过，泄漏检查沿用两处 SDL 初始化抑制。

  转职相关的 13 条指令共 44 字节，在 IDA、独立装载的原始 LE 镜像和重定位镜像中一致。两份历史快照均可用基础角色编号配对活动区和名册，各核对 9 条，记录等级可不同。三次战役写出的 `preparation.sav` 各为 22,987 字节且逐字节一致。Windows 和 WSL 的原版资源只读检查各核对 15 个输入摘要。发布工具 36 项通过，114 个白名单源文件离线重建后读回两份合成快照和两份原版历史快照。

  等级成长、转职道具条件、其他属性重算、其余法术效果和发行预设仍待推进。DOSBox 转职场景对照及其他平台本轮待验。日志存于 `build/fdps-preparation-promotion-20261202/`，机器码取证存于 `tools/ida-out/fdps/preparation-promotion-20261202/`。

- P5 自定义战斗经验通过 `experience` 启用。存活的己方单位在有效攻击或施法后获得一次固定经验，满 100 点升级。自定义规则采用 40 级上限，按 `FRILEVUP.DAT` 的成长下限增加 HP、MP 当前值和上限。成长与行动一次提交，成长表缺失或数值溢出时可保留选择重试。活动快照记录等级和经验，跨关时读取目标快照。[自定义经验与等级成长](../fdps/data-formats.md#自定义经验与等级成长)

  无窗口用例覆盖配置范围、跨盘载入取消、反击阵亡、零伤害、等级上限、范围法术单次发放、施法者自身回复、溢出回滚和成长归档恢复后的重试。合成战役在 CD2 取消施法后仍显示 20 级、90 经验，再次确认后显示 21 级、10 经验。后续敌方行动和物品使用均复核经验，保存后的读回仍显示升级结果。

  等级和经验有关的 17 条指令共 58 字节，在 IDA、独立装载的原始 LE 镜像和重定位镜像中一致。核对安装版 60 条成长记录，并从关卡 17 的三份历史快照读取 30 条己方单位记录。其中基础角色 5 在第 9 至第 10 回合由 22 级、96 经验增至 23 级、8 经验，生命和法力上限同步增加。原程序、安装归档和历史存档输入摘要一致。

  Windows x64 Release 的 19 项和 WSL Ubuntu Release 的 18 项定向回归通过。ASan 与 UBSan 的 6 项通过，X11 使用既有 SDL 初始化栈的两项泄漏抑制。Windows 战役与战斗回归分别通过 91 和 54 个 WGC 检查点。WSL 两个构建各通过 242 个 X11 检查点。首轮 Windows 战役有一处升级前的 HP 仍用于第四回合存档比对，修正预期值后复跑通过。三个环境写出的活动存档均为 22,987 字节且逐字节一致。Windows 和 WSL 的原版资源回归各核对了 15 个只读输入摘要。日志存于 `build/fdps-level-growth-20261202/`，机器码核对存于 `tools/ida-out/fdps/level-growth-20261202/`。

  其余属性成长、转职道具条件、其他法术效果和发行预设仍待开发。DOSBox 动态升级对照与其他平台本轮待验。

- P5 自定义升级和战前转职增加攻击、防御、命中与回避基值。升级取 `FRILEVUP.DAT` 成长下限，转职取新图标对应的成长上限。计算时复核三项有符号属性与 HP、MP，全部通过后再提交。战场显示基础属性，准备页显示转职前的数值和待确认的增量。[自定义经验与等级成长](../fdps/data-formats.md#自定义经验与等级成长)

  合成用例覆盖负数属性跨零、攻击和转职溢出、名册变化后重新预览、取消和存档读回。桌面战役核对转职从 260、125、−3 增至 268、132、3，确认结果同步写入活动单位和名册。升级从 260、125、−3 增至 263、129、3，读回活动快照后数值一致。

  IDA 与独立读取的原始、重定位 LE 镜像共核对 26 条指令、100 字节。安装版成长表的 60 行共 300 对边界顺序正确。关卡 17 第 9 回合己方活动单位 9 的历史 DOSBox 攻击与结算转储记录了同次升级，基础属性从 478、236、151 增至 490、243、154。第 9、10 回合的两份原版存档读回相同属性和等级。程序、安装归档、存档和转储均通过只读身份核对。

  Windows x64 Release 和 WSL Ubuntu Release 各通过 18 项定向回归，ASan 与 UBSan 通过 6 项。检测器版的 X11 测试沿用两处 SDL 初始化泄漏抑制。Windows 通过 91 个 WGC 检查点，WSL 两个构建各通过 242 个 X11 检查点，三套构建共同覆盖 7 个属性检查点，测试窗口正常关闭。转职和升级后的两份活动存档各为 22,987 字节，在三个环境中分别逐字节一致。Windows 与 WSL 的原版资源检查各核对 15 个输入摘要。

  发布工具 36 项通过。114 个白名单源文件包含四个新增字形，离线重建的 Windows Release 产物通过两份合成存档和两份历史原版存档的读回。装备和状态参与的派生属性重算、转职道具条件、其他法术效果和发行预设仍待开发。本轮 DOSBox 对照使用历史转储，新一轮实机对照和其他平台待验。日志存于 `build/fdps-attribute-growth-20261202/`，只读取证存于 `tools/ida-out/fdps/attribute-growth-20261202/`。

- P5 自定义升级、转职、换装及弃置已装备物品时，按基础值、装备和状态重算攻击、防御、命中和回避。数值随行动或转职提交，转职分别更新活动单位和名册。战场显示当前值，准备页显示转职后的预计值。装备数据有误时保留当前状态，读档直接恢复保存的派生值。[存档字段](../fdps/data-formats.md#活动快照的记录与坐标)

  无窗口用例覆盖有符号装备修正、缩放向零截断、写回低 16 位、非法装备回滚、取消和重试。IDA 与独立 LE 镜像核对 23 条指令和三个常量。两段缩放指令各遍历 589,816 个输入，与双精度乘积向零截断的计算一致。关卡 17 第 9、10 回合的 20 条在场己方记录均与独立计算一致。对应的历史 DOSBox 转储中，单位 9 的四项数值由 1178、406、301、151 增至 1190、413、304、154。

  Windows x64 Release 和 WSL Ubuntu Release 各通过 16 项无窗口回归，ASan 与 UBSan 通过 5 项。Windows 通过 129 个 WGC 检查点，两套 WSL 构建各通过 242 个 X11 检查点。三套构建共同核对 12 处派生属性读数，换装、弃置、转职和升级后的四份 22,987 字节存档分别逐字节一致。检测器版沿用两处 SDL 初始化泄漏抑制。在 Windows 挂载盘运行的两次检测器版窗口测试报音频缓冲丢帧，临时读写改到 WSL 本地文件系统后用相同二进制和验收条件通过。测试窗口均已清理。

  Windows 和 WSL 的原版资源回归均通过，各核对 15 个只读输入摘要。Windows 发布工具通过 36 项回归。114 个白名单源文件含两个新增字形，离线重建的 Release 程序通过四份合成存档和两份历史存档的只读预检。DOSBox 对照使用历史存档和转储，新的实机对照及其他平台待验。转职道具条件、其他法术效果和发行预设仍待开发。窗口、离线重建及读回日志存于 `build/fdps-derived-stats-20261202/`，原版核对存于 `tools/ida-out/fdps/derived-stats-20261202/`。

- P5 自定义战前转职可在 `promotion` 的第三个值指定道具编号。资格按活动单位库存判断，确认时消耗一件未装备的副本，名册中有同号未装备副本时同步扣除一件。装备变化、职业、属性和库存一次提交。无窗口回归覆盖两参数兼容、编号边界、仅持有已装备副本、重复道具、名册缺少道具、报价过期、图标加载失败和重复确认。[自定义战前转职](../fdps/data-formats.md#自定义战前转职)

  IDA 与独立 LE 装载器核对 337 条指令及其中 9 个调用目标。原程序在玩家确认后修改职业，再扣除道具。扣除时移动两字节物品槽，并将末槽标为空。

  Windows x64 Release 和 WSL Ubuntu Release 各通过 16 项无窗口回归，ASan 与 UBSan 通过 5 项。Windows 战役通过 91 个 WGC 检查点，两套 WSL 构建各通过 242 个 X11 检查点。三套构建均核对道具预览、取消、确认和读回的四处画面，转职结果的 22,987 字节逐字节一致，独立解码核对活动与名册库存。两套 WSL 窗口用例在 Linux 文件系统运行，检测器版沿用两项 SDL 初始化泄漏抑制。测试进程均已清理。

  114 个白名单源文件包含三个新增字形。Windows 离线重建的 Release 程序通过两份合成存档和两份历史原版存档的只读预检。本轮原版对照覆盖机器码和历史存档，DOSBox 转职实机对照及其他平台待验。其他法术效果和发行预设仍待开发。验收日志存于 `build/fdps-promotion-item-20261202/`，指令核对存于 `tools/ida-out/fdps/promotion-item-20261202/`。

- P5 自定义法术可通过 `spell = recover` 回复 MP，或同时回复 HP 和 MP。可配置单目标或范围，战场显示选中目标的实际回复量。施法者先支付 MP，随后按扣费后的缺口参与回复。无窗口回归覆盖数值上限、满 HP 友军选中、施法者位于预定落点、取消、目标失效、MP 不足和成长失败后重试。[自定义 MP 回复法术](../fdps/data-formats.md#自定义-mp-回复法术)

  Windows x64 Release 和 WSL Ubuntu Release 各通过 17 项无窗口回归，其中原版资源检查各复核 15 个输入的 SHA-256。ASan 与 UBSan 定向回归通过 5 项。Windows 核对 92 个 WGC 检查点，两套 WSL 构建各核对 243 个 X11 检查点，包含施法预览、取消、确认、演出缺失和读档后的数值。WSL 窗口用例在 Linux 文件系统运行，检测器版沿用两项 SDL 初始化泄漏抑制。测试进程均已清理。

  三次运行的合成战役存档逐字节一致。独立解码确认关卡 18 第 4 回合的施法者 MP 为 3，友军 HP 为 510、MP 为 2。Windows 发布工具通过 36 项回归，114 个白名单源文件离线重建通过，产物通过两份合成存档和两份历史原版存档的只读预检。其他法术效果和发行预设仍待开发，DOSBox 实机对照及其他平台待验。验收记录存于 `build/fdps-spell-mp-20261202/`。

- P5 自定义法术可通过 `spell = hinder` 让单个或范围内的敌方单位跳过本回合主动行动。施法与目标行动位一次提交，回合交接统一清除行动位。无窗口回归核对单目标与范围、取消、锁定单位、中心已行动、施法者 MP 不足及重复确认，并验证下一回合恢复攻击及存档往返。[自定义限制行动法术](../fdps/data-formats.md#自定义限制行动法术)

  Windows x64 Release 与 WSL Ubuntu Release 各通过 16 项无窗口回归，ASan 与 UBSan 通过 5 项。新增的回合存档由独立夹具逐字节核对，读回后敌方可正常攻击。Windows 通过 95 个 WGC 检查点，两套 WSL 构建各通过 246 个 X11 检查点。窗口场景从第 5 回合限制两个敌方单位，扣除 3 点 MP 后进入第 6 回合，施法者 HP 为 600。

  检测器窗口前两轮分别报告混音缓冲丢帧和录制末尾缺少静音段。X11 用例在 SAF 结束后留出静音样本的提交时间，两套构建复跑通过。检测器版沿用 SDL 初始化泄漏抑制，失败证据与复测记录均已留存，窗口进程均已清理。

  两平台的原版资源检查各复核 15 个输入的 SHA-256。发布工具通过 36 项回归，114 个白名单源文件离线重建通过，产物通过两份合成存档和两份历史原版存档的只读预检。其余法术效果、发行预设、DOSBox 实机对照及其他平台仍待推进。验收记录存于 `build/fdps-hinder-20261202/`。

- P5 自定义法术可通过 `spell = drain` 吸收单个或范围内敌方单位的 HP、MP。战场预览显示中心目标的实际损失，确认后按实际扣除量和施法者上限结算回复。无窗口测试覆盖只吸收 HP 或 MP、目标耗尽、取消、经验校验失败后的重试、离场标记、范围吸收上限及回合存档往返。[自定义吸收法术](../fdps/data-formats.md#自定义吸收法术)

  Windows x64 Release 与 WSL Ubuntu Release 各通过 16 项无窗口回归，ASan 与 UBSan 通过 5 项。独立夹具逐字节核对范围吸收后的存档，读回施法者 HP 为 684、MP 为 11，两名目标分别为 0 HP、2 MP 和 450 HP、0 MP。

  Windows 通过 95 个 WGC 检查点，两套 WSL 构建各通过 246 个 X11 检查点。四处画面核对范围预览、演出、重复输入和目标状态。施法者支付 4 点 MP 并吸回 3 点，最终为 5 点，中心目标降至 300 HP、0 MP。三次运行生成的两份战役存档逐字节一致。WSL 在 Linux 文件系统运行窗口用例，检测器版沿用两项 SDL 初始化泄漏抑制。窗口进程均已清理。

  Windows 和 WSL 的原版资源检查各确认 15 个输入的 SHA-256 一致。Windows 发布工具通过 36 项回归，114 个白名单源文件离线重建通过，产物成功预检两份合成存档和两份历史原版存档。其余法术效果、发行预设、DOSBox 实机对照及其他平台待验。验收记录存于 `build/fdps-drain-20261202/`。

- P5 自定义关卡可通过 `spell.N` 配置多种法术，并分别设置职业、最低等级和 SAF 演出。战场列出符合当前职业和等级的选项，读回转职存档后按恢复的记录计算。取消目标选择返回法术列表，再取消返回预定落点。确认前复核职业、等级、MP 和目标。[自定义关卡法术列表](../fdps/data-formats.md#自定义关卡法术列表)

  Windows x64 Release 通过 20 项无窗口及测试工具回归，WSL Ubuntu Release 通过 16 项，ASan 与 UBSan 通过 5 项。定向用例核对编号、演出引用、职业和等级门槛，以及实际升级后的解锁。施法者的职业或等级在预览后失效时，确认被拒绝，保留快照和选择。

  Windows 通过 99 个 WGC 检查点。首轮完成 94 个检查点后，在末段酒馆用例触及 105 秒进程时限，保留了失败记录。进程时限调整至 125 秒，CTest 时限调整至 140 秒，复跑完成全部检查。WSL 两套构建各通过 250 个 X11 检查点，检测器版沿用两项 SDL 初始化泄漏抑制。窗口和测试进程均已清理。

  转职后的活动存档读回职业 3、等级 1，法术列表显示 2 号和 8 号。选择消耗 8 点 MP 的法术时，保留列表、落点及当前 6 点 MP。三套构建的三份合成存档逐字节一致。Windows 和 WSL 的原版资源回归均通过，各复核 15 个输入的 SHA-256。发布工具通过 36 项回归，114 个白名单源文件离线重建成功，产物通过两份合成存档和两份历史原版存档的只读预检。其余法术效果与发行预设仍待开发，DOSBox 实机对照及其他平台待验。验收记录存于 `build/fdps-spell-selection-20261202/`。

- P5 自定义法术支持 `boost` 和 `dispel`，可按组合强化同阵营单位或解除敌方对应的攻击、防御、命中与回避状态。预览显示中心的实际变化。范围结算先重算全组派生属性，再提交 MP、经验、移动和行动位。状态可跨回合保存和读回。[自定义属性强化与解除](../fdps/data-formats.md#自定义属性强化与解除)

  Windows x64 Release 通过 20 项无窗口及测试工具回归，WSL Ubuntu Release 通过 16 项，ASan 与 UBSan 通过 5 项。范围结算用例覆盖中心失效、第二个目标装备无效后的重试，以及同一次施法中的等级成长。独立夹具逐字节核对第 7 回合存档。

  Windows 通过 107 个 WGC 检查点，两套 WSL 构建各通过 258 个 X11 检查点。新增的 8 个检查点核对强化、解除、跨回合和保存读回。施法者攻击由 284 升至 326，敌方攻击由 133 降至 116。检测器版沿用两项 SDL 初始化泄漏抑制。窗口和测试进程均已清理。

  五份合成存档在三套构建中逐字节一致。Windows 和 WSL 原版资源回归各复核 15 个输入的 SHA-256。发布工具通过 36 项回归，114 个白名单源文件离线重建成功，产物通过两份合成存档和两份历史原版存档的只读预检。其余法术效果与发行预设仍待开发，DOSBox 实机对照及其他平台待验。验收记录存于 `build/fdps-status-spells-20261202/`。

- P5 自定义关卡支持 `revive` 单目标法术。以施法者的预定落点计算射程，目标须倒地且原格空闲。确认后提交移动、MP、经验和复活结果，目标按 HP 上限恢复并于下一回合获得行动资格。[自定义单目标复活法术](../fdps/data-formats.md#自定义单目标复活法术)

  Windows x64 Release 的 21 项非窗口回归通过，包含原版资源只读检查。WSL Ubuntu Release 通过 16 项无窗口回归及原版资源检查，ASan 与 UBSan 通过 5 项定向回归。无窗口用例核对落点冲突、目标原格在确认前被占用、取消和重试。独立夹具逐字节核对第 6 回合存档。

  Windows 通过 114 个 WGC 检查点，耗时 126.54 秒。新增 7 个检查点后，进程时限调至 145 秒，CTest 时限调至 160 秒。WSL Release 和检测器版各通过 265 个 X11 检查点，检测器版沿用两处 SDL 初始化泄漏抑制。测试后窗口和进程均已清理。

  三套构建写出的五份合成存档逐字节一致。独立解码确认第 9 回合的复活单位在原格恢复 42 点 HP，离场位已清除，MP 为 7，施法者 MP 为零。离线重建核对 114 个白名单源文件，产物只读预检通过两份合成存档和两份历史原版存档。Windows 和 WSL 原版资源各复核 15 个输入的 SHA-256，发布工具通过 36 项回归。其余法术效果与发行预设仍待开发，DOSBox 实机对照及其他平台待验。验收记录存于 `build/fdps-revive-20261202/`。

- P5 自定义关卡支持 `spell_source = learned`。编号法术同时检查活动单位位图、职业和最低等级。升级时用 `FRILEVUP.DAT` 引用的 `GETMGTAB.DAT` 记录按新等级授予法术。习得与成长、行动一次提交，位图随存档保存。[按习得记录开放法术](../fdps/data-formats.md#按习得记录开放法术)

  IDA、原始 LE 和重定位 LE 核对了 14 条指令及 8 个位掩码。安装归档及两盘分别核对 48 条成长表引用和 56 条有效习得槽。历史关卡 17 共 9 个回合，6 次升级前后的位图与表匹配，样本中的习得位均沿用此前状态。原程序、归档和历史存档共 14 个输入的 SHA-256 一致。取证存于 `tools/ida-out/fdps/spell-learning-20261202/`。

  Windows x64 Release 通过 20 项非窗口及测试工具回归，WSL Ubuntu Release 通过 16 项，ASan 与 UBSan 通过 5 项。用例覆盖确认前失去习得资格、多条条目中后续引用非法、失败后重试、编号 39 和下一回合存档往返。独立夹具逐字节核对第 6 回合存档。

  Windows 通过 116 个 WGC 检查点。WSL 的 Release 和检测器版各通过 267 个 X11 检查点，检测器版沿用两处 SDL 初始化泄漏抑制。合成关卡在 20 级时显示三项法术，升到 21 级并读档后可选择第 4 项复活。三个用例的图形进程均已清理。

  五份合成存档在三套构建中逐字节一致。第 9 回合存档解码确认施法者已习得编号 0、1、2、3、39，新增的编号 3 对应配置的复活，复活单位为 42 点 HP。Windows 和 WSL 的原版资源各复核 15 个输入的 SHA-256。发布工具回归通过 36 项，114 个白名单源文件完成离线重建，产物通过两份合成存档和两份历史原版存档的只读预检。其余法术规则和发行预设仍待开发，DOSBox 实机习得及其他平台待验。验收记录存于 `build/fdps-spell-learning-20261202/`。

- P5 编号法术可用 `table` 从安装归档的 `MAGICDAT.DAT` 读取 MP 费用。进入战场时核验全部引用，列表、MP 检查和实际扣费使用同一结果。无窗口回归覆盖首末记录、显式费用与表内费用混用、缺表、短表、零费用、失败后保留配置和刚好满足 MP 门槛。[使用表内法术费用](../fdps/data-formats.md#使用表内法术费用)

  IDA、原始 LE 和重定位 LE 在 20 条指令上核对一致。安装版与两盘各检查 40 条记录，费用范围均为 4 至 130。原版程序、三份归档及两份 IDA 数据库的输入摘要一致。

  Windows x64 Release 无窗口 20 项通过，WSL Ubuntu Release 无窗口 16 项和 ASan、UBSan 定向 5 项通过。Windows 首次窗口用例因应用混音积压丢帧退出，保留证据并完成清理。同判据重跑通过 116 个 WGC 检查点，WSL 两次各通过 267 个 X11 检查点，检测器沿用两处 SDL 初始化泄漏抑制。三个成功用例均核对列表显示 2 点费用，取消后 MP 为 3，施法后的存档中 MP 为 1。读回后复活单位可待机。五份合成存档在三套构建中逐字节一致，窗口进程均已清理。

  Windows 和 WSL 的原版资源各复核 15 个输入的 SHA-256。发布工具 36 项通过，114 个白名单源文件完成离线重建，产物通过两份合成存档和两份历史原版存档的只读预检。其他法术规则与发行预设仍待开发，DOSBox 实机施法和其他平台本轮待验。日志存于 `build/fdps-spell-table-cost-20261202/`，指令核对存于 `tools/ida-out/fdps/spell-table-cost-20261202/`。

- P5 编号法术可把射程填为 `table`。会话读取 `MAGICDAT.DAT` 中的普通射程，以预定落点和 `PROMAP.DAT` 第 0 行耗费筛选目标并在确认时复核。数值射程和范围半径按四向格距计算。射程码 0 及 16 以上在读取配置时报告错误。[使用表内普通射程](../fdps/data-formats.md#使用表内普通射程)

  IDA、原始 LE 与重定位 LE 在 23 条指令上核对一致。安装版和两盘各有 34 条普通射程记录、2 条零值和 4 条高值，两个表在三份归档中逐字节一致。6 个原版程序、归档及 IDA 数据库输入的 SHA-256 前后一致。

  Windows x64 Release 无窗口 20 项、WSL Ubuntu Release 无窗口 16 项和 ASan、UBSan 定向 5 项通过。初次缺表夹具先触发了移动路线校验，改为原地施法后对缺表诊断和原状态进行了独立核对。其他用例覆盖不可通行及零耗费格、耗费变化后拒绝确认、恢复后重试、射程与范围半径混用及不完整配置的回滚。

  Windows 通过 116 个 WGC 检查点，WSL 两套构建各通过 267 个 X11 检查点。检测器沿用两处 SDL 初始化泄漏抑制。战役读档后核对列表射程 2、落点冲突和耗费刚好达到上限的复活。三套构建的五份合成存档逐字节一致，测试窗口和进程均已清理。

  Windows 与 WSL 的原版资源回归各复核 15 个输入的 SHA-256。发布工具 36 项通过，114 个白名单源文件完成离线重建，产物通过两份合成存档和两份历史原版存档的只读预检。特殊射程、其余法术规则与发行预设仍待推进，DOSBox 实机施法及其他平台本轮待验。日志存于 `build/fdps-spell-table-range-20261202/`，指令核对存于 `tools/ida-out/fdps/spell-table-range-20261202/`。

### 2026-12-03 实施记录

- P5 自定义编号法术已接入 `MAGICDAT.DAT` 的直线射程。界面显示射程码减去 16 后的格数，以每条线上最近的有效敌方单位选择方向。预览标出同线的全部受影响单位。确认时重新检查方向和落点，再提交效果、移动、行动位及一次 MP 消耗。[使用表内直线射程](../fdps/data-formats.md#使用表内直线射程)

  IDA、原始 LE 与重定位 LE 在直线分派及收集的 42 条指令和零射程确认的 12 条指令上核对一致。以原版指令运行 56 个直线用例及 16 个零射程确认用例，覆盖四向边界、顺序、阵营、离场、光标还原、格标记和取消。三份归档的直线距离均为 4、7、7、15 格，零射程的落点耗费上限均为 6、8。6 个取证输入的 SHA-256 保持一致。

  Windows x64 Release 无窗口 20 项、WSL Ubuntu Release 无窗口 16 项和 ASan、UBSan 定向 5 项通过。会话回归覆盖地图边界、不可通行地形、按方向选择、有效单位变化后拒绝提交、取消、重试及未提交状态保留。

  Windows WGC 复测通过 119 个检查点，WSL 两套构建各通过 270 个 X11 检查点。X11 首两次存档比对发现旧预期漏计测试单位换位后的守卫伤害，已修正。Windows 首轮在法术列表检查前提前进入过关页，原用例复测通过。ASan 的 X11 用例沿用两处 SDL 初始化泄漏抑制。三套构建的五份合成存档各 22,987 字节逐字节一致，测试窗口和进程已清理。

  Windows 与 WSL 原版资源回归各复核 15 个输入的 SHA-256。发布工具 36 项通过，114 个白名单源文件完成 Windows 独立离线重建，产物通过两份合成存档和两份历史原版存档的只读预检。零射程接入、其余法术规则与发行预设仍待开发，DOSBox 实机施法与其他平台本轮待验。验收记录存于 `build/fdps-spell-special-range-20261202/`，指令核对存于 `tools/ida-out/fdps/spell-special-range-20261202/`。

- P5 自定义编号法术已接入表内零射程。会话使用 `MAGICDAT.DAT` 记录的 `0x04` 计算以预定落点为中心的地形耗费范围。战场显示受影响单位和损失合计。确认前可取消或改选落点，确认时复核路线、MP 和当前有效目标。[使用表内零射程](../fdps/data-formats.md#使用表内零射程)

  原版指令通过 20 个零射程分派用例、16 个确认用例及 128 个地形范围用例。分派用例在两处调用边界传入合成结果，验证落点、耗费上限及确认模式。地形用例完整运行原版地形搜索和目标收集，所得耗费、阵营和单位顺序与独立结果一致。另核对 34 条普通射程记录的 68 个分派用例，确认选中格的二次范围取 `0x04`，两次阵营筛选均取 `0x06`。

  Windows x64 Release 无窗口 20 项、WSL Ubuntu Release 无窗口 16 项和 ASan、UBSan 定向 5 项通过。回归覆盖缺表、无候选、改选落点、取消、动作互斥、地形变化后的重试和存档读回。首轮夹具的新增存档遗漏了独立读回和清理，补齐后 22,987 字节与独立编码一致。

  Windows WGC 复测通过 120 个检查点，两套 X11 构建各通过 271 个。场景核对两名敌方合计损失 84 HP 和 3 MP，确认前施法者仍有 6 MP。Windows 首轮在 F7 输入处停下，改用同一位置的后台点击后通过。ASan 的 X11 用例沿用两处 SDL 初始化泄漏抑制。五份合成存档跨三套构建逐字节一致，测试进程均已清理。

  Windows 和 WSL 的原版资源回归各复核 15 个输入的 SHA-256。发布工具 36 项通过，114 个白名单文件完成 Windows 独立离线重建，产物通过四份存档预检。新增的两个 Unifont 字形与上游一致，生成的 FD2 字模逐字节一致。普通射程的二次范围、其余法术规则与发行预设仍待接入。DOSBox 实机施法及其他平台本轮待验。验收记录存于 `build/fdps-spell-landing-range-20261203/`，原指令检查存于 `tools/ida-out/fdps/spell-landing-range-20261203/`。

- P5 自定义编号法术可将可选半径填写为 `table`。选中目标后，从该格按 `MAGICDAT.DAT` 的 `0x04` 和地形耗费计算二次范围，初选与二次范围共用 `0x06` 的阵营筛选。耗费上限为零时，二次范围包括零耗费路径能到达的格子。确认时复核范围并一次提交移动、效果和扣费，数值半径按四向格距计算。[使用表内二次范围](../fdps/data-formats.md#使用表内二次范围)

  复跑 68 个原版指令的普通射程分派用例和 128 个地形搜索及目标收集用例，结果与记录及独立计算一致。Windows 20 项及 WSL Release 16 项无窗口回归通过，WSL ASan/UBSan 的 5 项定向回归通过。用例验证了初选射程外的单位可从所选格纳入二次范围，也覆盖零耗费路径、阵营筛选、缺表、取消与确认前目标失效。两平台原版资源回归各复核 15 个输入的 SHA-256。

  Windows WGC 121 个检查点通过，WSL Release 与 ASan/UBSan 的 X11 用例各通过 272 个检查点。换盘后的合成战役核对区域标记、取消重选、回复、扣费及读回后的 MP 不足提示。三次运行中的五份存档逐字节一致。发布工具 36 项通过，114 个白名单源文件完成 Windows 独立离线重建，产物通过两份合成存档和两份历史原版存档的只读预检。其余法术规则与发行预设仍待接入，DOSBox 实机施法和其他平台本轮待验。验收记录存于 `build/fdps-spell-secondary-area-20261203/`。

- P5 自定义编号回复法术可将 HP 回复量设为 `table`，从 `MAGICDAT.DAT` 记录开头读入正的有符号基值。预览和确认都将其作为固定上限，再按目标缺失的 HP 计算实际回复量。错误引用会保留整组法术参数。无窗口用例验证了高字节非零的 300、零值、负值，以及费用、射程和范围的混合配置。[使用表内 HP 回复基值](../fdps/data-formats.md#使用表内-hp-回复基值)

  IDA、原始 LE 和重定位 LE 的 21 条指令一致。安装归档与两盘的 40 条记录一致。使用合成单位、记录和随机数，原版指令通过 192 个 HP 回复向量。75 个伤害分派向量另以合成地形和伤害应用回调验证符号、基值与成功率边界。3 份归档、`FDPS.EXE` 及两份数据库的 SHA-256 核对前后均一致。SDL 本轮接入回复基值，原版随机波动与命中规则的运行期接入仍待开发。[法术效果基值与成功率字段](../fdps/data-formats.md#法术效果基值与成功率字段)

  Windows 20 项、WSL Release 16 项无窗口回归通过，WSL ASan/UBSan 定向 5 项通过。Windows 的 121 个 WGC 检查点与 WSL 两种构建各 272 个 X11 检查点通过，均核对表内 60 点 HP 基值、取消重选、实际回复、扣费及读档。五份活动快照在三次运行间逐字节一致，测试窗口和进程均已退出。Windows 和 WSL 的原版资源扫描分别复核 15 个输入的 SHA-256。发布工具 36 项通过，114 个白名单源文件完成 Windows 独立离线重建，产物通过四份存档的预检。发行预设、DOSBox 实机施法及其他平台仍待验。验收记录存于 `build/fdps-spell-table-hp-20261203/`，取证脚本与日志存于 `tools/ida-out/fdps/spell-record-fields-20261203/`。

- P5 自定义编号回复法术可配置 `spell_hp_variance.N`。预览显示按目标缺失 HP 收窄的上下界。确认时完成各项校验后，按选中目标及其他单位索引的顺序分别取值。无窗口回归验证了取消、成长错误后重试、仅回复 MP 的目标、随机数顺序和读回实际回复结果。[配置 HP 回复波动](../fdps/data-formats.md#配置-hp-回复波动)

  原版状态路径复核了 8 条指令，并通过 288 个局部执行用例。使用合成记录、单位和随机数核对阈值边界、已有状态、职业及图标免疫样本和取值顺序。达到条件后才取第二个随机数并写入 2 或 3。取证涵盖状态分派与免疫函数的实际指令，命中规则的运行期接入仍待开发。

  Windows 20 项、WSL Release 16 项无窗口回归通过，WSL ASan/UBSan 定向 5 项通过。Windows WGC 的 122 个检查点和两种 WSL X11 构建各 273 个检查点通过。三次运行分别回复 56、55 和 50 点 HP，与各自的存档一致。三份波动存档除该 HP 字段和校验和外逐字节一致，另外五份存档逐字节一致。测试窗口和进程均已退出。

  Windows 和 WSL 的原版资源扫描各复核 15 个输入的 SHA-256。36 项发布工具回归及 114 个白名单源文件的 Windows 离线重建通过，产物完成三份合成存档和两份历史原版存档的只读预检。DOSBox 实机施法及其他平台待验。验收记录存于 `build/fdps-spell-heal-variance-20261203/`。

- P5 自定义编号伤害、吸收和限制行动法术可用 `spell_hit_chance.N` 指定命中率，或读取 `MAGICDAT.DAT` 对应记录的 `0x02` 字节。预览显示命中率，确认通过校验后逐个判定目标。全部未命中仍提交移动、MP 费用、行动位和配置的行动经验。命中率为 0% 或 100% 时直接确定结果。无窗口回归使用 50% 的阈值核对随机值 50 未命中、49 命中，以及范围内部分命中的实际吸收量。取消和成长校验失败均保留随机状态。未命中后推进回合，保存的 22,987 字节与独立编码一致。[配置法术命中率](../fdps/data-formats.md#配置法术命中率)

  Windows 20 项、WSL Release 16 项无窗口回归通过，WSL ASan/UBSan 的 5 项定向回归通过。两平台的原版资源扫描各复核 15 个输入的 SHA-256。原指令局部执行复跑核对了 75 个伤害向量和 288 个状态用例。36 项发布工具回归及 114 个白名单源文件的 Windows 离线重建通过。

  Windows 通过 125 个 WGC 检查点，两种 WSL 构建各通过 276 个 X11 检查点。三次运行均确认 100% 的限制法术生效，0% 的伤害法术扣除 1 点 MP，目标 HP 保持 360。五份固定存档跨三次运行逐字节一致，离线重建版通过三份合成存档和两份历史原版存档的只读预检。Windows 保留了列表确认、光标定位及提前退出三次失败的现场，修正用例的输入序列后复跑通过。全部测试窗口和进程均已退出。状态免疫尚待接入。DOSBox 实机施法及其他平台待验。记录存于 `build/fdps-spell-hit-chance-20261203/`。

- P5 自定义编号限制行动法术可用 `spell_immunity.N` 为指定职业和图标配置免疫。免疫目标仍可选，范围预览显示免疫数量与可能受限制的目标。确认时沿用先判命中、再应用免疫的顺序。免疫目标保留行动资格，施法者一次提交移动和费用。[配置限制行动免疫](../fdps/data-formats.md#配置限制行动免疫)

  Windows 仅运行 `fdps_spell_immunity` 和 `fdps_spell_immunity_window`，两项通过。WSL ASan/UBSan 运行同一无窗口用例并通过。用例覆盖编号校验、取消、MP 不足后重试、职业和图标免疫、混合目标，以及 50% 命中边界下免疫目标的取值顺序。全免疫后的 22,987 字节存档与独立编码一致。Windows WGC 通过 8 个检查点。首轮检查点把目标 MP 当成施法者 MP，改为核对目标身份后复跑通过，两个测试进程均已退出。新增字形与本地 Unifont 来源一致，FD2 字模生成结果逐字节一致。

  原版命中和免疫顺序沿用上一阶段的局部指令证据。DOSBox 实机施法及其他平台待验。定向验收记录存于 `build/fdps-spell-immunity-20261203/`，完整回归留在大阶段收尾。

- P5 将自定义编号伤害和吸收的表值绑定、战场预览、结算与存档纳入同一子阶段。正值按职业系数换算，负值按实战攻防换算，零值可施法。命中后按目标取一次伤害波动，吸收按实际扣除的 HP、MP 回复。固定伤害配置沿用原有结算。[使用表内伤害基值](../fdps/data-formats.md#使用表内伤害基值)

  Windows `fdps_spell_damage` 和 `fdps_spell_damage_window` 通过，WSL ASan/UBSan 的无窗口用例通过。验证覆盖绑定回滚、缺表、无效职业、取消、单体、范围、直线和零射程。部分命中后只有命中目标取伤害波动，致死后读回的 22,987 字节存档与独立编码一致。Windows WGC 通过 9 个检查点，14 份输入的哈希一致，本轮测试窗口和子进程已退出。首轮调整了缺表检查的落点和法术列表确认步骤，复跑通过。

  原版 LE 机器码执行通过 675 组系数、攻防、命中及扣血边界输入，16 条指令与 IDA 记录和两种 LE 映像中的字节一致。此对照使用合成单位、数据和取值，DOSBox 实机施法、Linux 原生窗口及其他平台待验。验收记录存于 `build/fdps-spell-damage-20261203/`，完整回归留在大阶段收尾。

- P5 自定义普通攻击通过 `strike = stats` 共用实战攻防、武器、职业暴击率和地形修正。玩家可预览命中后的扣血区间，敌方守备或追击可使用同一结算。一次攻击按命中、暴击和波动顺序取值，存活且符合条件的防守方可反击。双方生命、落点和行动位一起提交，成长校验失败时保留选择及随机状态。[自定义数值攻击](../fdps/data-formats.md#自定义数值攻击)

  Windows `fdps_physical_attack` 和 `fdps_physical_attack_window` 通过，WSL ASan/UBSan 无窗口用例通过。窗口首轮的按键驱动不接受 F7，改用进程绑定的战场按钮后通过 13 个 WGC 检查点，核对双方攻击、反击、下一回合和桌面存档。两种入口写出的 22,987 字节均与独立编码一致。14 份窗口输入通过哈希校验，两轮测试窗口和子进程已退出。

  444 条 IDA 指令与重定位 LE 映像一致。原版局部机器码通过 360 组命中、暴击和波动计算，另有 72 组反击条件通过。12 个地形系数与两种 LE 映像及共用冷定义一致。FDPS 发布清单定向用例通过，按白名单复制的 118 份输入在 Windows 离线重建成功，生成的地形表与本轮测试构建逐字节一致。FD2 现有生成数据通过 `--check`。

  本次验收覆盖单次出击和单次反击。定向验收记录存于 `build/fdps-physical-20261203/`。

- P5 将武器连击、异常生效与消退、攻击和反击演出、存档恢复合并为一个子阶段。自定义关卡用 `weapon_effects = table` 启用，以装备决定连击次数，可配置职业或图标免疫。状态先于命中判定，行动限制可阻止反击，中毒在回合交接时按 HP 上限扣血。双方生命、异常、落点、行动位和经验随一次攻击提交。[自定义武器效果](../fdps/data-formats.md#自定义武器效果)

  Windows Release 定向用例通过 6 项，WSL ASan/UBSan 无窗口用例通过 3 项，覆盖武器效果、数值攻防和共用免疫判定。Windows WGC 连续捕获分属两次交锋的 8 段攻击和反击，另通过 11 个界面检查点，覆盖异常显示、回合推进、保存及两步读回。初次截图发现异常提示与地形信息重叠，调整位置后通过。活动存档 22,987 字节与独立编码一致，14 份输入摘要一致。窗口测试的进程作业均报告无残留。

  345 条 IDA 指令与重定位 LE 映像一致。独立执行原版局部机器码通过 48 组武器异常取值和 216 组阶段倒计时输入，安装归档中的 120 条武器记录覆盖类型 0 至 4。两份 IDA 数据库、原版程序和安装归档的摘要一致。原版概率连击、阵营阶段调度及发行预设仍待接入和验收。DOSBox 实机战斗及其他平台原生窗口待验。定向验收记录存于 `build/fdps-weapon-effects-20261203/`，完整回归留在大阶段收尾。

- P5/P6 将独立战役预设、发行入口读取、只读预检和双盘窗口验收合并为一个子阶段。主配置用 `[campaign] preset` 引用关卡规则和剧情配置，起始及后续快照路径以预设所在目录为准。保存入口保护预设及其声明的快照。`--check-campaign` 沿关卡链检查快照、地图、规则引用和结局媒体。[独立战役预设](../fdps/data-formats.md#独立战役预设)

  Windows x64 Release 定向用例 `fdps_campaign_preset`、`fdps_save_merge` 和 `fdps_campaign_window` 全部通过。窗口从独立工作目录启动，核对关卡 17 到 18 的双盘交接、取消与重试、CD2 保存读回、缺少结局音轨后的重试，以及播放完毕和跳过后的菜单返回。125 个 WGC 检查点通过，完整影片记录 192,000 个双声道采样帧，23 份输入摘要一致，三次窗口运行均正常退出。

  WSL ASan/UBSan 的预设和存档合并用例 2 项通过。白名单中的 118 份源码输入在 Windows 离线重建成功，重建程序通过同一预设检查。验收使用合成战役。正式战役内容、DOSBox 实机对照、Linux 原生窗口及其他平台待验。记录存于 `build/fdps-campaign-preset-20261203/`，完整回归留在大阶段收尾。

- P5/P6 将自定义队伍进度交接、预设预检、跨盘和存档读回放在同一子阶段。`carry = party` 按两关名册的角色编号承接已结算资金和角色进度，后备成员取名册，已部署成员取活动记录。下一关提供站位、地形和临时状态，匹配单位的派生属性按承接的装备重算。候选准备失败、取消和错盘时保留已结算战场。[跨关保留队伍进度](../fdps/data-formats.md#跨关保留队伍进度)

  Windows x64 Release 的 `fdps_campaign_preset`、`fdps_campaign_handoff` 和 `fdps_campaign_handoff_window` 通过。WSL ASan/UBSan 两项无窗口用例通过。合成战役在 CD1 的落点事件将资金从 125 增至 167，取消交接和错盘重试后，CD2 准备页仍显示 167。两种入口写出的 22,987 字节均与独立编码一致，覆盖名册重排、后备成员、阵亡、同编号敌人和保留字节。

  首轮窗口操作和保存通过，错盘模拟重写测试介质导致修改时间核对失败。改用独立换盘目录后通过 12 个 WGC 检查点，6 份输入摘要与修改时间一致，两轮窗口和子进程均已清理。本轮验收使用合成战役。正式战役端到端、DOSBox 实机和其他平台的原生窗口待验。记录存于 `build/fdps-campaign-handoff-20261203/`，完整回归留在大阶段收尾。

- P5/P6 将过关剧情分支、奖励、重试、战役预检和两盘窗口流程纳入同一子阶段。`[victory.<关卡号>.<步骤号>]` 在生成下一关快照之前执行，复用演出、对白、资金和存活分支，并可发放物品。资源修复后从中断步骤继续，跨盘取消后沿用已提交的结算状态。`--check-campaign` 核对可达步骤的引用。[过关剧情与奖励](../fdps/data-formats.md#过关剧情与奖励)

  Windows x64 Release 定向用例 6 项通过，WSL ASan/UBSan 的无窗口用例 4 项通过。窗口验收覆盖原有交接和合成过关流程，共 30 个 WGC 检查点。缺少动画时暂停并拦截存档，补齐后走跳过分支发放物品 0。完成对白、取消换盘并重试后，CD2 准备页显示 200 资金。保存的 22,987 字节与独立编码一致，读回后触发 CD2 结局，跳过影片返回主菜单。两次窗口运行的作业均报告无残留。

  首轮修正了坏配置用例的换行处理，并将已支持的表内法术伤害语法改为正向断言，相关用例复跑通过。验收使用合成战役，正式战役流程、DOSBox 实机及其他平台的原生窗口待验。记录存于 `build/fdps-campaign-victory-20261203/`，完整回归留在大阶段收尾。

- P5/P6 将过关路线选择、跨盘交接、结局重试和只读预检合并为一个子阶段。`route = victory` 允许各剧情分支选择下一关快照或当前盘结局。预检遍历所有去向，允许分支汇合到同一模板，并检查循环、缺少媒体和分支快照的写保护。[过关路线](../fdps/data-formats.md#过关路线)

  Windows x64 Release 定向回归 5 项通过，WSL ASan/UBSan 无窗口定向回归 4 项通过。Windows 首轮一个无窗口用例因测试模块的导入顺序失败，修正后复跑通过。25 个 WGC 检查点覆盖跳过动画后获奖并进入 CD2、取消换盘重试、存档逐字节读回，以及播完动画后留在 CD1 并补齐结局音轨重试。写出的 22,987 字节与独立编码一致，7 份测试输入未变，窗口和驱动进程已退出。

  本轮使用合成战役，正式战役端到端、DOSBox 对照和大阶段完整回归待验。测试日志存于 `build/fdps-campaign-routes-20261203/`，窗口报告存于 `build/fdps-linux-desktop-20261202/windows/test-artifacts/fdps-campaign-victory/victory-trq49r8r/`。

- P5/P6 将双盘战役的资源预检、发布入口和离线重建纳入同一子阶段。`--check-campaign` 复用运行时读取器检查关卡入场、酒馆、法术和离场演出，并核对回合与到达格事件的触发点和各分支。显式曲目在所属光盘上检查 Vorbis 格式与起始采样。[战役预检](../fdps/data-formats.md#独立战役预设)

  Windows x64 Release 与 WSL ASan/UBSan 各通过 5 项定向回归。两套用例在 CD1 有同名音轨时检查 CD2 缺轨和坏轨，补齐后验证两盘各自的音轨可解码。首轮构建发现公共音频头缺少 `stdbool.h`，补齐后两套构建及回归通过。

  Windows 本地包核对 206 个文件的大小及摘要，包含 118 份白名单源码输入。包内源码和 SDK 离线重建后通过战役预检。本地包程序通过 25 个 WGC 检查点，含换盘取消与重试及两种结局。通过 `play.cmd` 复核同一战役并读回关卡 18 的快照，22,987 字节与独立编码一致。图形作业报告无残留。[Windows 本地包](../tools/windows-release.md#fdps-sdl-本地包)

  本轮验收使用合成战役。正式战役端到端、DOSBox 对照、其他平台的原生窗口及大阶段完整回归待验。日志和清单存于 `build/fdps-campaign-preflight-20261203/`。

- P6 的 Windows WGC 和 WSL Ubuntu Xvfb 用例共用一条合成双盘战役流程。从正式桌面入口启动，在同一进程内核对过关演出补齐后重试、物品奖励、换盘取消和重试、CD2 保存、双向跨盘读档以及两盘结局。CD2 结局播完后返回菜单。重新开局，补齐 CD1 结局音轨后再播放并跳过。

  Windows 与 WSL 的 Release 构建均通过 `fdps_campaign_victory` 和 `fdps_campaign_victory_window`。每平台通过 30 个窗口检查点，保存的 22,987 字节与独立编码一致，30 份输入摘要及修改时间一致。两轮应用混音均核对了双向读档后的同号异盘曲目及菜单音乐恢复。CD2 结局完整播放各记录 192,000 个双声道采样帧，CD1 结局在跳过后停止。两轮测试进程均正常退出，Windows 图形作业无残留。首轮 Windows 过早发送音频采集信号导致超时，改在菜单播放后发信号，复跑通过。

  共用的 Linux 桌面入口复跑 `fdps_desktop_window` 通过 276 个 X11 检查点，16 个测试进程均正常退出。Windows 在省略 FFmpeg 参数时通过同样的窗口和存档检查。日志存于 `build/fdps-campaign-e2e-20261203/`。正式战役端到端、DOSBox 对照、其他平台的原生窗口及大阶段完整回归待验。

- P6 将原版自然换盘和 SDL 活动存档交接放在同一轮验收。Windows x64 的 DOSBox-X 2026.10.01 从关卡 17 第 13 回合的实测存档进入战场，经普通攻击取得胜利。确认原版拒绝 CD1、接受 CD2 并请求物理轨 07 后，从关卡 18 的战场保存第 1 回合。43 个 WGC 检查点通过，63 个来源摘要一致。新存档的 22,987 字节与本轮写入缓冲区及已归档的自然换盘存档一致。

  SDL Release 用上述两份存档通过 22 个 WGC 检查点，分别验证两个读档方向的取消、重试与确认。每次恢复后移动光标一格，两份新存档逐字节核对除光标与校验和之外的内容，并通过 `--check-resume` 读回。两盘在测试配置中都选用物理轨 07，7 个应用混音片段分别匹配当前盘、目标盘或 CD1 菜单曲。17 份 SDL 输入通过摘要核对。另有 `fdps_save_merge`、`fdps_resume`、`fdps_campaign_handoff` 三项定向回归通过。[复测入口](../tools/gui-testing.md#windowswgc-和后台输入)

  首轮 DOSBox 达到 220 秒的进程时限，延长后在新隔离目录复跑通过。SDL 初次投递读档发生在原盘入场动画结束前，增加「返回」按钮的画面检查后通过。各轮进程作业均报告无残留。日志存于 `build/fdps-reference-handoff-20261203/`。本轮原版运行验收覆盖关卡 17 到 18 的交接。正式战役端到端、其余原版场景、其他平台和大阶段完整回归待验。

- P6 的战役预检复用播放解码器逐帧检查结局。后续帧损坏时报告盘号、影片名和帧号。安装归档含 `PLYPHASE.SAF` 时也检查入场动画的全部记录。合成双盘配置复现旧版放行损坏的结局末帧。新版拒绝损坏的 AFM 第 60 帧和 SAF 第 2 帧，修复后预检通过，两次失败均保留输入。

  Windows x64 和 WSL Ubuntu 各通过 5 项无窗口定向回归。双盘结局窗口用例各通过 30 个检查点，核对 22,987 字节存档及 30 份输入指纹，两个进程均正常退出。Windows 另通过生产命令完整解码本机 CD2 结局的 1,291 帧。安装归档的入场 SAF 通过 35 帧和全部图块的只读核验，两次取证共核对 4 份媒体输入。日志存于 `build/fdps-campaign-media-20261203/`。完整战役、其余 DOSBox 对照、其他平台和大阶段完整回归待验。

- P6 的战役入口、战场读档和过关交接在提交候选前绑定战斗规则。检查使用目标盘轨号范围、目标地图及安装数值表。规则校验失败时保留当前挂载、战场、剧情奖励和候选。补齐法术表后可直接确认，或取消过关交接后重试。[战役开始与交接](../fdps/data-formats.md#自定义战役的开始与结局)

  Windows 旧候选的窗口截图复现了缺表后仍进入 CD2。修复后 Windows x64 通过 4 项无窗口和 4 项窗口定向回归，WSL Ubuntu 通过 4 项无窗口回归及 ASan/UBSan 的双盘窗口用例。双盘用例各通过 36 个检查点，核对两次缺表拒绝、修复后的入场数字及说话单位、两张盘的结局。两平台写回的 22,987 字节存档一致，各自核对 31 份输入指纹，测试进程均正常退出。Windows 首次复测的窗口驱动不接受 F8 键值，改用界面上的重试按钮后通过。WSL 沿用 SDL X11 初始化的两项泄漏抑制。

  验收使用合成战役。日志和存档对照存于 `build/fdps-campaign-stage-rules-20261203/`。完整战役、其余 DOSBox 对照、其他平台和大阶段完整回归待验。

- P6 新增四关合成战役窗口验收。通过「新游戏」、CD1 同盘过关、过关换盘、CD2 保存退出、重新启动后确认续档、CD2 同盘过关和结局返回菜单。三个落点事件累计增加 91 资金。两份活动快照逐字节核对资金、角色养成、目标关卡站位、手工槽和保留区。

  旧构建复现 `--update-save` 可覆盖内联战役的关卡模板。修复后 `--update-save` 和 `--merge-save` 均拒绝写入，21 份输入在两平台分别通过指纹复核。Windows 首次窗口测试检查了本关配置未显示的经验值，改为核对单位图标与生命值，并在存档中核对完整养成数据。

  Windows x64 Release 和 WSL Ubuntu 各通过 5 项定向回归。四关用例在两平台分别通过 20 个窗口检查点，两份 22,987 字节的存档跨平台一致，4 个进程均正常退出。Windows 结局另保留 53 张连续 WGC 画面。既有双盘结局用例同时通过两平台曲目和混音检查。本轮日志和跨平台存档摘要存于 `build/fdps-campaign-progression-20261203/`。正式战役端到端、其余 DOSBox 对照和大阶段完整回归待验。

- P6 冻结同一份源码候选，同时构建 `fd2sdl` 与 `fdpssdl`，启用两套原版资源回归和原生窗口测试。Windows x64 Release 首轮通过 100 项，`launcher_window` 的 GLSL 画面采集为全黑。当前候选和 P1 已验候选的补采均为全黑，补采结束后 console 和 session 显示通知均为关闭。临时恢复显示后，同一 Release 候选定向复跑通过 31 个 WGC 检查点，确认滤镜改色、配置写回和无效滤镜回退。显示需求已在原申请线程撤销，最终两路显示通知均恢复为关闭。Windows 共核对 101 个注册用例。

  WSL Ubuntu Release 的 80 项无窗口回归和 6 项 Xvfb 回归全部通过。FD2 原版资源窗口用例覆盖路径设置、待机、攻击和致死。FDPS 桌面、过关分支及四关续档用例分别通过 276、36 和 20 个画面检查点。两平台均通过 FDPS 原版资源扫描。

  FD2 与 FDPS 的 Windows 发布白名单分别通过 297 和 118 份源码输入核对。FDPS 本地包的 206 个载荷文件通过大小与 SHA-256 校验，随包 SDK 在独立副本离线重建成功。包内 `play.cmd` 和重建程序均通过四关合成战役预检和本机原版首关存档预检。发布依赖扫描在无原版目录的工作树消除了路径警告，扫描结果与修复前逐字节一致，并继续拒绝经 junction 指向受保护目录的输出。

  重建版另用已归档的 DOSBox-X 关卡 17 和 18 活动快照复测双向跨盘恢复。22 个 WGC 检查点与 7 段音轨取证通过。写出的两份 22,987 字节存档核对了光标以外的数据，17 份参照输入与已归档摘要一致，图形作业清理后无残留。

  本机原版关卡 0 的存档通过只读预检。仅配置安装目录和两盘路径时，战役预检返回 `Campaign has no start_save`。原版全关卡事件编排、开局预设和连续通关仍待完成。本轮平台为 Windows x64 和 WSL Ubuntu。构建、测试、显示恢复和本地包记录存于 `build/fdps-p6-closeout-20261203/`，结果汇总见其中的 `closeout-summary.json`。

- P6 将续档路径纳入[战役预检](../fdps/data-formats.md#独立战役预设)。旧版预检通过后，保存入口仍会拒绝指向下一关模板或光盘目录的配置。预检现复用实际保存的路径保护，能报告冲突的续档路径。回归覆盖带 `..` 的模板别名、预设、光盘目录和环境变量覆盖，核对预检输入及输出目录。

  Windows x64 Release 和 WSL Ubuntu 各通过 4 项无窗口定向回归及四关双盘窗口用例。两个窗口用例各通过 20 个检查点，跨平台核对两份 22,987 字节的存档一致，4 个进程均正常退出。Windows 当前构建另通过本机原版关卡 0 的只读存档预检，14 份输入的 SHA-256 一致。日志存于 `build/fdps-campaign-save-preflight-20261203/`。本轮验收范围为续档路径、合成战役和原版存档读取。

## 8. 风险、待逆向确认项与开放决策

| 项目 | 当前状态与风险 | 建议方案 |
|---|---|---|
| 自然剧情下的归档访问 | 安装版启动归档已实测。关卡 17 自然胜利后核对地图 45、17、18 的 12 次安装归档实读，以及关卡 18 的 CD1、CD2 盘号读取顺序。 | 核对其余关卡和失败分支的归档访问。 |
| `FDPS.EXE` 换盘提示与跨盘读档机制 | 原版活动快照从标题和战场均已实测 CD1 到 CD2，手工槽已实测 CD2 到 CD1。关卡 17 自然胜利后按提示换入 CD2，验证了关卡 18 入场与音轨请求。SDL 战场状态页已用这两个关卡的原版快照验收跨盘读档和重试。 | P4/P6 将存取档接入战斗循环，验收过关交接。 |
| 数字音效来源及 AIL 句柄 | 已核对 WAV、SAF PCM 的提交入口及八个句柄的停止范围。`Icon%04d.wav` 在已核对的 204 个脚本中无调用。 | 核对原版实际触发、句柄复用后的输出、响度和声像。 |
| 仓库名称与双游戏对外组织 | 仓库根名仍为 `fd2sdl`，但同时产出 `fd2sdl` 与 `fdpssdl` 两个程序。 | 保留现有仓库名与 `fd2sdl` 目标名不变，避免破坏已有脚本、CI 与构建缓存；在根 `README.md` 与 `docs/README.md` 中并列说明两款程序的构建与使用方法。 |
| 跨平台启动与打包覆盖节奏 | 现有 `fd2sdl` 已支持 6 个平台；`fdpssdl` 数据体积更大（硬盘 + 双 CD + 音轨合计数百 MB），在 Web（IndexedDB／ZIP）和移动端导入时体积压力显著高于 FD2。 | 第一版聚焦桌面平台（Windows／Linux，并保持 macOS 可构建），移动端与 Web 对三目录与大体积音轨的导入策略待桌面版主流程稳定后另立子计划。 |
