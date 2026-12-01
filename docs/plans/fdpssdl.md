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
| 数字音效（SFX） | 嵌套原始 8-bit 11,025 Hz 无头样本，双 AIL handle | RIFF WAV（`MISC.VFS/BASEWAV.VFS` 9 个、`BONUS.WAV`、`EARQU.WAV` 与三部 `.AUD` 为 11,025 Hz 8-bit 单声道；`LEVUP.WAV` 为 22,050 Hz 8-bit 单声道） | 复用统一音频宿主与 PCM 捕获，但 SFX 播放核须支持按 WAV 头动态识别采样率（至少 11,025／22,050 Hz）；`Icon%04d.wav` 来源待逆向确认。 |
| 背景音乐（BGM） | XMIDI + `SAMPLE.AD`（Nuked OPL3 + OPL AIL model） | 红皮书 CD 音轨（MSCDEX `INT 2Fh` `AX=0x1500/0x1510`）；CD1 有 21 条音轨（Track 02–22），CD2 有 15 条音轨（Track 02–16），两盘音轨哈希互不相同 | `fdpssdl` 不链接 OPL3／XMIDI；改用独立转储工具输出 `.ogg`，运行时通过 `stb_vorbis` 流式解码接入 `MUSIC` 总线。 |

### 2.3 硬盘安装、CD1 与 CD2 文件分布实查

核对 CD1 中的 `INSTALL.BAT`、硬盘目录 `D:\DOS\FDPS` 以及两张 CD 镜像的 ISO9660 文件清单，结果如下：

1. **官方 `INSTALL.BAT` 拷贝到硬盘的文件**：`DOS4GW.EXE`、`FDPS.EXE`、`FACE.CEL`、`ICON.CEL`、`FIELD.VFS`、`FIELD1.VFS`、`FIELD2.VFS`、`BACKGRND.VFS`、`FIGHT.VFS`、`FIGACT.VFS`、`ICONANI.VFS`、`MISC.VFS`、`*.DIG`、`SETSOUND.EXE`、`AILDRVR.LST`，并生成 `Disk.No`。`INSTALL.BAT` **未**拷贝 `FD.EXE`、`FD1/FD2/END.{VID,AUD}` 与 `PACK.VFS`（本机 `D:\DOS\FDPS` 中另存有三部 `.VID`/`.AUD` 和 `FD.EXE` 的副本，但 `fdpssdl` 必须按原版光盘路径兼容仅运行官方安装后的目录）。
2. **CD1（`FDPS1.bin`，卷标 `DISK_1`，32 个文件 + 21 条音轨）**：包含上述全部安装源、三部 FMV 文件（`.VID`/`.AUD` 与 `FD.EXE`），以及 CD1 版 `PACK.VFS`（82,658,897 字节，24 个条目，内含 `PASS.DAT = "1\r\n"`）。
3. **CD2（`FDPS2.bin`，卷标为空，9 个文件 + 15 条音轨）**：包含相同的三部 FMV 文件与 `FD.EXE`、CD2 版 `PACK.VFS`（82,658,243 字节，24 个条目，内含 `PASS.DAT = "2\r\n"`），以及仅存在于 CD2 的 `PACK1.VFS`（139,466,029 字节，文件头含 `XXX.ARJ`／`ARCHIVE.RAR` 字节，是否被 `FDPS.EXE` 打开或仅作占位待逆向确认）。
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
    input/                    # input.{c,h}、bindings.{c,h}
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
  fd2/                        # 现 src/ 下 FD2 专属模块迁入此处（archive/image/shape/figani/bgm/field_*/scene_*/title/save/static_data/main.c）
  fdps/                       # 新增 FDPS 专属模块（vfs/cel/saf/wav/fmvideo/disc/cd_audio/table_data/text/map/save/title/field_*/town_*/main.c）
data/
  static/                     # 保持 FD2 既有路径不变，避免冲击现有冷数据生成器与历史测试
  fdps/                       # 若 FDPS 存在内置于 FDPS.EXE 的冷表或事件图，按同规范存放 JSON
docs/
  plans/fdpssdl.md            # 本计划文档
  fdps/                       # 新增 FDPS 格式、逆向语义、原版参照身份与工具说明
  generated/fdps-ida/         # 新增 FDPS 的 IDA 规范产物与 SHA256SUMS（与 FD2 的 ida-canonical 互不干扰）
tests/
  common/                     # 共用层单元测试（settings/input/gamepad/clock/audio_lifecycle/cdda_vorbis 等）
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
| 拆出纯核心后共用 | `vga` | 将纯 320×200 显存、6-bit 调色板、8-bit DAC、SDL／GLSL 呈现、帧定时与 `input` 抽为 `fd_vga_core`；把 FD2 专属战场视觉字段（`field_water_*`、`dialog_visual`、`field_page`、`field_visual` 等）保留在 `src/fd2/vga_fd2.h` 中包装 `fd_vga_core`。 |
| 拆出纯核心后共用 | `animation` → `afm` | 剥离对 FD2 `fd2_archive` 的耦合，抽出按内存块或流式帧读取的 AFM V1.00 字节码播放器 `src/common/video/afm.{c,h}`，供 FD2 `ANI.DAT` 和 FDPS `FD1/FD2/END.VID` 共用。 |
| 拆出纯核心后共用 | `font` → `glyph16`、`save` → `save_crypto` | 抽出 16×16 1bpp 32 B 字模绘制原语，以及 `0x59cb` XOR 密钥流与求和校验原语；上层文本控制码与存档槽位业务各自归 `src/fd2/` 与 `src/fdps/`。 |
| 参数化后共用 | `settings`、`bindings`、`input`、`host_files`、`launcher` | 引入 `fd_game_profile`，由各游戏在入口处提供：应用标识、默认配置文件名（`fd2sdl.cfg`／`fdpssdl.cfg`）、默认存档名（`FD2.SAV`／`FDE.SAV`）、环境变量名（`FD2SDL_*`／`FDPSSDL_*`）、设置项表（共享 H／P 项 + 各游戏专属 R 项与路径项）、受保护只读目录列表及资源完整性检查回调。`setup_font.py` 同时扫描 `src/launcher/`、`src/common/settings/`、`src/fd2/profile.c` 与 `src/fdps/profile.c`，确保两作引导界面字形无遗漏。 |
| 音频核心共用、后端隔离 | `audio`、`audio_dig`、`cdda_vorbis`、`bgm` | 两作共用 `audio.c` 的主线程唯一 owner、设备选择、主音量、静音、PCM 取证与 `MUSIC`/`SFX` 总线调度。**许可证隔离**：`nukedopl3.c`（`LGPL-2.1-or-later`）与 `bgm.cpp` 仅链接到 `fd2sdl`；`stb_vorbis.c`（MIT／Public Domain）与 `cdda_vorbis.c` 仅链接到 `fdpssdl`。`fdpssdl` 因此不携带 LGPL 静态链接约束，同时两作分别在 `THIRD_PARTY_NOTICES.md` 与对应发布清单中准确登记各自依赖。 |

### 3.3 根 CMake 开关与发布工具联动

- 根 `CMakeLists.txt` 提供两个目标开关：`FD_BUILD_FD2`（默认 `ON`）与 `FD_BUILD_FDPS`（默认 `ON`）。常用命令 `cmake -S . -B build/windows -A x64` 默认可同时构建 `fd2sdl` 与 `fdpssdl`，单目标迭代可使用 `--target fd2sdl` 或 `--target fdpssdl`。
- 同步更新以下受目录重组影响的文件：
  - `CMake/*.cmake` 与 `tools/static_data/setup_font.py` 的源文件列表和 `DEPENDS`。
  - `tools/package_windows_release.py` 与 `tools/record_windows_release.py` 的源码白名单（支持 `src/common/`、`src/fd2/`，后续为 `fdpssdl` 提供独立打包入口或 `--target fd2sdl|fdpssdl` 参数，不混入无关游戏源码与第三方库）。
  - `.github/workflows/release.yml` 与平台工程（如 `src/platform/android/app/build.gradle`）对源码路径的引用。
  - `tests/` 中直接 `#include` 生产 `.c` 文件的单测路径，以及 `tools/tests/` 的路径断言。

## 4. 三目录配置、固定布局与双 CD 切换设计

### 4.1 三目录逻辑模型与第一版固定布局

由于 FDPS 的硬盘安装文件、CD1 数据与音轨、CD2 数据与音轨三者独立且存在同名异容文件（两张 CD 均有 `PACK.VFS` 与各自独立的 `track02..NN` 音轨），运行时内部统一持有三个只读资源根目录：

| 逻辑目录 | 对应内容 | 第一版固定布局默认路径 |
|---|---|---|
| 硬盘安装数据（`hdd_dir`） | `BACKGRND.VFS`、`FIELD.VFS`、`FIELD1.VFS`、`FIELD2.VFS`、`FIGACT.VFS`、`FIGHT.VFS`、`ICONANI.VFS`、`MISC.VFS`、`FACE.CEL`、`ICON.CEL` | `<game_dir>` 本身（与原版安装目录一致） |
| CD1 数据与音轨（`cd1_dir`） | CD1 的 `PACK.VFS`、FMV 文件（`.VID`/`.AUD`）及转储音轨 `audio/track02.ogg` 至 `audio/track22.ogg` | `<game_dir>/cd1` |
| CD2 数据与音轨（`cd2_dir`） | CD2 的 `PACK.VFS`、FMV 文件（`.VID`/`.AUD`，以及待逆向确认的 `PACK1.VFS`）及转储音轨 `audio/track02.ogg` 至 `audio/track16.ogg` | `<game_dir>/cd2` |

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
  1. 停止当前 CD-DA 音轨播放并释放 `stb_vorbis` 流（避免切换瞬间跨盘读文件句柄）。
  2. 关闭当前光盘的 `PACK.VFS` 及任何未关闭的光盘文件流。
  3. 切换 `active_disc` 并校验目标盘 `PACK.VFS`／`PASS.DAT`。
  4. 后续所有光盘文件读取（`PACK.VFS`、FMV `.VID`/`.AUD`）与音轨编号（Track `N`）自动指向新盘目录。
- **触发切换的场景**：
  - **流程中跨盘**：复现 `FDPS.EXE` 换盘检测点（具体触发章节、是否弹出原版换盘提示画面待逆向确认）。当原版要求放入另一张光盘时，宿主可按原版提示节奏呈现并在确认后自动完成虚拟换盘（或无打断切换，保留配置项或按原版确认键推进，待逆向查清原版提示界面后定稿）。
  - **读档跨盘**：从 `FDE.SAV` 读取属于另一张光盘进度的存档时，按存档章节／盘片需求自动切换到对应光盘并验证，再加载场景资源与对应光盘的 CD 音轨。

## 5. CD 音轨转储工具与 `stb_vorbis` 播放方案

### 5.1 独立 CD 音轨转储工具（`tools/fdps/dump_cd_audio.py`）

工具仅用于玩家或开发者从合法自备的原版光盘镜像本地转储音频，**仓库和发布包均不包含任何转储后的 `.ogg` 文件**。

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
  - 可选生成 `tracks.json`（记录源 `.cue`/`.bin` 摘要、各轨起止 LBA、时长、原始 PCM SHA-256 与编码参数），便于核验转储完整性；另可提供可选 `--extract-data` 子命令，从 `TRACK 01 MODE1/2352` 只读提取 CD1／CD2 光盘数据文件到 `cd1/` 与 `cd2/`，方便从原始镜像一键准备固定布局目录。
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

| 阶段 | 范围与核心交付 | 验收标准与提交门 |
|---|---|---|
| **P0：逆向基线与格式锁定** | 建立 `FDPS.EXE` 与 `FD.EXE` 的 `idalib` 数据库与 LE 静态校验；完成首批核心逆向（启动、MSCDEX、`PACK.VFS`／`PASS.DAT`、双 CD 切换边界、`VFS`/`CEL`/`SAF`/`MPL`/`DTL`/`ATR`/`COD`、`FDE.SAV`、`FDETXT`），输出 `docs/fdps/data-formats.md`、`docs/fdps/cd-and-audio.md` 与 `docs/generated/fdps-ida/`。 | 独立 LE 校验全部通过；用纯 Python 解码器无报错解析本机全部 HDD `.VFS`/`.CEL`/`SAF`/`MAP`/`FDE.SAV` 及两盘 `PACK.VFS`，并形成只读身份清单。 |
| **P1：目录重组与共用层抽离** | 按 3.1 节重组 `src/common/`、`src/fd2/`、`CMake/` 与 `tests/`；引入 `fd_game_profile`，将 `vga_core`、`afm`、`settings_core`、`host_files`（多根写保护）、`save_crypto`、`glyph16` 抽离为共用层；同步更新 `setup_font.py`、发布白名单与测试引用。 | 仅做结构重构、不改 FD2 玩法。当前平台 `fd2sdl` 构建通过，原有全部 CTest（含原版资源测试与 WGC 图形测试）100% 通过，Windows 发布包白名单校验通过。 |
| **P2：CD 音轨转储工具、`stb_vorbis` 与三目录／换盘框架** | 实现 `tools/fdps/dump_cd_audio.py`（`.cue`/`.bin` → `.ogg` 编解码与只读保护）；接入 `src/third_party/stb/stb_vorbis.c` 与 `src/common/audio/cdda_vorbis.{c,h}`；建立 `fdpssdl` 最小 CMake 目标、`fdps_profile`（三目录配置 + 第一版固定布局）、引导界面适配与 `src/fdps/disc.{c,h}` 虚拟光驱换盘机制。 | `tools/tests/` 新增转储工具单测通过；本机实测对 `FDPS1.cue`/`FDPS2.cue` 转储到临时目录可生成全部 21+15 首 `.ogg` 并可被 `stb_vorbis` 正常解码；`fdpssdl` CTest 覆盖三目录解析、固定布局推导、写保护拒绝、`PASS.DAT` 校验、CD1↔CD2 切换与缺轨安全降级；启动设置窗口 WGC 检查通过。 |
| **P3：资源解码器、片头过场与标题流程** | 实现 `vfs`、`cel`、`saf`、`wav` 与 `fmvideo`（共用 AFM V1.00 + RIFF WAV 音画同步，播放 `FD1`/`FD2`/`END`）；实现 `fdpssdl` 启动片头、标题画面、主菜单（新游戏／继续／读档）与标题 CD 音轨播放。 | 全量原版资源扫描单测通过（覆盖全部 HDD `.VFS`/`.CEL` 与两盘 `PACK.VFS`）；Windows 上完成 `fdpssdl` 与 DOSBox 原版标题菜单的 WGC 画面对照及音效／CD 音轨触发验证。 |
| **P4：地图渲染、文字对话与基础战场主循环** | 实现 `FDETXT.FON`/`FDETXT*.TXT` 对话系统、`MAP`/`MPL`/`DTL`/`ATR`/`COD` 地图加载与 24×24 地形／单位渲染、`FDE.SAV` 完整读写与活动快照恢复；接入战场浏览、光标、镜头、移动寻路、回合推进与首关开场流程。 | `FDE.SAV` 保留式读改写回归通过（与原版双向兼容、保留未知字节）；首关开场、地图浏览与移动取消完成无窗口回归及 DOSBox 画面／存档对照。 |
| **P5：战斗、法术、物品、AI、准备页与事件系统** | 基于 9 张外部 `.DAT` 数值表与逆向结论实现完整物理攻击、`SAF` 战斗动画、法术与物品效果、敌方 AI、升级与转职、商店／教堂／酒馆准备页、关卡事件（`ICON*.DAT`、`WIN*.DAT` 等）及战场 CD 音轨切换。 | 覆盖战斗计算、RNG 顺序、AI 决策、物品／法术提交、准备页服务和存档往返的定向回归；选取代表性战斗与准备场景完成 DOSBox 对照。 |
| **P6：双 CD 全流程通关、结局与收尾验收** | 贯通 CD1 到 CD2 换盘点、跨盘读档、全关卡事件、最终结局与 `END.VID/AUD` 播放；执行大阶段代码审查、精简共用接口、完善用户文档与更新日志（`CHANGELOG.md`、`README.md`、`docs/README.md`、`THIRD_PARTY_NOTICES.md`）。 | `fd2sdl` 与 `fdpssdl` 两套完整保留回归全绿；完成 CD1→CD2 虚拟换盘、跨盘读档与换盘后文件／音轨读取的端到端验收；如实标注未实测平台与待验范围。 |

## 8. 风险、待逆向确认项与开放决策

| 项目 | 当前状态与风险 | 建议方案 |
|---|---|---|
| `PACK.VFS` 与硬盘 `.VFS` 的真实加载关系 | 实查发现两盘 `PACK.VFS` 内的 `FIELD.VFS`、`ICONANI.VFS` 互不相同，且与硬盘文件也存在字节差异；CD2 还独有 139 MB 的 `PACK1.VFS`。若在未逆向确认前硬编码查找顺序，可能读错文本或关卡数据。 | 列为 P0 最高优先级逆向项：通过 `FDPS.EXE` 中所有文件打开调用链确认硬盘文件、CD `PACK.VFS` 与 `PACK1.VFS` 的真实使用范围，再冻结运行时资源路由与校验清单。 |
| `FDPS.EXE` 换盘提示与跨盘读档机制 | 尚待逆向确认原版何时检查 `PASS.DAT`、换盘提示界面是静态图还是文本、读档时是否允许直接跨越 CD1／CD2。 | P0 查清换盘入口后，在 P2 先完成底层 `disc_switch` 与 `PASS.DAT` 校验能力，P6 按原版逻辑精准接通换盘提示与自动切换。 |
| `Icon%04d.wav` 及其他音效来源 | `FDPS.EXE` 中存在 `Icon%04d.wav` 格式串，但本次在 8 个硬盘 `.VFS` 顶层仅观测到 `MISC.VFS` 的 12 个 RIFF WAV（含 `BASEWAV.VFS` 9 个）及 `FIGHT.VFS` 1 处 `RIFF`。需确认其真实归属或是否为废弃代码。 | P0 追踪该字符串引用点，区分实际生效音效与未调用残留。 |
| `FDPS` 音轨转储与 CD 数据准备体验 | 玩家原始介质通常是 `.cue`/`.bin` 镜像或光盘；第一版要求 `cd1/`、`cd2/` 目录与转储 `.ogg`，手工操作步骤较多。 | 在 `tools/fdps/dump_cd_audio.py` 中除 `.ogg` 转储外，提供可选的数据提取参数，让用户可从两套 `.cue`/`.bin` 一键生成完整的固定布局目录（保持原镜像只读）。 |
| 仓库名称与双游戏对外组织 | 仓库根名仍为 `fd2sdl`，但同时产出 `fd2sdl` 与 `fdpssdl` 两个程序。 | 保留现有仓库名与 `fd2sdl` 目标名不变，避免破坏已有脚本、CI 与构建缓存；在根 `README.md` 与 `docs/README.md` 中并列说明两款程序的构建与使用方法。 |
| 跨平台启动与打包覆盖节奏 | 现有 `fd2sdl` 已支持 6 个平台；`fdpssdl` 数据体积更大（硬盘 + 双 CD + 音轨合计数百 MB），在 Web（IndexedDB／ZIP）和移动端导入时体积压力显著高于 FD2。 | 第一版聚焦桌面平台（Windows／Linux，并保持 macOS 可构建），移动端与 Web 对三目录与大体积音轨的导入策略待桌面版主流程稳定后另立子计划。 |
