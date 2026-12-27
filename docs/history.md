# 历史证据索引

截至 F6 的开发计划已结束，不再随当前源码维护。阶段稿、一次性夹具、冻结候选身份和当时的复跑命令保留在 Git 中。查阅或复现历史结果时，使用同一提交的源码与文档，不把旧命令直接套到当前目录结构。

- [阶段完成摘要与证据索引](https://github.com/soarqin/fd2sdl/blob/373e5c0bd21454793a20fc62ecb8addb18055dba/docs/plans/completed-stages.md)
- [阶段记录、候选与失败原件索引](https://github.com/soarqin/fd2sdl/blob/373e5c0bd21454793a20fc62ecb8addb18055dba/docs/plans/stage-log.md)
- [原版差异与证据矩阵](https://github.com/soarqin/fd2sdl/blob/373e5c0bd21454793a20fc62ecb8addb18055dba/docs/plans/full-alignment-audit.md)
- [F6 Windows SDL 统一回归记录](https://github.com/soarqin/fd2sdl/blob/373e5c0bd21454793a20fc62ecb8addb18055dba/docs/plans/f6-sdl-regression.md)

原版、SDL、自测、局部机器码差分与离线重判各自有效，不相互代替。历史 Windows 结果不视作本次构建或 Linux 已验证。当前测试入口见[工具速查](tools/README.md)，原版来源规范见[格式与逆向文档](README.md)。

[2026-12-27 原版覆盖基线](tools/guest-coverage.md#2026-12-27-覆盖基线)分别记录完整进程、局部原指令对照及两者的地址并集。若本机证据丢失，按[原版介质恢复步骤](tools/guest-coverage.md#没有历史存档或录制时)重新采集。

## 风之纹章

FDPS 早期 P1 至 P6 的实施记录保留在提交 `c226fe8`。首版清理前的更新日志记录了原版取时、战场事件、存档与介质的逐项对照，可按当时的候选、夹具与平台查阅。0.1.0 逐关验收战役入口、特殊条件、胜负和战后交接，保留[首版验收记录](plans/fdpssdl-0.1.0.md)。[历史计划与实施记录](https://github.com/soarqin/fd2sdl/blob/c226fe85549c14629318e4e477f8ffd54bbc1269/docs/plans/fdpssdl.md) · [首版清理前的详细记录](https://github.com/soarqin/fd2sdl/blob/a0647956ca3140b3a49c34d79c1d3f6522c79016/CHANGELOG-fdps.md) · [当前更新日志](../CHANGELOG-fdps.md)
