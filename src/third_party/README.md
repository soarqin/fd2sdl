# 第三方组件

本目录保留 BGM 运行组件及历史事件转换组件，不包含完整 libADLMIDI core。当前运行路径只引用 OPL AIL model 和 Nuked OPL3；历史源码停止引用后仍保留来源与许可证。

| 组件 | 上游版本 | 许可证 | 用途 |
|------|----------|--------|------|
| BW MIDI Sequencer | libADLMIDI commit `9760df4e0acfe27818dee38e786f3b1fea8c8e7f` | MIT；见 `midiseq/LICENSE.txt` | 历史事件解析与时序路径；当前 BGM 不再引用 |
| XMIDI converter | 同上，`midiseq/impl/cvt_xmi2mid.hpp` | 原头为 LGPL-2.0-or-later，本项目选择允许的 LGPL 2.1；见文件头和 `midiseq/LICENSE.xmi-lgpl-2.1` | 历史 XMIDI→MIDI 转换路径；当前 BGM 不再引用 |
| Nuked OPL3 | 同上，Nuked OPL3 1.8 | LGPL-2.1-or-later；见源文件头和 `LICENSE.nukedopl3` | 生成 OPL PCM |
| OPL AIL model | 同上，`model_ail.c` | MIT；见源文件头和 `LICENSE.opl-models-mit` | 复现 AIL 频率与音量量化公式 |

`src/fd2/bgm.cpp` 直接按原 EVNT 和32个 duration槽推进，读取 `SAMPLE.AD`，按已确认的 SBPRO2.MDI 双算子分支分配20个逻辑槽／18个硬件channel，再驱动 OPL AIL model 与 Nuked OPL3。转换后的 MIDI note-off 不能完整保留原槽顺序、满槽和同 tick EOT／fade，因此局部替换事件调度，不重选 OPL 合成器。Windows／Linux 沿用项目 CMake 及相同许可；本轮仅在 Windows 执行，Linux 未验。原版资源仍只读加载，不复制到本目录。

2026-11-07用户选择保留Nuked原始响度与音色，2026-11-14在新终态中再次明确保留，并登记为 `EX-AUDIO-NUKED`。不增加补偿增益或新的音色测量；这是有意差异，不是原版一致。当前版本／本地文件身份和影响层见[F5记录](../../docs/plans/f5-source-research-history.md#保留nuked的例外身份与归因)，历史测量见[音频计划](../../docs/plans/audio.md#a7保真与场景对照p2)。该选择不改变第三方许可义务，不豁免PCM、共同DC算法、事件时序或清理。

外部音色评估脚本 `tools/render_fd2_opl_prototype.sh` 使用 Linux／Bash 和上游完整源码，独立于运行时；其平台条件见[工具速查](../../docs/tools/README.md#离线音频对照)。构建与打包在两平台都必须保留以上许可证，不能因静态链接而省略许可义务。

项目自有代码采用根目录 MIT 许可。SDL、包含组件和静态发布的重建材料要求统一见[许可与第三方声明](../../THIRD_PARTY_NOTICES.md)，不以本表代替上游许可原文。

## 启动设置字形

`setup-glyphs.hex` 是 GNU Unifont 15.1.05 的字形子集，来源为 SDL 源码随附的 `test/unifont-15.1.05.hex`，原文件 SHA256 为 `fefddbdd1743e6706dd03e9e1109c20b42283c3172491c7443ccaa632d31f9d5`。字形采用随源文件分发的 [OFL 1.1](LICENSE.unifont)。增加界面文字时，从同一上游文件运行 `python tools/static_data/setup_font.py --hex <完整字体.hex> src/third_party/setup-glyphs.hex src/fd2/launcher.c src/fd2/settings.c src/fdps/launcher.c`。常规构建按程序生成字形表，缺字会报告对应字符。
