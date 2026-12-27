# 数据文件格式规范

本文维护原版二进制布局和已确认的读取语义；实现进度见[总计划](https://github.com/soarqin/fd2sdl/blob/373e5c0bd21454793a20fc62ecb8addb18055dba/docs/plans/development.md)。✅ 只表示对应格式或字段已有证据，不代表场景实现与原版验收全部完成；⚠️ 表示仍有待确认项。

部分早期取证保留了历史指令／窗口地址，不能直接当作 canonical VA 查询。函数入口以[规范命名表](../reverse-engineering/function-names.md)为准，换算见[地址映射](../reverse-engineering/address-mapping.md)。

## 1. .DAT 归档容器格式 ✅

全部 11 个 `.DAT` 文件共享此容器格式。

### 1.1 结构

```
偏移        长度      字段              说明
────────────────────────────────────────────────────────
0x00        6         magic             固定 "LLLLLL"（0x4C × 6）
0x06        4         offset[0]         首条目数据偏移（u32 LE）
0x0A        4         offset[1]         第二条目偏移
...
0x06+4*N    4         gap               11 个顶层样本中的间隙，不强制嵌套容器具有
offset[0]   变长      entry[0] data     条目 0 数据
offset[1]   变长      entry[1] data     条目 1 数据
...
文件末尾             entry[N-1] data   末条目数据
```

### 1.2 读取算法

```python
def parse_dat(data):
    assert len(data) >= 10 and data[:6] == b"LLLLLL"
    fsize = len(data)
    table_end = u32_le(data[6:10])
    assert 10 <= table_end < fsize
    offsets = []
    i = 0
    while True:
        pos = 6 + i * 4
        if pos + 4 > table_end:     # 不把首条目内容继续解释成偏移表
            break
        o = u32_le(data[pos:pos+4])
        if o >= fsize:              # 越界 → 结束
            break
        if offsets and o <= offsets[-1]:  # 非递增 → 结束
            break
        offsets.append(o)
        i += 1
    # 条目大小
    entries = []
    for idx, o in enumerate(offsets):
        nxt = offsets[idx+1] if idx+1 < len(offsets) else fsize
        entries.append(data[o:nxt])
    return offsets, entries
```

### 1.3 关键性质

- **无独立 count 字段**：条目数通过"越界/非递增即终止"判定。
  （曾被误判的字段实为 offset[0]。）
- **11 个顶层样本均有 4 字节间隙**：`6 + N*4 + 4 == offsets[0]`；不外推为所有嵌套容器的要求。
- 偏移为**绝对文件偏移**，严格递增。
- 末条目大小 = `文件大小 - offsets[-1]`。
- 实现侧以首条目偏移作为表的读取上界，并保留越界／非递增终止规则；不把顶层四字节间隙作为所有嵌套资源的硬性要求。`tests/fd2/resource_test.c` 覆盖无间隙合成夹具、11 个原版顶层归档及标题／地形解码兼容性。

### 1.4 各文件清单

| 文件 | 大小 | 条目数 | offset[0] | offset[-1] |
|------|------|--------|-----------|-----------|
| TITLE.DAT | 23377 | 7 | 0x26 | 0x5975 |
| TAI.DAT | 94917 | 56 | 0xea | 0x166d1 |
| FDTXT.DAT | 120502 | 34 | 0x92 | 0x1caea |
| BG.DAT | 624564 | 56 | 0xea | 0x95063 |
| FDMUS.DAT | 80367 | 20 | 0x5a | 0x133b9 |
| FDFIELD.DAT | 243169 | 99 | 0x196 | 0x3b52b |
| FDOTHER.DAT | 3382481 | 103 | 0x1a6 | 0x3399d1 |
| FDSHAP.DAT | 3557794 | 66 | 0x112 | 0x3644f2 |
| DATO.DAT | 1979029 | 136 | 0x22a | 0x1df7aa |
| ANI.DAT | 2437547 | 9 | 0x2e | 0x24a18e |
| FIGANI.DAT | 15310188 | 408 | 0x66a | 0xe99d69 |

## 2. 子格式规范

### 2.1 图像格式（TITLE.DAT / BG.DAT）✅ 头部 + RLE + 调色板

```text
偏移   长度   字段
0x00   2      width   (u16 LE)，如 320
0x02   2      height  (u16 LE)，如 200 / 100
0x04   变长   pixels  (RLE，8bpp 索引色)
```

目标大小为 `width × height` 字节。依据 `blit_image_clipped @0x4e98d`，逐行解释控制字节 `c`，其中 `count = (c & 0x3f) + 1`：

| 控制字节 | 类型 | 行为 | 行宽消耗 | 额外数据 |
|---|---|---|---|---|
| `0x00..0x3f` | RUN | 同值连续写入 | count | 1 字节 val |
| `0x40..0x7f` | RUN stride-2 | 同值隔字节写入，间隙保留 | count × 2 | 1 字节 val |
| `0x80..0xbf` | LITERAL | 逐字节复制 | count | count 字节 |
| `0xc0..0xff` | SKIP | 保留已有目标像素 | count | 无 |

SKIP 和 stride-2 未写位置不是强制置零；新建零底图中才自然表现为零。旧摘要将 SKIP 误写为 RUN，会多读一字节并导致后续数据错位，不能继续使用。

SDL 解码器在写入前校验整条指令跨度，拒绝超行、截断和尾随数据；宽高必须为正。实现和损坏资源回归见 `src/fd2/image.c`、`tests/fd2/resource_test.c`。原版 19 张图及 500 张合法合成图的局部机器码差分见 [9.5 报告](../reverse-engineering/ida-bytecheck-9.5.md#rle-原版机器码执行对照)，其范围限于像素解码分支，不代表完整合成或全部 BG 条目等价。

调色板与图像流分离：

- 256 色 VGA 6-bit RGB（每分量 `0..63`），共 768 字节；按 `(v << 2) | (v >> 4)` 扩展为 8-bit。
- 当前调色板指针在 object2 `DS:0x3a65`。`res_load @0x111ba` 按文件名、旧指针和 entry index 读取资源，不是文件 handle 接口。
- 标题图为 FDOTHER[7] 的嵌套 sub[0]，固定使用 FDOTHER[8] 调色板；片头的资源选择、ANI 插入和闪电切换只在[启动流程](../reverse-engineering/boot-flow.md)维护。

战场水色由中性 `sub_4E31C @0x4e31c` 直接更新 DAC224..239。canonical object3 `0x60003` 的93字节有效读集，后45字节恰重复前15个 RGB；因此48字节的16个 RGB6 周期可表达全部16个窗口，不能把未读尾部猜成声明数组大小。有效读集 SHA-256 为 `ff85b2a737b4e838d24fba73331de7d52815f1f87f6d940f339e5d1fd6e74198`。FDOTHER[0] 同区初始颜色的每分量少1，不是运行中的合法 cycle0，不得靠放宽像素容差混同。状态 `0x60000/0x60002` 分别为低16位 last tick／phase；全部 fixup 引用均在 helper 内，活动 Load 不重置。表与C常量可由 `tools/audit_fd2_water.py` 再生产核对。
- 样本：标题图为 320×200，BG[0] 为 320×100。

### 2.2 音乐格式（FDMUS.DAT）✅

IFF/EA IFF 8510 容器，Miles AIL 的 XMIDI。

```
条目结构（交替）：
  3 字节哨兵: 20 0D 0A  (" \r\n")
  IFF 块: FORM <size:u32> XDIRINFO <data...>
          FORM <size:u32> XMID <data...>
```

- 外层 `.DAT` 共 20 项：15 项有效 `FORM/XMID`，5 项为 `20 0d 0a` 哨兵。
- 块类型：`XDIRINFO`（目录信息）、`XMID`（XMIDI 序列）。
- stage 曲目表位于 canonical 数据 VA `0x51e63`（primary）及 `0x51e81`（alternate），各 30 字节；通过现有 LE loader 按 VA 提取。已核原版文件中的 primary 起点为 file `0x76e77`，两表完整 60 字节 SHA256 为 `55279696aca0a053c4e94ea451d486beb8a1e11594008a0236a556b62c5afb50`：
  - primary：`19,19,19,19,3,19,19,19,3,4,19,19,19,19,3,19,4,19,19,3,19,3,4,19,3,19,4,19,19,8`
  - alternate：`12,12,1,12,6,12,12,1,6,4,12,1,12,1,6,12,8,12,12,6,12,6,8,12,6,1,8,1,1,8`
- `field_turn_cycle_run @0x1a30b` 按 stage 索引两表；stage 0 和 stage 1 均为 primary track 19、alternate track 12。旧 file `0x76e73` 对应 VA `0x51e5f`，处于 VA `0x51e5d` 的 DWORD relocation source 中间；它的前四字节不是配置前缀。不得用旧 `file - 0x10e00` 生成所谓 `code0_offset`。切曲实现与原版音频验收仍分别登记，不能由静态取表升格为运行通过。

### 2.3 动画格式（ANI.DAT；FIGANI.DAT 另列）

Amiga AFM（Animation File Manager）V1.00。

```
条目头: "AFM - Animation File Manager Version 1.00 Copyri..."
0xa5  u16  frame_count
0xa7  u16  width       # 启动动画为 320
0xa9  u16  height      # 启动动画为 200
0xab  u16  screen_size # 启动动画为 0xfa00
随后每帧：
  u16 data_len
  u16 command_count
  u16 reserved0
  u16 reserved1
  u8  commands[data_len]
```

- `ANI.DAT`：9 个启动／场景 AFM 条目，由 `animation_play @0x20421` 读取。每帧先解码，再等待完整 `frame_delay`；不能扣除解码／上传耗时。启动调用顺序、调色板和 delay 见[启动流程](../reverse-engineering/boot-flow.md)。
- `FIGANI.DAT` 使用独立的 part 目录格式，见下一小节；不能从 AFM 外推其指令或播放语义。
- 已确认的启动 AFM opcode；以下函数均为 canonical VA：

| opcode | handler | 语义 |
|---|---|---|
| 1 | `afm_opcode_palette_raw @0x36e57` | 原始 0x300 字节调色板 |
| 2 | `afm_opcode_palette_rle @0x36e65` | AFM 调色板 RLE |
| 4 | `afm_opcode_fill_framebuffer @0x36ee0` | 单色填充 64000 字节显存 |
| 5 | `afm_opcode_copy_framebuffer @0x36f08` | 原始 64000 字节显存 |
| 6 | `afm_opcode_rle_framebuffer @0x36f24` | AFM 显存 RLE：`0xc0..0xff` 为 run，低 6 位为重复次数 |
| 7 | `afm_opcode_sparse_pixel @0x36f69` | 稀疏单点写入：`(offset:u16, value:u8)` |
| 8 | `afm_opcode_sparse_run @0x36f82` | 稀疏等值 run：`(offset:u16, len:u8, value:u8)` |
| 9 | `afm_opcode_sparse_literal @0x36fac` | 稀疏 literal：`(offset:u16, len:u8, bytes...)` |

#### FIGANI part 目录

依据 `sub_2EB9F @0x2eb9f`、`sub_2EBE1 @0x2ebe1`、`sub_30E9D @0x30e9d` 及本地全部 408 项资源。合法空条目为精确的三个字节 `00 00 0a`；其余条目有 8 字节头、`part_count` 个小端 DWORD 相对偏移及各 part。首偏移必须等于 `8 + part_count * 4`，后续偏移有序且不越界，末 part 延续至条目末尾。

| 位置 | 大小 | 已确认用途 |
|---|---|---|
| 头 `+0` | 1 | part 数量 |
| 头 `+1/+2/+4` | 各 1 | 分层模式、intro 结束索引、声音 bank selector；由具体播放分支解释 |
| 头 `+3/+5..7` | 4 | 原样保留，不能按当前演员填默认值 |
| part `+0/+2` | 各 2 | 无符号绘制坐标，不是宽高 |
| part `+4/+5/+6/+7` | 各 1 | effect 标记、cue、duration、分层标志 |
| part `+8` | 1 | 保留字节 |
| part `+9` | 可变 | 带 WORD 宽高的既有 RLE 图像；最小 part 长度为 13 字节 |

严格解析同时验证所有 part 的 RLE；保留显式颜色 0 与 SKIP 的区别。全部原资源为 264 个非空条目、144 个空哨兵，共 2,118 个 part。`intro_end > part_count` 或 `duration == 0` 不单独构成容器损坏：播放器必须根据自身循环检查准入，FX2 的零 duration 保留原 BYTE 计时回绕，不能补成 1。

普通FULL法术0..9选择 `unit_id*3+2`，仅该条为空哨兵才退到+1；派生24／28..31固定+2，复合32..35固定+1，不套普通fallback。31没有正常技能赋值源，资源格式可解析不等于该技能开放。`0x30e9d`在intro内每遇 `part+4==1`扣一次费用，允许零个／多个标记与WORD回绕。派生caller另按intro后的part marker推进HP，duration0也保留此写点；不能把unit9的一次扣费推广为全部角色。最终empty或intro越界仍在相应播放前拒绝；解析与动作准入分别由 `figani.c` 和Game／演出服务维护。

### 2.4 地形图块（TAI.DAT）✅ RLE 图像

56 个条目，每个条目均可按 §7 的通用 RLE 图像格式解码：

```
偏移   长度   字段
0x00   2      width   u16 LE，多数为 154/155
0x02   2      height  u16 LE，多数为 39/41/42
0x04   变长   RLE 像素流
```

TAI.DAT 使用 FDOTHER.DAT[0] 调色板显示。条目内容是战斗/地形相关的大尺寸图像，不是战场网格底图的直接来源。战场网格底图已确认来自 FDSHAP.DAT 的 24×24 帧包，见 §2.5/§2.8。

### 2.5 战场地图（FDFIELD.DAT）✅ 地图条目

99 个条目，每 3 个条目为一组，共 33 张战场地图：

| 组内条目 | 用途 |
|----------|------|
| `stage*3 + 0` | 地图网格 cell 表 |
| `stage*3 + 1` | stage metadata：地形包编号、阶段事件表、cell 事件表、单位模板 |
| `stage*3 + 2` | 单位/对象 placement：按模板序号提供坐标，末 WORD 原样保留 |

SDL 读取地图、metadata、placement 和地形包编号时，先检查关卡编号能否换算成组内条目，再检查该条目是否存在。地形包按 FDSHAP 中完整的条目对计数。超出范围的编号返回失败，避免无符号乘法回绕后误读其他资源。

地图网格条目：

```
偏移   长度   字段
0x00   2      grid_w   u16 LE，如 24
0x02   2      grid_h   u16 LE，如 24
0x04   4*N    cells    每格 1 个 u32 LE，N = grid_w * grid_h
```

反编译 `FUN_00010580 @0x3804c` 中以 `cell & 0x03ff` 读取 `terrain_id`，并用 `DAT_00003a69 + terrain_id * 4` 读取 FDSHAP 奇数条目的地形属性表。组内第 1 个条目的首字节是 FDSHAP 地形包编号；原版以 `*LAB_00003a55 * 2` 加载 FDSHAP 偶数条目的 24×24 地形帧。

stage metadata 条目（`stage*3+1`）当前确认：

```
偏移   长度       字段
0x00   1          shape_index，FDSHAP 地形包编号
0x01   1          deployment_count，出阵位置数量
0x02   1          template_count，实际消费的模板数量
0x03   16*3       turn_events：u8 turn, u8 action, u8 phase
0x33   16*2       cell_lookup：u8 event_code, u8 match_arg
0x53   16*3       cell_actions：u8 mode, u16 param；behavior 5 以 actor +0x3d 作为 0-based cell action slot，到达对应 lookup 格后，mode<2 写 actor +0x31/+0x32，mode 0 还把 param 作为 item ID 加入首个空库存槽
0x83   26*R       unit_templates，原始模板区；R=(size-0x83)/26，实际仅消费前 template_count 条
```

`field_cell_event_lookup @0x13a44` 将 cell 第 2 字节低 5 位解释为 1-based `cell_lookup` ID；SDL 对已确认的16项作边界校验。ID 为0、地形 flags `&0x60!=0`、event code 为`0xff`或`match_arg`不符时不命中。命中只覆盖 `DS:0x1a8f` 的单个 pending code，未命中不清旧值；它不执行 handler。`field_actor_path_play @0x13488` 的四方向共享尾每步都以 match0 查询，玩家和AI共用，没有event-free AI分支；完整路径保留最后一次匹配，后续未命中仍保留。AI normal common tail 再作最终格match1，随后acted与全表方向reset，side1／0 outer才按当前pending调用`DS:0x1b91`的handler，再执行stage handler。

依据为已发布伪C及原始object1共享尾 `0x13167..0x1317a`、唯一pending写点`0x13a95`和AI尾`0x13e6c..0x13e88`；此前「AI不查沿途」说明已撤回。pending不进入原版单位或存档，不是FIFO。AI outer每个raw actor起点清slot，handler返回后不自动清；末actor的值可能留到玩家controller，后者分派后才明确清。handler收到actor index，执行时actor已在最终格；SDL诊断的source slot与最终x/y分别保留。

玩家由`field_player_unit_action @0x18890`入口清pending，成功COMMAND先acted、再最终lookup1；`field_controller_input @0x117e7`经过stage与必要phase后，读取当时共享slot分派并清空。普通COMMAND取消重入入口清slot，下级目标取消保留。SDL异步阶段的续行仅保存actor与等待标志，不写SAV、不保护pending值；等待期间拒绝保存，活动恢复成功清续行，失败保持。具体顺序与未支持分支见[session约束](../systems/battle-session.md)。

placement 条目（`stage*3+2`）当前确认：

```
偏移   长度       字段
0x00   2          count，u16 LE
0x02   6*count    records：u16 x, u16 y, u16 annotation（原样保留，不作模板查找键）
```

原版 `field_unit_stage_template_append @0x10c50` 以**相同模板序号**读取 placement 的 x/y WORD，写入单位坐标时取低字节；不按末 WORD 或模板 ID 搜索。`field_actor_group_append @0x10b4e` 仅遍历 metadata byte 2 指定的有效前缀；`field_stage_initialize @0x1088d` 从该前缀之后读取玩家出阵坐标。末 WORD 与模板 ID 在许多记录中相同只是资源现象，不能作为通用关联规则。例如 stage 32 前五个模板 `(side,id)` 为 `(2,48),(2,66),(2,0),(0,0),(0,4)`，同序 placement 为 `(7,5,48),(10,5,66),(8,42,0),(4,46,0),(13,47,4)`。

stage0／31原始模板区各31条、byte2为30；stage32原始40条、有效前缀也为30。全部33组共1,899条资源模板，其中1,887条实际前缀与同索引placement均配对；12条未消费尾保留，不额外构造。stage0从placement序号30起的四个玩家位置为 `(7,20),(10,21),(8,22),(11,23)`，ID由新游戏队伍提供。G2的Game／Scene／group构造已沿该前缀与索引合同，完整来源及旧差异见[准备语义 §9](../reverse-engineering/common-preparation-semantics.md#9-追加发现原模板计数和-placement-索引合同)；实现与各场景原版验收仍分别登记。

SDL 运行时使用 `fd2_field_unit` 保留原版 `DAT_00003a45` 的 0x50 字节记录布局，单位数组也保持 0x50 字节步长；步态帧和模板来源序号属于 SDL 派生状态，存放在旁路数组中。DOSBox 运行时捕获的 `field_unit_stage_template_append @0x35e6e` 证明，26 字节模板不是直接复制到 record `0x06..0x1f`：placement 提供 `x/y`，模板 byte `0/1/4` 提供 side、unit ID、level，byte `5..12` 被重排为 8 个装备槽，byte `13..16` 写入 record `0x1a..0x1d`，其他已确认 AI 字段写入 `0x31..0x36/0x3d`。模板 byte `0x15` 只由 group loader 用于选择加入批次，不存入 0x50 字节记录；SDL 通过 `source_template_indices` 旁路数组保留来源和 group 查询。

`field_turn_event_check @0x3fa27` 将 turn event 的 byte 0 与当前回合 `DAT_00003bef` 比较，将 byte 2 与当前 phase 比较，再用 byte 1 对 `DS:0x1b91` 执行间接调用。该表已确认为战场 action 表：FD2 object1 fixup 的 target offset 直接是 object 内偏移，前四项对应 code0 `0x24531/0x2460b/0x24673/0x246cd`（dual `0x34531/0x3460b/0x34673/0x346cd`）的独立剧情入口。DOSBox 运行时表首项为 `0x190531`，其机器码与 `code0 0x24531` 一致。所有已检查调用点都按 cdecl 传入一个 32 位 actor index（回合事件固定传 0），调用后由调用者执行 `add esp,4`；handler 使用普通 `ret`，返回值未使用。

原版阶段顺序由 `field_turn_cycle_run @0x3f51f` 确认为 side 2（玩家）→ side 1 → side 0（敌方）→ 回合数加一。stage 0 与 stage 31 的四条有效记录均为 `(turn,action,phase)=(3,0,1),(4,1,0),(5,2,0),(6,3,1)`。SDL stage 0 先事务化提交 action `0..3` 的持久状态：action 0 依次加入 group 3/7 并执行 script 7/8，action 1 加入 group 4 并执行 script 3，action 2 加入 group 5 并执行 script 4，action 3 加入 group 6 并执行 script 6；任何分组或脚本校验失败都会回滚单位表和镜头。交互演出再从 notice 保存的提交前单位数、镜头和焦点建立临时 session，逐格重放镜头与移动：action 0 先加入 group 3、再平移镜头并播放 FDTXT fragment 11，随后加入 group 7、播放 fragment 3；action 1/2/3 播放 fragment 4/5/6；只有原版调用 `field_actor_group_arrival_effect @0x57bad` 的 action 1/2 使用 FDOTHER[9] 的 12 帧 LMI1，action 0/3 直接显示新增 group。演出终态必须逐记录匹配已提交单位表，成功后清除 `presentation_deferred`；未知 action 继续安全失败。

stage 0 的初始单位顺序为 4 名玩家，再加入模板 group 1 和 group 2，各 4 名敌军。`field_actor_group_append @0x35d6c` 按模板 byte `0x15` 选择 group，并为每个模板调用 `field_unit_stage_template_append @0x35e6e`；后者是已确认的通用 stage 单位构造器，会填写身份、装备、基础属性、HP/MP 和移动字段，再调用战斗派生重算。此前 `apply_stage0_baseline()` 只是捕获样本，现已由 `src/fd2/field_unit_base.c` 的通用表驱动派生替代。

战场底图映射：

```
shape_index = FDFIELD[stage*3 + 1][0]
frames      = FDSHAP[shape_index * 2]
attrs       = FDSHAP[shape_index * 2 + 1]
terrain_id  = cell & 0x03ff
base_frame  = frames[terrain_id]
```

标准基础层渲染 `field_view_render_tiles @0x3710c` 会按 `attrs[terrain_id].flags` 选择动画帧：`0x08` 优先并加 `DAT_00003a40*2`，否则 `0x10` 加 `DAT_00003c0b/2`，否则 `0x04` 加 `DAT_00003a40`。`DAT_00003a40` 每个 BIOS tick 翻转，`DAT_00003c0b` 约每 5 tick 推进一步。遮挡格重绘（`map_tile_blit_visible @0x37cda`）在 `flags & 0x80` 时绘制后一帧；若同时有 `0x08`，先加 `DAT_00003a40*2` 再取后一帧，形成与基础层配套的建筑、树冠等遮挡层。

### 战场选择框与移动范围

选择框资源已确认，不在 FDICON 或 FDSHAP 中：

- `FDOTHER.DAT[1]` 是 `24×24`、20 帧的 shape sheet，格式为 `u16 width, u16 height, u16 count, u32 offsets[count]`，帧流使用 24×24 shape RLE。`field_selection_sprite_blit @0x3790b` 按 `DAT_00003a4d + 6 + frame*4` 取帧，并以透明 SKIP 规则画到 `(cell-camera)*24`。普通战场模式 1 使用 frame 0；模式 2 使用 frame 1；模式 3..5 用 frame 1..18 组合十字、两格和三格范围轮廓。
- `FDOTHER.DAT[2]` 是战场图形指令菜单的 78 帧 offset-table sheet。条目开头直接是 `u32 offsets[78]`，不是上述带 6 字节头的 shape sheet；每帧为 `u16 width, u16 height, raw indexed pixels[width*height]`。frame `48/49/51/52` 为 `24×16`，其余为 `24×20`；前 12 帧按 `attack/magic/item/wait × normal/highlight/disabled` 排列，即 `frame=command_id*3+state`。通用 primitive 为 `field_command_menu_open @0x1741c`、`field_command_menu_close @0x176b4`（canonical VA）。它们以焦点格左上角为基准；打开四相位的末帧为上 `(0,-18)`、左 `(-24,2)`、右 `(24,2)`、下 `(0,22)`，每相位位移分别为 5／6／6／5 px。关闭使用独立初值，不是打开坐标的简单倒序。静止的 `field_command_menu_draw @0x179d5` 使用上 `(0,-20)`、左 `(-24,2)`、右 `(24,2)`、下 `(0,24)`，不能用打开末帧代替。开合帧仅计算 `command_id*3+disabled*2`，静止时才叠加选中高亮相位；原版机器码执行验证见 [`../reverse-engineering/ida-bytecheck-9.5.md`](../reverse-engineering/ida-bytecheck-9.5.md#菜单机器码执行对照与修复)。打开和关闭都播放 FDOTHER[31] SFX 8。空焦点、次级菜单、设置页和单位 action 都复用这些 primitive，但业务状态与 selector 分派保持独立。
- `field_player_command_execute @0x18d8c` 从 `DS:0x1ed5` 取得 `{0,1,2,3}`，依次表示 attack、magic、item、wait。attack 在没有已装备武器或合法目标时禁用；magic 在 `field_unit_magic_list_build @0x1c269` 返回 0 或 actor `+0x27 != 0` 时禁用，移动后的额外门见18890；item 在 `field_unit_inventory_count @0x1b8a6` 返回 0 时禁用；wait 始终可选。方向键直接选择上／左／右／下四项，禁用方向不改变当前选择。确认后索引 1 调用 `field_player_magic_command_execute @0x1cff0`，索引 2 调用 `field_player_item_command_execute @0x1bbdc`，索引 3 进入待机收尾；取消返回 `-1`，由上层决定是否恢复移动前状态。这里使用完整函数的规范VA，旧`*_core`只是Watcom序言后的主体，不作为独立入口。
- `FDOTHER.DAT[3]` 是 `LMI1` 容器，但其 23 帧不是图像：每帧严格为 256 字节，作为 palette index translation LUT。基础 tile 使用 `shape_blit_palette_lut_24x24 @0x7322a`：RUN/LITERAL 执行 `dst=lut[src]`，SKIP 也执行 `dst=lut[dst]`，因此整格现有像素都会变色；遮挡帧改用 `shape_blit_palette_lut_transparent_24x24 @0x732b6`，其 SKIP 才保留目标像素，避免映射下方单位。
- `field_view_render_tiles @0x11eee` 检查路径 node offset `0x07`。值为 `0xff` 时正常绘制；可达格则使用上述 LUT 重绘完整 24×24 地形。20 相位 LUT 索引表位于 canonical `0x51a97`（object2、`DS:0x1a97`），原始字节为 `00 01 02 03 04 05 06 07 08 09 0a 09 08 07 06 05 04 03 02 01`，每 3 个 BIOS tick 前进一步。G4 以严格 LE 原字节独立复核并迁入 `data/static/fd2/tables/runtime.json`；此前 SDL 的 `08 01 00 ...` 来自旧地址视图，不能作为此表依据。
- `field_stage_transition_effect @0x4982c` 不使用上述 phase 表，而是直接读取同一 FDOTHER[3] 容器的 LUT frame `9→1`。`field_transition_lut_mask @0x4725a` 对 312×192 field buffer 组合应用整圆、下半圆和上半中央矩形 mask；每帧增加 radius，帧间隔 5 ms，结束后等待 500 ms 并渐暗。
- `field_earthquake_effect @0x4673b` 调用 `field_view_render_scaled @0x44776` 构造 3 帧。`DS:0x2096..0x20b6` 确认的 `(x_offset,y_offset,step)` 为 `(72,-128,128)`、`(128,128,131)`、`(0,0,128)`；播放顺序是 `0,1,2,1` 循环 60 帧。
- 绘制顺序是基础地形及范围 LUT → FDOTHER[1] 选择框 → 单位 → 经过同一 LUT 的 FDSHAP 遮挡层。因此选择框可被单位和树冠遮挡；原版没有 SDL 旧实现中的稀疏范围内框或路径十字。

本地 DOSBox 第一关实机截图与 SDL 截图确认，frame 0 位于所选单位下方，移动范围表现为地形本身的循环色调变化；SDL 实现位于 `src/fd2/field_visual.[ch]` 和 `src/fd2/field_game.c`。

普通场景的单位由`sub_127E0 @0x127e0`按单actor绘制，上移6px；全表caller另处理地形遮挡。COMMAND的`field_command_menu_draw @0x179d5`在四向图标之后仅重画当前actor，不再重铺遮挡层，所以其头部覆盖上方图标末6行。SDL共用一个单actor函数供全表与COMMAND调用，最后仍按312×192视区裁边。

acted按flags bit7选择`sub_4E1A6 @0x4e1a6`，仅把实际写入的sprite颜色映为`(color&7)+24`，cursor保持原色。真实FDICON的1680帧已逐RLE复核，repeat／alternate／literal的opaque0均为0，缓存0可保持为skip；可用`tools/audit_fdicon_opaque_zero.py`复跑，资源版本变化时应重新验证该条件。SDL使用576字节临时栈buffer映色，不修改共享bank或单位记录。raw26的横向抖动和完整特殊状态视觉仍未验收。

### 战场格子与单位信息面板

`field_cell_info_panel_draw_entry @0x3ff07` / `field_cell_info_panel_draw @0x3ff11` 在标准战场刷新中绘制常驻面板：

- FDOTHER[5] frame 130 是 `69×34` 底板，frame 131/132 是正负号。frame 31..40 是满 HP 数字 `0..9`；受伤时改用 frame 42..51 的另一组数字颜色。
- 面板默认位于逻辑坐标 `(5,161)`。光标进入视窗左下区域时移到 `(246,161)`；进入右下区域时移回左侧，避免遮挡光标。
- 左侧按 `map_cell_info_at` 返回的原始 terrain ID 绘制 24×24 FDSHAP 基础帧，不应用地图层动画相位。光标格存在可见单位时，再叠加该单位 `cache_class*12+idle_phase` 的 FDICON 帧；面板 sprite 不随单位朝向或移动步态变化。下方显示三位当前 HP，并以最大 HP 选择数字颜色组。
- 右侧两行显示 terrain 的 A/D 修正。stage 0 DOSBox 逐格截图确认 movement cost class `0/1/2` 分别显示 `(+5,0)/(-5,+10)/(+5,0)`；当前只登记这三个第一关实际类别，不外推其他 stage。

SDL 实现位于 `src/field_info.[ch]`，并保持面板在地形、选择框、单位及遮挡层之后绘制。

### 全屏角色详情页

`field_unit_detail_open @0x3d01f` 从战场选中单位后建立详情页；`field_unit_detail_draw @0x3d103` 和 `field_unit_detail_stats_draw @0x3d1de` 负责主体：

- `field_unit_detail_draw @0x3d103` 先调用 `dialog_box_draw_tiles @0x3baca`，以 `(x=5,y=7,w=5,h=5)` 使用 FDOTHER[5] frame 1..17 拼出 86×86 立绘边框；DATO 当前 unit ID 的首帧随后绘制到 `(8,10)`。边框不是单色线框，也不是 frame 137。
- FDOTHER[5] frame 20 是 `223×86` 属性框，位置 `(92,7)`；frame 21 是 `310×99` 装备框，位置 `(5,94)`。
- 姓名、种族、职业分别使用 FDTXT[0] fragment `text_id+1`、`record[0x1f]+0x8c`、`record[0x20]+0x96`。
- 数值字段为：LV=`0x21`、EX=`0x3c`、DX=`0x3e`、MV=`0x3b`、HIT/AP/EV/DP=`0x4c/0x48/0x4e/0x4a`，HP/MP 使用 `0x40..0x47`。`field_unit_detail_stats_draw @0x17fc0` 对这些 WORD 字段先作 signed16 扩展，再交给 `ui_number_draw @0x187d6`；负数显示0，原记录不改。LV／EX／MV 仍按 unsigned byte 读取。当前 HP／MP 等于最大值时使用 frame 31..40，否则当前值使用 frame 42..51，最大值固定使用 frame 31..40。三位溢出分别使用同组的 frame 41/52，两位溢出使用 frame 93。瞬移物品的 MP 下溢可使原始65516显示为000，必须另从存档验证原值，不能据画面夹零存储值。
- HP／MP 条使用 `field_stat_bar_draw @0x18795`（原 `sub_18795`）与 `field_stat_bar_columns_draw @0x17d6f`（原 `sub_17D6F`）。max 为0时不绘；其他情况下计算 signed 参数 `L = current==0 ? 0 : trunc(101*current/max)+1`。`L>0` 在 x 画首端、x+1 到 x+L-1 画中段、x+L 画末端，共 L+1 列；负 L 只画 x 与 x+1 两端；L 为0时画 x+1 到 x+101 的空条 frame29及 x+102 的末端 frame30，不写 x。HP 用 frame23／24／25，MP 用26／27／28，八张原图均为不透明1×5。满条 L102实际宽103像素；不能把 L 当宽度，或重复首端图替代整条。
- record `0x22/0x23/0x24` 非零时，AP/DP/HIT+EV 改用 FDOTHER[5] frame119..128的状态数字颜色，三位溢出为frame129，原图17×8，不能强制按普通溢出图的18×8解码。`0x25..0x27` 分别在非零时绘制frame55..57，固定位置为`(194+35*i,68)`（i=0..2），缺少前一状态时不压紧排列。
- `field_unit_detail_equipment_draw @0x184c0` 遍历 `0x0a..0x19` 的 8 个raw槽；flag bit `0x80` 表示不显示，bit `0x40` 表示已装备。名称使用 FDTXT[0] fragment `item_id+0xb5`。显示位置按可见项压行，每列4项；高亮仍比较原raw槽索引，不能把显示序号写回库存或压实存档。
- 该绘制函数的无主属性分支使用FDOTHER[5] frame41（18×8），位置为名称`+(68,4)`，不是frame93两位溢出图。raw分类／属性frames59..67经`0x1685c→0x4ed0b`完整复制，索引0也写入；当前数字RLE frames41／42..52经实际流审计无opaque0，不能将这一缓存约定推广到其它资源。物品ID108..122的名称合法为空。
- `field_item_record_get @0x4e8bc`证明完整物品表是 `DS:0x02ad + item_id*0x17` 的23字节记录。连续表canonical VA为 `0x602ad`，file `0x792c1`，共215条；唯一编辑输入为 `data/static/fd2/tables/items.json`，`field_item.c` getter、详情及战斗重算共用生成表。旧corrected code0 `0x684c1`是历史视图，不用于新的地址操作。
- 玩家草药192使用 record `+0x0d=5`、`u16 +0x0e=40`、cast `+0x10=1`、area `+0x12=0`、filter `+0x15=1`；不要把 AI 的 `+0x11` 筛选字段用于玩家。`field_unit_inventory_slot_remove @0x1b8e7`（原 `sub_1B8E7`）对后续 `(7-slot)*2` 字节做 memmove，最后仅 `+0x18=0x80`，保留 `+0x19` 的 stale ID，不按可见项压实。历史 Drop 四场已有完整 SAV／尾槽量测；Use 的画面、原始字节和具体分支分别登记，不能相互代替。
- `field_unit_inventory_item_append @0x1bb8c`（原 `sub_1BB8C`）查找首个 flag bit80 置位的槽，整 flag 写0，再写 ID；满8槽时失败。Give 的满槽交换是双方各移除后追加，不是原位交换两组字节；只重算送方派生值。返回与外层行动合同见[session 设计](../systems/battle-session.md)。
- `field_equipment_profile_get @0x4e88e`（原 `sub_4E88E`）读取 canonical `0x6188a..0x61955` 的29×7字节表；`field_unit_can_equip_item @0x1c1c3`（原 `sub_1C1C3`）只比较每行前6字节与物品 record 首字节，第7字节保持未知。`field_unit_equipment_slot_set @0x1c142`（原 `sub_1C142`）按 ID `<128`／`>=128` 分组，清同组已装备槽的整个 flag，再将选中 flag 写40；不能改成按分类分组或仅清 bit40。整表来自严格 LE 原始数据，具体实机场景范围见[阶段记录](https://github.com/soarqin/fd2sdl/blob/373e5c0bd21454793a20fc62ecb8addb18055dba/docs/plans/stage-log.md)。
- `field_equipped_item_slot_find @0x40a51` 在 weapon 模式按槽位顺序查找 flag `0x40` 且 `item_id < 0x80` 的首件装备；`field_unit_item_id_at @0x40936` 返回该槽的 item id。玩家普通攻击读取对应 23 字节 item record 的 `+0x0b/+0x0c` 作为最小／最大范围。
- `field_reachable_cells_compute @0x4e390` 无MOV0拒绝门，起点node `+7`先写预算（0亦合法）；`field_friendly_destination_block @0x146d1`排除mover自身，`sub_14B16 @0x14b16`按非ff收集，故预算0原点仍能参加`field_ai_physical_candidate_evaluate @0x14237`的武器范围／邻敌判断。不能把“不移动”解释为“不能攻击”；对应回归与实机场景见阶段记录。
- `field_target_range_build @0x14818` 以 movement profile0 传播普通范围，再按 Manhattan 距离排除小于最小范围的格；max≥16 分支则直接建立半长 `max-16` 的十字，不走地形传播或普通 min 排除。side filter 为 `0→side0`、`1→side!=0`、`2→side1`、`3→side2`；玩家普通攻击传0。收集仅保留未隐藏且匹配 filter 的 actor，单位不阻断范围传播。SDL 普通物理确认额外拒绝 HP0；玩家物品／法术沿各自原版路径保留 HP0 和 acted 目标，不能把物理门推广到共享范围查询。
- `field_ai_physical_candidate_evaluate @0x14237`把上述武器范围应用到 actor 的每个可停留移动格，并按行优先格序、actor 表序枚举 `(destination,target)`。候选主优先级只取 `0/8/18`；次分数在每个 destination 开始时从目标数初始化，当前累计分数大于当前目标 HP 时取 `18` 并将分数翻倍，否则当移动格地形修正后的 attack 与目标格地形修正后的 defense 之差大于 2 时取 `8`。同优先级仅当次分数严格更大才替换，完全平价保留先遇到者；同一 destination 的后续 target 会继承前一 target 的翻倍、反击调整和 `*3/2` 结果。`field_ai_try_attack @0x3a104` 再比较物理／法术／物品三类 signed score：三项都 `<6` 时无动作；`magic==item>physical` 固定选 magic，三项完全相等则返回成功但不调用提交 helper。
- `field_magic_record_get @0x4e866`返回canonical VA `0x619fd + magic_id*7`的36条记录（file `0x7aa11`）。`+0`是由effect族解释的u16 power／AI tie阈值，伤害族以+2作命中率，+3／+4为cast／area，+5为费用byte，+6为side filter。编辑输入为 `data/static/fd2/tables/magic.json`，不能写回业务C常量。`sub_1CA89 @0x1ca89`只以WORD减所选费用记录+5，不夹零、不取RNG；地图17实际用费用18，地图24原分派别名16。玩家24另走派生FULL，不能由地图表别名推导其正式费用。
- 地图28槽的effect／cost／目标上限／费用相对CAST顺序，分别由4张decoded-dispatch投影记录；它们依据原fixup与wrapper调用锚点，不是额外原连续表。MAP9／23只提交首目标，MAP9的FX仍使用原完整目标组；其它地图族按raw顺序。费用一次且先于effect，miss／免疫／无状态不退款。普通FULL、派生及复合则经 `sub_30E9D @0x30e9d`按intro marker扣费。玩家0..8始终FULL、9及普通地图族不随SHORT变换；AI0..9按效果选项选择FULL／MAP。32..35及23／Item的分组、等待／呈现边界和写序见有限 `magic.json` 流与[session合同](../systems/battle-session.md)，不把原28槽表长度当作全部36项技能的范围。
- `DS:0x1f96` 的 28 项 `u32` magic profile scale 已由正确 bound-LE object2 page 静态恢复：`{10,10,10,10,7,7,10,10,10,10,9,10,5,5,8,10,6,8,10,9,5,5,10,8,8,4,10,7}`。其 file offset 为 `0x76faa`。旧 `0x10e00` page base 在同一逻辑地址读到指令流，现已确认是 page extraction 错误，不需要制作特殊存档。
- `field_ai_magic_targets_score @0x3ad8b` 按 magic ID 分派：`0..12` 对每个目标按 `HP >= record.u16(+0)` 取 `8/24`，`text_id==0` 再乘 `1.5`；`13..16` 按当前 HP 与最大 HP 的 `1/3`、`1/2` 边界取 `8/3/0`（严格小于 `1/3` 才取 `8`，严格小于 `1/2` 取 `3`），actor `+0x34 bit0` 翻倍；`17..22、26、27` 按 `+0x22..+0x27` 原始字节和已知法术位图评分。`field_ai_magic_candidate_evaluate @0x3ab9e` 严格高分替换；平分只在 record `u16 +0` 严格更大时替换。
- `field_ai_item_targets_score @0x3aa94` 只识别 item `+0x0d` code `5/13/20/21/24`。code `5/13` 在目标循环内按当前 HP 与最大 HP 的 `1/3`、`1/2` 边界取 `8/3/0`，并受目标 `+0x34 bit7` 三倍修正；`code 20/21` 先把 `+0x0e` 作为 magic ID 查询 7 字节表的 `u16 +0`，code `24` 直接使用该值，再对当前 HP 严格大于阈值的目标计分。`field_ai_item_candidate_evaluate @0x3a892` 仅在新分数严格更大时替换，分数为 0 时坐标／槽位不视为有效候选。SDL 的 M7.2 保持纯查询，不提交移动、效果、消耗、RNG 或 acted/phase 状态。
- `field_ai_try_attack @0x3a104` 的物理／法术平价不是固定布尔值：magic ID `<11` 时读取 spell record `u16 +0`，与 actor `+0x48` attack 减去物理候选目标 `+0x4a` defense 的 32 位结果比较；spell 值严格小于差值时选物理，否则选法术。magic ID `>=11` 时由 actor `+0x34 bit6` 决定；物理／物品平价也使用该 bit。SDL 的 `fd2_field_ai_select_attack_action_for_candidates()` 复现此门控，完全三平返回 `HANDLED_NOOP` 并停止 fallback；三项全低仍继续移动 fallback。
- `field_ai_move_toward_cell @0x14b78` 先探原请求 anchor，normal 失败后以固定预算 `0x1c`、mode 1 仍探同一 anchor。完整扫描长路径，以 distance 记录最后可达格；不可达时继续，此时尚未排除友方终点。之后才按当前预算计算范围、排友方终点，以曼哈顿距离和 `abs(abs(dx)-abs(dy))` 稳定排序，再建普通路径并交给 `field_actor_path_play @0x13488`。局部 profile 先按免疫门覆盖为 19，再按 text_id 28 覆盖为 1；预算 0 合法，不按 HP 过滤，也不改 actor 原 profile。SDL 保持 query/commit 分层，AI 不进入玩家 COMMAND。`field_path_find @0x4e4f6` 的 mode 1 等剩余成本方向 tie-break 与 mode 2 hostile occupied witness 继续沿用已确认契约。物品 dispatcher code 5/13 将 item `u16 +0x0e` 作为恢复量传入共享 HP core `0x1c916`，逐目标消费一次 spread RNG；只有 code 5 在 `0x20d24` 移除物品。`field_unit_inventory_slot_remove @0x1b8e7` 左移后续双字节槽，末槽只写 flag byte `+0x18=0x80`，不会清除 `+0x19` 的 stale item ID。code 20/21/24 则将 item `u16 +0x0e` 作为 magic ID 传入共享 damage core，而不是 raw damage／MP 值；code 20/24 共用 `0x20f6d` wrapper，code 21 使用 `0x2111a`，三者保留原物品槽。缺少完整 gameplay 语义的特殊 handler 继续显式拒绝，不降级为另一动作。

第一关新游戏索尔的详情页实机值为 HIT/AP/EV/DP=`97/16/2/12`，装备为短剑 `AP+10`、皮甲 `DP+8`、药草 `HP+40`。SDL 新游戏正式单位记录已应用同一组确认装备，并通过统一战斗属性重算生成最终数值。

详情页开合由 `field_unit_detail_transition_frame @0x3d61d` 组合三块区域：左上 86×86 在 phase `11..6` 从左侧滑入，右上 223×86 在 phase `8..3` 从上方滑入，下方 310×102 在 phase `5..0` 从底边滑入；关闭按 `0..11` 逆序。每帧先恢复保存的战场画面，再叠加当前裁剪区域。原版在打开 phase 11/5 播放 SFX 5，在部分菜单关闭 phase 0/7 播放 SFX 6；音效 bank 与播放语义见[音频调用依据](../reverse-engineering/audio.md)。

样本 FDFIELD.DAT[0]：24×24 网格，条目大小为 `4 + 24*24*4 = 2308` 字节，`shape_index=0`，对应 FDSHAP.DAT[0] 的 288 帧与 FDSHAP.DAT[1] 的 300 条属性记录。

**验证**：FDFIELD.DAT 的 33 个地图网格条目均满足 `size == 4 + grid_w * grid_h * 4`；metadata 均满足 `size >= 0x83 && (size-0x83)%26==0`；placement 均满足 `size == 2 + count*6`；各 stage 的 `terrain_id` 均落在对应 FDSHAP 帧数和属性表范围内。`tools/analyze_fdfield_events.py --stage 0` 可转储事件表与 placement；`--map-preview-once [stage]` 可显示指定 stage 的战场底图。

`new_game_opening_play @code0 0x2231b` 的完整开场依次使用三个 stage：

| 段落 | FDFIELD stage | FDTXT entry / fragment | 主要动作 |
|------|---------------|------------------------|----------|
| 王宫与郊外 | 32 | `[33]` fragment `0..5` | 镜头 `(3,34)`，脚本 `0x63..0x69`，中途卷动到 `(0,43)` |
| 遇袭与同行 | 31 | `[32]` fragment `0..9` | 镜头 `(5,42)` / `(4,41)`，脚本 `0x5a..0x62`，依次加入 actor group 1/3/5，并隐藏 actor 2 |
| 第一关战前 | 0 | `[1]` fragment `0..2` | 镜头 `(4,12)` / `(0,0)` / `(0,15)`，脚本 `0,1,2,5`，两组 actor 登场特效 |

stage 32 网格为 `18×51`，`shape_index=32`；`(0,43)` 只是郊外段镜头，不是整个开场的固定视窗。stage 31 为 `20×50`，stage 0 为 `24×24`。先前将 stage 32 与 `FDTXT[1] fragment 0` 混合播放属于错误实现。

stage 31 的前五个单位模板在 offset `0x15` 分属 group `1,1,3,3,5`。`new_game_opening_play @code0 0x2231b` 在初始镜头 `(5,42)` 只显示 actor 0/1；fragment 2 后加入 group 3 的 actor 2/3，再将镜头卷到 `(4,41)`。actor 2（unit 75）与 group 5 的 actor 4（unit 9）共用 placement `(5,44)`；原流程先隐藏 actor 2，之后才加入 group 5，因此两者不会同时绘制。一次性加载前五名 actor 会造成初始画面提前出现左侧两人，并让倒地与站立 sprite 重叠。

`field_view_render_tiles @0x3710c` 先清空 320×200 缓冲区，再只写 VGA `(4,4)` 起的 312×192 战场内区，因此四边固定保留 4 px 的调色板 index 0 黑边。SDL 镜头必须按 13×8 格内区钳制，并将镜头左上格放在 `(4,4)`；不能为消除黑边而向上、向左额外采样相邻地图格。

### 2.6 文本格式（FDTXT.DAT）✅ token 片段

34 个条目。每个条目以 u16 偏移表开头；第一个偏移值即偏移表长度，因此：

```
fragment_count = first_offset / 2
```

条目结构：

```
偏移   长度   字段
0x00   2*N    offsets[N]，u16 LE，指向后续片段
?      变长   fragments，u16 token 流
```

片段内容不是可直接按 Big5/GBK 解码的字节串，而是 u16 token 流。非负 token 是 FDOTHER.DAT[4] 的 16×16 字形编号，`font_glyph_blit_16x16 @0x4ed7a`（原登记 `FUN_0004c4c2`）按 `token * 0x20` 取 32 字节位图绘制。全部字形的最终 Unicode 映射见 `docs/formats/font-glyph-map.tsv`，格式说明见 `docs/formats/font-text-mapping.md`。

字体函数的背景参数低 byte 为 0 时保留底图，非零时先预清整个 16×16 区域；收到字形编号 10 时，在可选预清之后跳过字模。每个置位 bit 写前景 `(x,y)`，再写下左 `(x-1,y+1)` 与正下 `(x,y+1)` 的阴影，阴影色 0 也会写入。依据为已发布伪 C 52187..52203 行及 object1 指令 VA `0x4edc0`、`0x4edeb`、`0x4ee01..0x4ee23` 的局部只读复核。

SDL 字体接口继续以 `bg<0` 表示透明，`bg>=0` 表示画字前预填（含显式黑色 0）；因此原版背景参数 0 应映射为 SDL `bg=-1`。三个目标像素分别裁切，保留前景出界而阴影仍可见的情形。正式对白普通字形保透明底；动态名字、准备页提示等原 caller 明确要求底色74时使用 `bg=74`。阴影 `0x4c` 与背景参数分开，不按颜色0关闭阴影。

已确认控制码：

| signed u16 | 含义 |
|------------|------|
| `-1` (`0xffff`) | 片段结束 |
| `-2` (`0xfffe`) | 换行 |
| `-3` (`0xfffd`) | 必要时先上卷旧文字并推进到底行，再显示下箭头等待按键后继续 |
| `-4` (`0xfffc`) | 动态嵌入：递归渲染 `DAT_00003ad9` 指向的文本片段 |
| `-5` (`0xfffb`) | 动态嵌入：递归渲染 `DAT_00003add` 指向的文本片段 |
| `-6` (`0xfffa`) | 动态嵌入：将 `PTR_FUN_00003ae1` 指向的数值转十进制并逐位绘制 |
| `-17` (`0xffef`) | 顶部对话框，下一 token 为 actor 文本编号；按单位记录 offset `0x08` 查找角色，再从 offset `0x07` 读取 DATO 立绘编号 |
| `-18` (`0xffee`) | 底部对话框，下一 token 为 actor 文本编号；查找与立绘读取规则同 `-17` |
| `-19` (`0xffed`) | 顶部对话框，下一 token 为战场单位索引；原版读取 `DAT_00003a45 + idx*0x50 + 7` 作为 DATO 立绘编号 |
| `-20` (`0xffec`) | 底部对话框，下一 token 为战场单位索引；原版读取 `DAT_00003a45 + idx*0x50 + 7` 作为 DATO 立绘编号 |

**验证**：FDTXT.DAT 全部 34 个条目的偏移表严格递增，共解析 1016 个片段。完整开场的直接调用只到达 `[33]` fragment `0..5`、`[32]` fragment `0..9` 和 `[1]` fragment `0..2`；`[1]` 的后续 fragment 属于第一关回合或事件分支，不在新游戏初始过场中播放。

`dialog_box_open @0x3b7c0` 先将 FDOTHER.DAT[5] tile 0 的 24×24 空心框从说话角色所在格移动到对话框原点，再按 `4×2 → 8×3 → 12×4 → 16×5 → 19×5` 个内部块绘制边框，形成伪缩放弹出效果。移动空心框及五级展开之间调用的是 `delay_ms(10)`，不是 1 个约 54.9 ms 的 BIOS tick；对话结束或切换说话角色时，`dialog_box_close @0x3bd57` 也以 10 ms 步间延时反向收起。

从角色格弹框前，`dialog_box_open` 会自动调用 `field_focus_move_to @0x37efe`。该函数将焦点逐格移到说话角色；焦点继续向外移动且已达到左/右 `2/11`、上/下 `2/6` 的视窗阈值时，同步卷动镜头。因此，「说话角色在画面外时先移动视角」属于对话框系统行为，不是 FDTXT 控制码，也不要求过场脚本另发 `field_camera_pan_to` 指令。`-17/-18` 通过 `field_visible_actor_find_by_text_id @0x37e74` 查找未隐藏角色；只匹配到隐藏角色时，仍从该角色记录 offset `0x07` 读取立绘，但不移动镜头，也不从旧角色坐标弹框。`-19/-20` 直接使用 actor 索引，不经过该查找函数。

`bios_tick_delay @code0 0x7aa9` 读取 BIOS 计时器物理地址 `0x046c`，按调用参数等待计时器 tick；1 tick 约为 54.9 ms。当前权威 code0 中，`text_dialog_render_tokens @0x5f84` 的普通字形路径 `0x64a2` 与动态数字路径 `0x6139` 均调用 `text_dialog_glyph_step @0x64e8`。该 helper 在 `0x653c..0x6546` 调用 primary SFX wrapper `0x15a96`，参数为 `sfx_play(DAT_00003eec, 2, 1)`，随后在 `0x6550` 调用 `bios_tick_delay(1)`。因此每个可见字形播放一次 FDOTHER[31] SFX 2，并按 1 tick 推进；SDL 版逐字延时取整为 55 ms。

`-3` 的原版行为不是清空对话框后翻到空白页。`text_dialog_render_tokens @VA 0x15f84 / code0 0x5fc4` 以调用参数 `0x13`（19 px）作为行距，先推进一行，再调用 `FUN_00016559(0)` 恢复普通立绘帧和 `FUN_00016c57(1)` 等待。`FUN_00016c57(1) @VA 0x16c57` 在文字区右下角绘制 FDOTHER.DAT[5] tile 18，并在 18/19 间闪烁下箭头；两帧均由 `FUN_0001685c → FUN_0004ed0b` 作不透明 LMI blit，tile 自带的 `0x4a` 背景会覆盖上一帧，不能将 `0x4a` 当透明色叠加。按键后用 tile 13 擦除。普通 `-2` 和 `-3` 在当前逻辑行号为 3 时，都会先调用 `dialog_text_scroll_up (FUN_00016e24) @VA 0x16e24`：对 208×72 文字区执行五次 3 px 和一次 4 px 上卷（总计 19 px），以背景色 `0x4a` 清理底行，然后将逻辑行号从 3 退回 2 再以 19 px 行距继续到下一行。因此上卷距离恰好等于一行，旧文字完整向上滚动，新文字显示在底行；不存在整框重绘。

同一 fragment 内遇到新的 `-17..-20` 说话人控制码时，如果旧对话框已打开，`text_dialog_render_tokens @VA 0x15f84` 会先调用 `FUN_00016559(0)` 和 `FUN_00016c57(0)` 等待并读取一次按键，再调用 `FUN_00016b43` 关闭旧框，之后才打开新说话人的框。`-1` 片段结束分支同样在关闭最终对话框前调用 `FUN_00016c57(0)`。因此等待边界是「每段说话人对白」，不是只在 fragment 末尾或 `-3` 分页处等待；省略说话人切换前的 wait 会让一个 fragment 内连续两三句对白自动掠过。

stage 0 两组敌方 actor 由 `FUN_000300e1 @0x57bad` 登场。该函数使用 FDOTHER.DAT[9]：`LMI1`、12 帧、每帧为 `u16 width/u16 height + LMI RLE`，0 色透明。原版先保留无新 actor 的战场底图，再在每个新 actor 格连续叠加 12 帧特效，最后进入移动脚本 1 或 2。

### 2.7 角色立绘（DATO.DAT）✅ 立绘帧包

136 个条目。每个条目是同一角色/单位的多帧 80×80 立绘包，供 `text_dialog_render_tokens @code0 0x5f84` 的 FDTXT 立绘控制码加载。

条目结构：

```
偏移   长度   字段
0x00   4*N    frame_offsets[N]，u32 LE；N = first_offset / 4
?      变长   frame_data，每帧为 u16 width/u16 height + LMI RLE
```

立绘帧 RLE 对应 `FUN_0004c347 @0x73e13` / `FUN_0004c379 @0x73e45`：

- `0x00..0xc0`：直接输出 1 个像素值；
- `0xc1..0xff`：run，长度 `byte - 0xc0`，下一字节为重复像素值。

**验证**：DATO.DAT 的136个有效条目（ID0..135）已完整读取，每项4帧、每帧80×80；不只校首帧。B4普通底框的reverse右端为(87,115)，实际覆盖左x8..87；128..132的特殊origin和刷新方向按调用者保留，不能统一翻转。

### 2.8 精灵/地形帧（FDSHAP.DAT）✅ 帧包 + 地形表

66 个条目。偶数条目（0,2,...,64）为 24×24 帧包；战场地图用这些帧包作为地形底图。奇数条目为 4 字节地形属性记录表，供 `FUN_00010580 @0x3804c` 与 `FUN_0001020e @0x37cda` 查询。

偶数条目包头：

```
偏移   长度   字段
0x00   2      frame_w      u16 LE，通常 24
0x02   2      frame_h      u16 LE，通常 24
0x04   2      frame_count  u16 LE，如 0x0120=288
0x06   4*N    frame_offsets[N]，相对条目起点的 u32 LE 偏移
?      变长   frame_data，逐帧 RLE 数据
```

每帧数据不再带宽高头，宽高取自包头；RLE 控制字节与 §7 / `FUN_0004c0d5 @0x73ba1` 相同。
例如 FDSHAP.DAT[0] 头为 `18 00 18 00 20 01 86 04 ...`：24×24，288 帧，首帧偏移 `0x486 = 6 + 0x120*4`。

奇数条目地形表：

```
偏移   长度   字段
0x00   1      flags                bit7=遮挡层可重绘；bit3=动态图块相位偏移
0x01   1      movement_cost_class  地形成本类别；索引单位 movement profile 的 20 字节成本表
0x02   1      attr2                用途待细分
0x03   1      attr3                用途待细分，当前样本多为 0
```

例：FDSHAP.DAT[1] 长 1200 字节，即 300 条属性记录，与 FDSHAP.DAT[0] 的 288 帧配套。FDFIELD stage 0 使用 `shape_index=0`，`terrain_id = cell & 0x03ff` 直接映射到 FDSHAP.DAT[0] 同号帧。

`field_reachable_cells_compute @0x735a4` 和 `field_path_find @0x7370a` 的内部松弛逻辑先读取 `attrs[terrain_id].movement_cost_class`，再从 `field_movement_profile_get(record[0x20])` 返回的 20 字节表中取实际消耗。也就是说 offset `0x01` 是成本类别索引，不是所有单位共用的直接移动成本。

movement profile 静态表位于 object3 offset `0x1646`，即 canonical `0x61646`。相邻下一张静态表从 `0x6188a` 开始，表长为 `0x244 = 29 × 20` 字节。`field_movement_profile_get @0x4e8a5` 的 operand `0x4e8b4` 经 LE fixup 指向该表，严格页映射对应当前原版文件 offset `0x7a65a`。正确 580 字节 SHA-256 为 `4002a997ddd7c1e036461c7ee2b915560587f1653aae6c5978bd47d84f533935`；旧 `0x7a64a` 提前 16 字节，175 字节取错。`tools/fd2_movement_oracle.py` 复用现有 LE loader 按 canonical VA 提取、校验完整摘要，不把文件偏移作为加载入口。SDL 内置正确表，运行时不依赖 EXE。

历史线性地址 `0x1b3646` 的表比对记录没有本轮新 selector／base／dump 支持，不能继续证明旧表正确；此处撤回旧提取结论，不将新静态表声称为重新通过运行时验收。真实 START 固定焦点下四名玩家终点支持这次修正，但完整行军仍须单独运行验收。

控制区区分起点与进入格：`field_reachable_cells_compute @0x4e390` 在 `0x4e422` 写起点预算后直接调用递归，起点邻敌仍允许先走；进入邻格后才在 `0x4e4be` 门按 ZOC 位停止扩展。`field_path_find @0x4e4f6` 的 normal／mode1 起点也直接递归，既有 SDL 路径搜索已符合，修正的是范围计算的额外起点门。`@0x145cd/@0x146d1` 按 selector0 的 side0 与 selector1 的 side!=0 分组；当前 AI 的 side0/1 与行军的 side2 调用约束可由 actor.side 表达，不推广为任意 selector 组合。近敌原版运行仍待单独取证，不能由远离敌群的 START 终点代替。

**验证**：FDSHAP.DAT 全部偶数条目共 8256 帧均可按上述头部和 §7 RLE 精确解码，且每帧数据刚好消耗完；奇数条目长度均为 4 的倍数，可按 4 字节属性记录解析。权威 code0 在 `0x3bc06` 明确执行 `cost = movement_profile[attr[1]]`，并从剩余移动预算中扣除。

## 3. 存档格式 ⚠️

### 3.1 FD2.SAV（22987 字节）✅ 加密、校验与单位槽位

FD2.SAV 无魔数，整文件使用对称 XOR 流加/解密。当前权威 `save_xor_crypt` 位于 code0 `0x3df28`（dual `0x4df28`），从 `u16 state=0x00a5` 开始，对每个字节先执行：

```
state = rol16(state + 0x9014, 3)
byte ^= state & 0xff
```

解密后的最后 4 字节是 little-endian checksum；`save_checksum_sum`
位于 code0 `0x3df09`（dual `0x4df09`），计算此前 `size-4` 个明文字节的
32 位无符号和。本地原版样本满足：

```text
sum(plain[0:0x59c7]) == u32le(plain[0x59c7:0x59cb]) == 0x004527c1
```

活动战场快照的原版 writer（code0 `0x9f7a..0xa136`）与启动恢复入口
（code0 `0x10..0x44b`）还确认了以下整文件区域：

```text
偏移      长度    字段
0x0000    0x08a3  当前关卡 metadata 缓冲；有效前缀与 FDFIELD[3*stage+1] 同格式
0x08a3    0x0a00  持久角色 roster，0x50 字节记录，容量 32；独立于活动单位区
0x12a3    0x1e00  活动战场单位区，0x50 字节记录，最多 96 条
0x30a3    0x20    cell action 状态；当前 SDL 仅使用前 16 字节
0x30c3    0x68    活动战场 meta；原版 writer 明确更新前 18 字节
```

`meta[0..8]` 的当前确认映射：`turn_number、unit_count、stage_id、camera_x、
camera_y、focus_x、focus_y、focus_x-camera_x、focus_y-camera_y`。`meta[9]`
是持久 roster 的独立数量（`DS:0x3bfb`），范围 `0..32`；活动数量对应 `DS:0x3beb`，原malloc与格式容量均为96，G2的SDL活动运行上限也已恢复96，不沿用旧64。`meta[10..13]` 是
`DAT_00003bf3` 的 32 位资源值，`meta[14..17]` 依次对应 `DS:0x3af9、0x1aab、
0x1e61、0x1e62` 四个配置字节。options loop @code0 `0x735b..0x73e2`
确认四个selector均立即对原byte作XOR1，保留非0／1值；第三项仅在command-ID显示条件上反向。第一项控制音乐音量淡入／静音，第二项控制SFX；第三项是原动作FULL／SHORT调用选择，G2已接正式选项与Load。第四项信息板设置仍归G4；具体可见标签及运行覆盖以实际WGC收据为准。其余字节保持不透明。
SDL活动快照写入session已拥有的metadata来源及当前已知字段、完整`0xa00`持久roster、`meta[0..17]`、当前单位前缀及完整32B cell-state。metadata的shape、事件／action表与模板仍由本关解析结构唯一决定；stage0有效前缀为`0x83+31*26=937`，stage1为`0x83+40*26=1171`。活动Load按`10010@101c3..101cf`恢复整2211B到同一metadata owner，导出先保来源再覆盖当前已知字段，尾不能混用目标容器旧值。active meta[18..]和unit-area非active磁盘尾仍保目标字节；roster未知尾随完整表归session。导入要求shape与目标资源一致，只解析资源已确认的模板数；序列化backing不是第二业务真值。

原版`field_secondary_menu_execute @0x19df7`每次写整2211B metadata。F3完整`res_load @0x111ba`及allocator源已证fresh每条资源独立malloc(N)：普通0..29中仅14／20／26资源为2211B，其余27条的实际payload上界也小于2211B，故该Save拷贝会跨owner。按原memmove方向精确定位首U，不把N即当首U，也不把分配内slack自动判U。活动Load的完整2211B来源则须保留。SDL对短资源保`source_size`及已知字段、余尾保目标，是原首U之后的H安全继续；不猜原heap、不新增Save拒绝，也不声明fresh整2211B等值。方向、有效前缀和来源见[F3报告](https://github.com/soarqin/fd2sdl/blob/373e5c0bd21454793a20fc62ecb8addb18055dba/docs/plans/f3-gameplay-lifecycle.md#31-短metadata的第一处越owner读)。B5原stage1尾变化观察保留原有限资格，不扩签。

目标文件不存在时，原19df7只初始化四个slot stage哨兵；其余未写位置会被checksum消费。metadata、roster、全部活动记录、cell和已知meta均有合法来源的前提下，正常DF=0的首欠来源byte为`K=0x12a3+80*count`（count<96），96时为`0x30d5`；4df1d读取／4df1e数值使用是未初始化U，位于合法分配内。仅metadata完整不够，fresh人物字段须另核可能更早的欠来源消费。此时wb可能已创建空文件但尚未fwrite。SDL整ff新容器是明确的H初始化策略，不能称原writer整ff。合法旧容器及完整roster／metadata的opaque来源不在该U分类内；完整写集与checksum次序见[F3报告](https://github.com/soarqin/fd2sdl/blob/373e5c0bd21454793a20fc62ecb8addb18055dba/docs/plans/f3-gameplay-lifecycle.md#32-新建目标的未初始化输入)。

活动Load按当前cold capability支持stage0..29，人数的minimum／exact门另核，不把有门当全部存取组合已验。先准备目标资源、从原地图重建网格，再按完成位应用`field_completed_chest_tiles_apply @0x12263`，按当前身份顺序恢复cache并同步raw+2，最后整体交接；失败保当前session。已开／未开箱双向恢复，不能在当前地图上重复增量加地形ID。隐藏空部署槽可能经原脚本产生越界byte坐标，格式层保留该记录；可见单位仍要求有效地图坐标。手工Load的cache不写回persistent raw2，不能混用此活动合同。

不得要求 `meta[9] == meta[1]` 或 roster 不超过当前活动数量。原版 `START.SAV` 的两数为 `12/4`，本地 `FD2.SAV` 为 `27/31`；后者本关 side 2 仅 20 人，也不能按当前玩家数重算 roster。`sub_112A5 @0x112a5` 在 `dword_53BF7 + 80*dword_53BFB` 追加持久角色并递增其 count；`sub_11506 @0x11506` 按 text ID 将已确认持续状态回写该独立表。活动恢复 `sub_10010 @0x10010` 分别恢复两个表及其数量。此前将 `meta[9]` 认作冗余副本的结论已被这些原版数据与调用链反证。
原版 loader 读回
活动快照后直接进入玩家控制器，因此 SDL 成功导入后固定回到 side 2 的
browse 边界。`phase_unit_cursor/phase_ai_pass` 是 SDL 分步调度的旁路状态。
活动快照不保存战斗 RNG。原版读档沿用当前进程的共享随机状态，详见下文
战斗公式。正式 SDL 战场循环
默认从工作目录下的 `FD2.SAV` 读写活动快照，可用 `FD2SDL_SAVE_PATH`
覆盖路径；`original_game/FD2.SAV` 只作为本地只读格式证据。

四个手工 slot 当前确认：

```
偏移        长度      字段
0x312b      0xa28*4   四个 save slot
slot+0      0xa00     完整持久 roster，最多 32 条 0x50 字节记录，含未用尾
slot+0xa00  1         stage_id；0xff 表示无效 slot
slot+0xa01  1         独立 roster_count，最多 32；原版不以此字段判空
slot+0xa02  4         DS:0x3bf3，32 位资源值
slot+0xa06  1         DS:0x1aab 配置字节
slot+0xa07  1         DS:0x3af9 配置字节
slot+0xa08  1         DS:0x1e61 音乐配置字节
slot+0xa09  1         DS:0x1e62 SFX 配置字节
slot+0xa0a  0x1e      未知字节，写回必须完整保留
0x59c7      4         明文字节和 checksum；与 slot 3 的最后 4 字节重叠
```

次级系统菜单 selector 0 调用 `sub_1B1E7 @0x1b1e7`，显示战况与胜败条件总览。
它分配两张 320×200 缓冲，按 12 相位展开页面，等待任意键后反向收起。
`sub_1B41D @0x1b41d` 使用 FDOTHER[5] 的 frame 133..136，分别位于
`(109,19,102,17)`、`(75,37,170,117)`、`(75,155,170,16)` 和
`(129,172,63,15)`。内容为 `stage_id+1`、回合数、资源值、三阵营人数及
FDTXT[0] 的胜败条件；不逐行列出 actor 属性，也不是四槽存档页。

`sub_1B5F1 @0x1b5f1` 只统计指定 side 的 active actor，排除 hidden、
unit ID 121 和 record `+0x1f == 10`；不按 HP、acted、AI 可行动或持久 roster
过滤。真实 START 的人数按 side 0／2／1 为 7／4／0，关卡／回合为 01／001，
资源为 00000000。八位资源按 signed 负值归零，超过八位画格式化结果的前八位；
数字 1 宽 5 px，其余宽 6 px，步长均为 6 px。

SDL 纯绘制当前只支持 stage 0 的 fragment 597／598（敵全滅／索爾死亡），
仅接受普通字形及结束符；完整资源和两段文本预检失败时不修改 framebuffer。
静态绘制、开合输入和原版 WGC 验收分别登记，不因绘制接口存在而宣称页面已开放。

活动 writer `field_secondary_menu_execute @0x19df7` 与手工 writer `sub_2968D @0x2968d` 都读取并解密完整文件，修改各自已确认区域后重算 checksum、加密写回。SDL `fd2_save_file` 保留未修改区域；手工更新仅覆盖目标 slot 的整张 roster、已确认 meta 及文件 checksum。slot `0..2` 可写完整 `0x28` 字节 meta，slot 3 只写前 `0x24` 字节，最后 4 字节由 checksum 覆盖。

标题 `title_action_dispatch @0x25ebb` 的 START0／LOAD1／CONTINUE2 分别是新游戏、四槽持久恢复、活动快照恢复。标题 LOAD 恢复 roster、stage、资源和配置后进入 `sub_26152 @0x26152` 城镇／出阵准备；酒店经 `sub_2670E @0x2670e` selector 0 进入 `field_manual_slot_dispatch @0x29300`，其 selector 1／2 分别调用手工 Save `@0x2968d`／Load `@0x2986f`。这些路径不替换战场 secondary `@0x19df7` 的活动 Save/Load。`@0x29620` 实为持久成员选择／详情循环，旧 `field_manual_slot_save` 误名已由命名输入更正。

手工 Save 无条件复制持久表的完整 `0xa00` 字节，不是当前活动 actor 表或 `roster_count` 条前缀；配置映射由原始 `0x26064..0x26098` 和 `0x29757..0x29791` 确认。B5 候选通过标题 LOAD 与酒店四槽 Save/Load 连接独立的 `fd2_save_manual_state` 准备状态；写回整张持久表与 `meta[0..9]`，保留其他区域及 slot 3 checksum 规则。实际恢复不经过活动快照导入，整体原版验收仍在进行，状态见[战场计划](https://github.com/soarqin/fd2sdl/blob/373e5c0bd21454793a20fc62ecb8addb18055dba/docs/plans/battlefield.md#7-b5第一关结算到下一关p1)。

首次在旅馆保存时，如果没有 `FD2.SAV`，`field_manual_slot_save @0x2968d`（原 `sub_2968D`）在 `0x296ee` 用 `0xff` 填满 `0x59cb` 字节，再写入所选手工槽和校验值。[从新游戏打完首战的记录](../tools/guest-coverage.md#2026-12-28-第十七批增量测试)确认，解密后 `0x0000..0x312a` 全为 `0xff`，包括 `0x30c4` 与 `0x30cc` 两个计数。SDL 只在整个活动区都为空时把内存快照中的两个计数设为 0，保留空关号和文件原字节。部分填充的活动区仍须通过计数和容量检查。

`field_manual_slot_picker @0x29bcb` 从共享 `53C57` 读取当前选择，调用者首次先置 0；第二参控制规范化等待读键或直接 BIOS 读键，**不是初始槽 index**。SDL 自有 `initial_slot` 参数不表示原版 ABI。`sub_29AB2 @0x29ab2` 按 `y=0x77+index*0x13` 绘制纵向四项：前缀 FDTXT549，空槽514，有效槽 `514+stage` 和地点 `550+stage`；保存／读取成功分别为 FDTXT660／478。

城镇手工 Load `@0x2986f` 只恢复准备状态，重建 FDICON cache 并把 `DS:0x3f56` 指向对应准备记录：canonical 数据 VA 为 `0x6238d + (stage-1)*0x1f`，object3 内偏移为 `0x238d + (stage-1)*0x1f`；运行时指针按本次 loader 映射，不把偏移当作绝对地址，不会立即恢复战场。出阵后才调用对应 stage entry；四槽不含活动单位、回合、metadata、事件完成表、镜头或焦点。这些状态由关卡资源与脚本重建，`sub_205DA @0x205da` 初始化回合 1 并清 cell-completed。B5 的 App 准备页已按这条路径接入 stage 1；旧 `fd2_field_game_load_manual_slot` 没有准备状态接收者，仍明确拒绝，不能以活动快照导入冒充。准备记录由 `sub_4E809 @0x4e809` 先减一再乘 31；已确认完整范围是 stage 1..26 的 806 字节，至下一独立学习表 VA `0x626b3`，SHA256 `e6332bf1c878f962553757101e3b45422a51ac1eead96ddbb80381a44af3c094`。原 getter 没有主动范围门；SDL 查询对 stage 0／27 及以上返回拒绝，不读取相邻数据或猜默认值。stage 0 活动恢复不绑定城镇准备记录。完整 FDICON bank 的预解码可复用，但不能替代准备／出阵的状态合同。

正常 START 经 `new_game_opening_play @0x3231b` 的 stage 32→31→0，不经过准备页。stage 0 胜利回调 `field_stage0_victory_execute @0x22ef6`（原 `sub_22EF6`）先完整播放本关 fragment 9，再按 `persistent_roster_sync_from_battle @0x11506`（原 `sub_11506`）同步持久表并写 stage 1；main 随后进入准备页，writer 保存当前 stage。因此正式首个四槽阶段是 1；标题虽只以 stage `0xff` 判空，也不拒绝 count 0，却没有正式生成 stage 0 手工槽的链或真实样本，不能把格式可编码值当作战场入口依据。

原版城镇手工读取 `@0x2986f` 先以 `slot+0xa00 == 0xff` 判空，再按 `byte523E7[stage]` 检查是否允许在商店内读取；不兼容时显示 FDTXT479。没有证据证明这些原版函数会安全拒绝坏 checksum 或畸形 count。SDL 的严格 `fd2_save_file_get_manual_slot()` 另外要求 count 在 `0..32`；`fd2_save_file_get_manual_slot_raw()` 仍保留空槽和未知字节，供正确 owner 的后续实现使用。截断、超长、checksum、slot 越界、无效标记、容量或阶段支持失败均须在 owner 交接前拒绝，不能截断或覆盖坏档。

从磁盘读取时，普通读档和保存前读取均在同一文件句柄上检查长度，并在读入的缓冲区内解密。只有校验和通过后才交付明文。内存接口保留调用方传入的密文，保存前只有打开文件返回 `ENOENT` 才初始化空档。

写回使用目标同目录内独占创建的临时文件，避免预置符号链接和并发 writer 共用固定 `.tmp` 路径；POSIX 在临时文件 `fsync`、rename 后继续 `fsync` 父目录，Windows 使用 `MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH`。

单位记录当前确认字段：

```
偏移   长度   字段
0x00   1      map_x
0x01   1      map_y
0x02   1      map_sprite_cache_class，按 `class*12` 取 FD2.TMP；随 stage 重建，不是稳定职业号
0x03   1      direction，sub_127E0 @0x127e0 按原byte选帧，特殊值不取模
0x05   1      flags，bit0 为不可见/失效；bit7 为本阶段已行动
0x06   1      side/camp，0 敌方，2 我方等
0x07   1      unit_id，参与基础/成长、DATO/FIGANI及地图资源选择
0x08   1      text_id，名称/跨关身份；转职或热身份改变不随unit_id重写
0x1a   5      magic_bits，40bit；学习按原byte／bit位置OR，不重建整表
0x20   1      movement_profile，`field_movement_profile_get` 按该值选择 20 字节地形成本表
0x21   1      level
0x22   6      attack/defense/hit+evasion/poison/paralysis/magic禁止计时byte
0x34   1      ai_behavior_raw；低半字节已确认分支0..5、7..11，6无已证合法handler，不自动补行为
0x35   1      ai_param_35；具体语义随 behavior 解释
0x36   1      ai_param_36；具体语义随 behavior 解释
0x37   2      base_attack，装备／状态派生的上游
0x39   2      base_defense
0x3b   1      movement_points，传给可达范围与路径搜索作为本次移动预算
0x3c   1      experience，单位EX；不等于原全局53EC8贡献
0x3e   2      base_accuracy
0x40   2      hp 当前值
0x42   2      hp 最大值
0x44   2      mp 当前值
0x46   2      mp 最大值
0x48   2      attack，角色/装备派生后的物理攻击
0x4a   2      defense，角色/装备派生后的物理防御
0x4c   2      accuracy，普通攻击命中值
0x4e   2      evasion，普通攻击回避值
```

单位记录的来源和派生链分为四类：

1. `field_unit_stage_template_append @0x35e6e` 将 placement 与 FDFIELD 26 字节模板重排到单位记录，并按 template level 与 unit ID 查询静态基础表。ID `<0x44` 使用 24 字节角色基础 record 和 11 字节成长 record：HP/MP 使用 `base + growth*(level-1)`，attack/defense/accuracy 基础值使用 `base + growth*level`；ID `>=0x44` 使用 10 字节敌军 record，各数值按 `coefficient*level` 生成。两条路径都写入种族索引 `0x1f`、movement/职业 profile `0x20`、level `0x21`、基础值 `0x37/0x39/0x3e`、movement points `0x3b` 和 HP/MP `0x40..0x47`。
2. 新游戏四名玩家没有 stage 模板构造步骤，但使用同一角色基础/成长表按 level 1 初始化，不再使用 stage 0 专用属性结构。
3. 存档加载按单位数逐字恢复完整 `0x50` 字节记录；恢复路径不能重新套用新建默认值，否则会覆盖 HP、MP、装备和剧情状态。
4. `field_unit_combat_stats_recompute @0x1b750` 从 `0x37/0x39/0x3e` 读取三项基础值，从 `0x0a..0x19` 遍历 8 个装备槽，并写入 `0x48/0x4a/0x4c/0x4e`。装备槽 flag bit `0x40` 表示已装备；装备表 record `+1/+3/+5/+7` 分别累加 attack/accuracy/defense/evasion。record `0x24` 非零时，accuracy 和 evasion 的共同基础值加 15；`0x22/0x23` 分别触发攻击和防御的 x87 比例修正。

DOSBox历史CPU捕获中unit96 level2为 `(profile,move,hp,mp,base attack,base defense,base accuracy)=(7,4,28,0,14,2,2)`，unit1 level2的HP46与原档一致。普通基础表域仍为角色0..31及敌军68..135；G2另按原stage32实际构造调用支持ID48／66的两个24B相邻读取窗，来源分别落在成长表／准备表内部，不能命名成新角色基础表或推广其余32..67新建。9张原单位／物品／法术／移动表的独立读集为8,528B，两alias另计48B。成长／转职32..67不因此受新建门限制。最终装备派生由 `field_unit_stats`完成，缺必需数据时保留原记录。

### 运行中成长、经验与状态字节

`field_growth_record_get @0x4e821`（原 `sub_4E821`）返回数据VA `0x620a1 + 11*index`。已确认完整范围为68条、748字节，至独立下一表基址 `0x6238d`，SHA256 `75bedc7308088625abc0b70c10115d94903008e7fb907a0acaadc22dc45af2a5`。前 10 字节为五对成长下限和上限，最后一字节为学习 selector。还原后的 `field_growth_stat_present_apply @0x1e529` 用 `74 0E` 在上下限相等时跳过随机块。其余情况取下限加共享随机数对差值的余数。历史 `EB 0E` 为最大成长补丁。

`field_magic_learning_record_get @0x4e7f2`（原 `sub_4E7F2`）返回数据VA `0x626b3 + 12*selector`。完整growth非ff引用覆盖0..19，共20×12=240字节，SHA256 `839200667f837136d3426ab952e455b1a63b3bbba8b9175eb895d4408ddd6fb9`；每行六对 `(level, magicID)`，有效magicID最大35。重复已学位仍OR并通知，例如unit28在level15／23两次学习11；不把duplicate当坏数据，也不把ff哨兵解释为可写出五byte之外的能力。

已有单位的运行中成长支持ID0..67，与上述初始创建器0..31边界不同；不能为成长重建整份单位。五个u16写点依次为 `0x37/0x39/0x3e/0x42/0x46`，加法按WORD回绕，HP／MP当前值保留。level先加1再显示489；非零成长在490..494的-3等待返回后写，学习位在587前OR，每级末重算。最终等待／关闭后才写EX byte。阈值100与精确等级门、贡献owner及错误边界见[session约束](../systems/battle-session.md)。

`field_unit_combat_stats_recompute @0x1b750` 的AP／DP状态缩放推翻旧nearest-even结论：按原控制字127f，先将signed基础／装备和乘binary64 `1.15`，PC53舍入后 `__CHP` 临时向0截断，再写WORD。12→13、20→23、100→114，负100→负114；整数 `115*value/100` 也不等价。AC／EV不乘1.15，`0x24`非零只先各加15。`verify_fd2_x87_stat_scale.py` 对两块原指令及原 `__CHP` 各执行全部 `-65536..65535`，实际C的volatile double中间值逐项相同；这是局部机器码验收，不是原版运行验收。

本轮运行证据覆盖受控普通治疗、一次升级学17、AI反击630经验连升六级，以及毒伤和六状态到期；不等于68条成长记录均已逐一实机。详情与最终合法SAV按原始字段验证；共享随机流、完整演出／音画及SDL回合编号横幅没有因此图形对齐，候选来源见[阶段记录](https://github.com/soarqin/fd2sdl/blob/373e5c0bd21454793a20fc62ecb8addb18055dba/docs/plans/stage-log.md)。

53EC8是未序列化的全局raw贡献，不是EX字段：物理满足side／敌ID门时逐击MOV覆盖，伤害／恢复／状态效果按其helper在指定写点ADD。恢复的signed实际差可为负，按DWORD回绕；玩家归一／cap99与AI奖励调用不同，不能存一份猜测的RNG或贡献checkpoint到SAV。`field_phase_status_tick @0x1a866` 的毒伤和六状态byte写序、提示前后暂停点及Load规则见session说明。

`field_ai_unit_execute @0x38cb3` 确认模板 byte `0x11` 写入的 record `+0x34` 是 AI behavior selector，低半字节在原版中分派 `0..5、7..11`；模板 byte `0x12/0x13` 对应 record `+0x35/+0x36`，由不同 behavior 作为目标文本编号或坐标等参数读取，不能统一命名。stage 0 初始 group 1/2 的 8 名 side 0 单位均为 behavior 0，两个参数均为 0。AI 查询、提交与自动 phase 的当前范围见[战场计划](https://github.com/soarqin/fd2sdl/blob/373e5c0bd21454793a20fc62ecb8addb18055dba/docs/plans/battlefield.md)，不在格式页维护实现进度。

`--prologue-preview` 不再从 FD2.SAV 推断 sprite。新游戏流程直接建立 `DAT_00003a45`，稳定标识是 record offset `0x07` 的 unit id；offset `0x02` 只是 FD2.TMP cache slot。

**验证**：

- 解密后的本地 slot 单位记录中，unit ID `0/9/4/30` 的 `(movement_profile,movement_points)` 分别可见 `(1,4)/(5,4)/(3,7)/(25,4)`；该样本只用于印证字段会随单位记录持久化。
- DOSBox 从新游戏实际运行至 stage 0，战前过场结束后的单位表给出：unit ID `0/9/4/30` 的 `(movement_profile,movement_points,hp,mp)` 分别为 `(1,4,42,0)`、`(5,4,28,8)`、`(3,7,48,0)`、`(25,4,50,0)`；首批敌军 unit ID 96 为 `(7,4,28,0)`。该捕获是 SDL stage 0 基线的权威新游戏证据。
- 同一 DOSBox 运行时内存捕获确认四名玩家的已装备物品和最终 `(AP,DP,HIT,EV)`：unit 0 为短剑 `0`、皮甲 `132`、未装备药草 `192`，数值 `(16,12,97,2)`；unit 9 为长棍 `52`、长袍 `164`，数值 `(11,7,86,1)`；unit 4 为刺矛 `20`、布衣 `128`，数值 `(26,6,92,2)`；unit 30 为威力手臂 `72`、战斗装甲 `178`，数值 `(22,14,92,2)`。原版 flag `0x80` 的隐藏槽 item byte 含 `0xff` 和其他未初始化残值，SDL 统一规范为 `0xff`，不把残值解释为库存。
- map sprite cache class 仅描述当时的 FD2.TMP 布局，不能用于 stage 32/31。

普通攻击核心由 `field_physical_attack_resolve @0x43edb` 确认。原函数先根据地形、装备与特效修正数值；这些外围规则仍待细分。修正后的确定性核心为：

```text
hit = rand()%100 < accuracy - evasion
if hit:
    critical = rand()%100 < critical_chance
    effective_defense = critical ? defense/2 : defense
    base = max(0, (attack - effective_defense) * 9 / 10)
    damage = base + (base/9 != 0 ? rand()%(base/9) : 0)
    hp_after = max(0, hp - damage)
```

外围 `field_physical_attack_sequence @0x43a6a` 每轮必定先消费一次 RNG。武器 item `+0x09 == 3`，或该次 `rand()%100 < 3` 时执行两击，否则一击；每击都重新执行上述物理核心，目标 HP 归零即停止。`field_physical_exchange @0x3a6a2` 在进攻序列后检查目标仍存活，并调用 `field_counterattack_is_available @0x442f0`：反击者 record `+0x26` 必须为 0、双方曼哈顿距离必须为 1、反击者首件已装备武器最小射程必须为 1。满足条件时交换双方，再执行完整的一／二击序列；反击本身不消费反击者的行动标志。

每一击在命中判定前先处理地形。`map_cell_info_at @0x3804c` 返回结构的 `+0x05` 是 FDSHAP terrain attr byte 1，即 `movement_cost_class`；攻击者以该值索引 `DS:0x1a12`，防御者索引 `DS:0x1a2a`，均为 32 位百分比，计算 `stat += stat*percent/100` 后才进入暴击／伤害。`field_unit_ignores_terrain_combat_modifier @0x1f183`（旧 dual 登记 `0x44397`）对 unit ID 28 强制返回 0；其他单位 movement profile 19 或 race 4/5 时返回 1 并跳过地形修正。战场信息面板在 `0x3ffe5/0x40005` 读取相同两张表；DOSBox debugger 在 battlefield overlay 已加载、`CS=0x0170`／flat `DS=0x0178` 时捕获到重定位后的访问地址 `0x1ada12/0x1ada2a`，完整六项分别为攻击 `{+5,0,-5,-5,-5,0}`、防御 `{0,0,+10,+10,-5,0}`。FDSHAP 全部奇数属性条目实际使用 class 0..5；stage 0 的 shape 0 只使用 0..2。SDL 已接入完整表，class >5 在消费 RNG 前拒绝。

`field_rng_next @0x4ebe3` 使用 16 位状态，按 `state = rol16(state + 0x9014, 3)` 步进并返回新状态。原版 CRT 启动后，共享状态为 `0`，Watcom `rand` 的状态为 `1`。`main @0x25bf4` 在 `0x25d90..0x25db1` 取首次 `rand` 返回值 `16838`，以 `16838 % 256` 为次数推进共享状态 198 次，得到 `0x5885`。`0x25d83` 读取的 BIOS 计时器低字用于初始化画面时钟。活动快照写入 `0x19f7a..0x1a136` 和读取 `0x10010..0x1044b` 均不读写共享状态 `DS:0x27b8`。逐击对照需要确认当前进程已经消费的随机数。SDL 的状态归属与提交边界见[战场会话](../systems/battle-session.md)。

暴击阈值来源分两层：基础值读取 `DS:0x24a8[attacker.record[0x20]-1]`；首件已装备武器 item record `+0x09 == 4` 时，再累加 `+0x0a`。同一次 DOSBox debugger capture 从重定位地址 `0x1ae4a8` 取得完整 30 字节基础表：`{5,3,3,5,3,3,0,18,5,3,3,12,3,3,12,10,6,3,3,7,3,3,30,18,0,0,0,0,0,0}`，索引对应 movement profile `1..30`。SDL 正式 session 已直接使用该表；测试仍可通过按攻击者 callback 覆盖。反击交换双方后会重新查询，`src/field_attack.[ch]` 再自动复现 type 4 武器加值。item `+0x09 == 2` 的路径会在命中判定前至少消耗一次 RNG，并可能再消耗一次后写防御者 `+0x25` 为 `2..5`。SDL 已在 `field_attack` 复现状态写入和 RNG 顺序；对应音效与闪烁演出仍省略。

`field_physical_attack_resolve @0x43edb` 的原始指令在完成命中、暴击和伤害浮动后，将钳制后的 HP 写入防御者 record `+0x40`（`mov [esi+0x40], ax`）。核心函数体不访问 record `+0x05`；外围 `field_physical_exchange @0x3a6a2` 在双方序列结束后调用 `field_defeated_units_finalize_entry @0x42d79`。其主体 `@0x42d83` 对视窗内 HP 0 actor 播放旋转／消散演出，随后遍历完整 actor 表，把每个 HP 0 record 的 `+0x05` **精确写为 1**。即使没有视窗内死亡单位，也走无演出的全表写入分支。SDL M6 省略死亡帧，但已复现该全表 flags 提交。

`src/field_combat.[ch]` 仅实现上述已确认核心，并要求调用方注入随机数。`field_attack` 已提供完整 profile 暴击基础表、terrain class 0..5 百分比、免疫判定、序列次数与 type 2 武器特效，`field_game` 在核心前应用这些外围规则并复现双击停止及邻接反击，再把同一流交给 `field_combat`。`damage` 对 HP 的实际扣减会钳制到当前 HP，同时保留公式产生的 `rolled_damage`；超出可保持原版 32 位中间运算语义的输入会被拒绝。

### 3.2 战场过场移动脚本（EXE 指针表）✅ 解释器格式

`field_movement_script_play @0x1366a`（原登记同名）通过 `field_movement_script_ptr @0x4eb48` 从canonical VA `0x627d8 + script_id*4` 取脚本指针。脚本字节流格式为：

```
u8 group_count
repeat group_count:
  u8 step_or_mode
  u8 actor_count
  repeat actor_count:
    u8 actor_id
    u8 direction
```

Mod 使用 [`movement_scripts.json` 的具名组和参与者](static-data.md#过场移动脚本)。构建时根据组数和参与者数量生成上述字节流。

若 `step_or_mode & 0x80 == 0`，解释器播放移动：每个 step 内将 actor 的 direction 写入单位记录 offset `0x03`，frame_phase(offset `0x04`) 依次设为 `1..6` 并刷新画面，随后按 direction 更新一格坐标：`0 => y+1`、`1 => x-1`、`2 => y-1`、`3 => x+1`。若最高位置位，`step_or_mode & 0x7f` 表示原地朝向/等待帧数；值为 0 时走特殊重绘路径，用于遮挡关系变化。

正式路径由 `field_actor_path_play @0x3869c` 按方向码 `0/1/2/3` 分派到下、左、上、右四个单格 helper：`field_actor_move_down_follow_camera @0x380be`、`field_actor_move_left_follow_camera @0x38221`、`field_actor_move_up_follow_camera @0x38399`、`field_actor_move_right_follow_camera @0x38529`。每个 helper 都先写 direction，再播放 `1..6` 相位，每相位移动 4 px 并等待一次 BIOS tick，第 6 相位后才提交单位格坐标。

单位向外移动且达到视窗阈值时，镜头不会等角色走完整格后跳动 24 px，而是在同一格的六个相位中同步移动。阈值为左/上 `<2`、右 `>=11`、下 `>=6`；镜头已到地图边界时只移动单位。修正后的 `tools/fd2_le_code0.bin` 中，五个入口为 `0x280be/0x28221/0x28399/0x28529/0x2869c`，与 corrected dual 地址逐字对应。

`field_cutscene_setup_units_camera @0x485da` 是过场 actor 初始摆放 helper。其 11 个参数依次为 `x_array, y_array, dir_or_array, first_actor, last_actor, special_actor, special_x, special_y, special_dir, camera_x, camera_y`；`dir_or_array < 4` 时作为固定 direction，否则作为 direction 数组指针。它写入 `DAT_00003a45` 的 `x/y/direction`，并同步 `DAT_00003aa9/03aad` 与 `DAT_00003ab1/03ab5` 镜头坐标。

`field_camera_pan_to @0x387f1` 先逐格完成 X 轴，再逐格完成 Y 轴，每格刷新一次并等待 vsync；确认键不终止镜头。开场在脚本 `0x64`、`0x69`、`0x62` 前将 `DAT_00003afb=1`：移动脚本每个 4 px 相位递增一次 DAC 暗度，边移动边渐出；新场景初始化随后调用 `palette_fade_in_light @0x44739` 渐亮。

`field_actor_footstep_play @code0 0x22230` 在每格 phase 1..5 完成显示与 BIOS tick 等待后被调用，phase 6 后不调用；多人脚本只传 actor 列表首项。它先调用 `field_unit_ignores_terrain_combat_modifier @code0 0xf183`：该 helper 对 unit ID `0x1c` 返回 0，因此该 ID 仍走 profile 表；只有 movement profile `19` 或 race `4/5` 固定选择 FDOTHER[31] sample 10，并在全局 `DS:0x4132` 计数可被 6 整除时播放。其余单位用 record `+0x20` 的 1-based movement profile 索引 object2 `DS:0x2725` 的 29 字节类别表 `{1,1,2,1,0,0,1,1,1,1,2,1,0,0,3,1,1,1,3,1,0,0,1,1,1,1,1,1,1}`：类别 0/1 分别在计数可被 6/4 整除时播放 sample 9，其他类别在可被 9 整除时播放 sample 11；每次 helper 调用最后都将该 8 位计数加一。SDL 将计数保存在共享 `fd2_field_audio` 中，跨 stage 与后续 field event 持续，并通过 primary PCM handle 重启上一声。

指针表canonical VA `0x627d8`共106槽／424B，LE fixup目标按object3 relbase解释。G2已独立核106条计数流，消费长度总和2,896B；完整原候选payload `0x62980..0x634d2`为2,898B，重叠和未消费尾分别保留。script24按计数跨下一指针2B，script84余4B不能当作额外group。原mode三族为普通移动、设置方向并等待、mode80临时抬图；移动坐标direction0下／1左／3右／其它上，raw方向保留，direction5的实际cache读窗另验，不取模修值。actor最大83落96活动容量内，调用仍须检查当次count；普通移动保留hidden槽的方向及BYTE坐标回绕。106条有限语法支持不自动开放全部stage绑定，0..19／90..105的历史运行身份与新族定向验收分列。

`DS:0x1d71` 是关卡过场分发表，当前按 30 项处理；相邻 `DS:0x1de9` 是进入战场前的另一张分发表，不应混入 stage dispatch。`tools/analyze_fd2_stage_code.py` 默认使用 `tools/fd2_le_code0.bin`；object1 fixup target 直接进入 object1 code0；应采用 `dump_fd2_fixup_table.py` 输出的 `code0` 或 `dual` 地址。

第一关后续事件分支仍包含 fragment `3..5` 和 `field_camera_pan_to(5,0x11)` 等调用；它们不属于初始开场。`DAT_00003aa9/DAT_00003aad` 表示战场视窗左上角格坐标。`field_actor_is_hidden @0x59aa8` 读取 actor flags bit0。

### 3.3 FDICON.B24 与 FD2.TMP ✅ 地图角色帧源和运行期缓存

`FDICON.B24` 是完整地图角色帧源，不是普通 B24 图标。文件结构与 FDSHAP 偶数条目相同：

```
偏移   长度       字段
0x00   2          width = 24
0x02   2          height = 24
0x04   2          frame_count = 1680
0x06   4*1680     frame_offsets
?      变长       24×24 RLE frames
```

SDL 要求 B24 的帧偏移位于表尾之后或恰好在表尾，且严格递增。每帧须在下一偏移（末帧为文件末尾）之前解出 24 行。TMP 目录允许偏移重复或重排，读取时从指定偏移测量一个完整帧。两种格式共用 RLE 指令解码，透明跳过和隔点写入都保留目标中未写的像素。

共 `140×12` 帧。稳定帧号为：

```
frame_idx = unit_id * 12 + direction * 3 + frame_phase
```

`FUN_0000e761 @0x4622d` 按 actor record offset `0x07` 的 `unit_id`，从 FDICON.B24 复制 12 帧到 FD2.TMP，并把运行期 cache slot 写入 record offset `0x02`。`fd2tmp_map_sprite_load @0x53b6f` 再将固定大小 `0x32a00` 的 FD2.TMP 读入 `DAT_00003a61`。`map_actor_blit_24x24 @0x42c34` 对缓存使用：

```
frame_idx = cache_class * 12 + direction * 3 + frame_phase
frame_ptr = DAT_00003a61 + *(u32 *)(DAT_00003a61 + frame_idx * 4)
```

FD2.TMP 会在 stage 初始化时原地重写，不能作为跨 stage 的稳定资源。原版实机捕获到的 cache 映射为：

| stage | cache class → FDICON unit id |
|-------|------------------------------|
| 32 | `0→48, 1→66, 2→0, 3→4, 4→68, 5→69` |
| 31 | `0→0, 1→4, 2→75, 3→30, 4→9` |
| 0 | `0→0, 1→9, 2→4, 3→30, 4→96` |

三份历史缓存的压缩帧与FDICON.B24对应ID字节一致。SDL直接读取FDICON，但G2按原cache class→ID旁路映射选帧；热身份改变保留旧图，不能改成总以当前unit ID选帧。原Load `0x10010`逐raw当前ID重新调用 `0x11019`，故Load后按新ID重建映射；SDL保留完整80B及存档raw2，仅重建旁路，不增加SAV字段或依赖DOSBox旧TMP文件。普通方向和已证direction5跨cache读取均由实际映射校验；raw26非0时由共享视觉tick给0／1横移并强制组内frame0，不消费业务RNG。

移动阶段使用 actor record offset `0x04` 的 `1..6` 相位，每帧沿方向偏移 4 px，第 6 帧跨满 24 px。`field_animation_phase_update @0x37b91` 约每 275 ms 推进共享 idle 相位；`map_actor_blit_24x24 @0x42c34` 对 offset `0x04 == 0` 的所有静止 actor 使用该全局相位，并将 phase 3 映射回 phase 1，因此某个角色移动时，其他角色仍以 `0,1,2,1` 序列播放 idle 动画。

## 4. 音频相关文件

| 文件 | 用途 |
|------|------|
| `FDMUS.DAT` | 15 项有效 Miles XMIDI 音乐序列 |
| `FDOTHER.DAT[31]` | 13 项 unsigned 8-bit mono PCM bank，固定加载到 `DS:0x3eec` |
| `FDOTHER.DAT[77]` | 4 项标题 PCM bank |
| `FDOTHER.DAT[78]` | 1 项 ANI[1] 标题文字飞入 PCM bank |
| `FDOTHER.DAT[80]` | 16 项战场 PCM bank，固定加载到 `DS:0x3b13` |
| `FDOTHER.DAT[95]` | 1 项 group arrival PCM bank |
| `*.MDI` | AIL 音乐驱动（AdLib/OPL3/SB/MPU401/...），不是音乐资源 |
| `*.DIG` | AIL 数字采样驱动，不是音效资源 |
| `SAMPLE.BNK` | 头为 `01 00 ADLIB-` 的乐器名称与 AdLib 元数据 |
| `SAMPLE.AD` / `SAMPLE.OPL` | 内容相同，开头为 Miles AIL `patch, bank, offset` 音色目录 |
| `DIG.INI` / `MDI.INI` | 驱动配置 |
| `AILDRVR.LST` | 可用驱动列表 |

PCM bank 是嵌套 `LLLLLL` 容器，子条目是原始样本字节，不含每条目 WAV header；AIL 初始化默认值为 11025 Hz、loop count 1、pan 64。`SAMPLE.BNK` 与 `.AD/.OPL` 的角色分工仍待确认，`.MDI/.DIG` 不作为 SDL 运行依赖。

样本索引、动态 bank、primary/secondary handle、淡变与捕获范围统一见[音频调用依据](../reverse-engineering/audio.md)；本节只维护资源布局。

## 5. 嵌套 .DAT 归档

FDOTHER.DAT 中部分条目本身也是 .DAT 归档（6 字节 "LLLLLL" 魔数开头）：

| 条目 | 用途 | 子条目数 | 关键子条目 |
|------|------|---------|-----------|
| [7] | 标题画面 | 7 | sub[0]=320×200标题图, sub[1-6]=菜单文字(61×7等) |
| [0x4d] | 片头底图 | 4 | sub[0]=片头背景(非标准RLE) |

**验证**：FDOTHER[7] 用 `fd2_archive_open_mem()` 打开后，sub[0] 成功解码为 320×200，
用调色板[8]渲染得到 159 色标题图，主色 rgb(36,0,0) 与 DOSBox 实机一致。

其他 PCM 嵌套 bank 的条目数见 §4；具体 cue 见[音频调用依据](../reverse-engineering/audio.md)。图像子条目按 §2.1 的统一 RLE 规则读取，不另设嵌套版解码方案。
