"""将可选的本地取指探针放进 DOSBox 0.74-3 的独立构建树。"""

import argparse
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]


def observer(swap=False):
    """保留旧探针的字节。换盘版只加一个同步调用 DOSBox 自带 Ctrl+F4 处理器的命令。"""
    raw = Path(__file__).with_name("trace.inc").read_bytes()
    if not swap:
        return raw
    anchor = b"        case 8:"
    if raw.count(anchor) != 1:
        raise ValueError("unexpected DOSBox command table")
    command = b"        case 9: ::swapInNextDisk(true); respond(age); break;\n"
    return b"extern void swapInNextDisk(bool);\n" + raw.replace(anchor, command + anchor)


def instrument(source, swap=False):
    if not source.resolve().is_relative_to(ROOT / "build/test-artifacts/runs"):
        raise ValueError("use a disposable DOSBox source tree below build/test-artifacts/runs")
    core = source / "src/cpu/core_normal.cpp"
    loop = source / "src/dosbox.cpp"
    for path, anchor, replacement in (
        (
            core,
            '#include "paging.h"\n\n#if C_DEBUG',
            '#include "paging.h"\n#include "fd_guest.inc"\n\n#if C_DEBUG',
        ),
        (
            core,
            "\t\tLOADIP;\n\t\tcore.opcode_index",
            "\t\tLOADIP;\n\t\tguest_pc::sample(core.cseip);\n\t\tcore.opcode_index",
        ),
        (
            loop,
            "static Bitu Normal_Loop(void) {",
            "extern void fd_guest_tick();\nstatic Bitu Normal_Loop(void) {",
        ),
        (loop, "\t\t\t\tTIMER_AddTick();", "\t\t\t\tfd_guest_tick();\n\t\t\t\tTIMER_AddTick();"),
        (loop, "if (GCC_UNLIKELY(ticksLocked))", 'if (GCC_UNLIKELY(ticksLocked || getenv("FD_GUEST_FD")))'),
    ):
        text = path.read_text(encoding="latin1")
        if replacement in text:
            continue
        if text.count(anchor) != 1:
            raise ValueError(f"different DOSBox source in {path}")
        path.write_text(text.replace(anchor, replacement), encoding="latin1")
    (core.parent / "fd_guest.inc").write_bytes(observer(swap))
    core.touch()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("--swap", action="store_true")
    parser.add_argument("--check", action="store_true")
    args = parser.parse_args()
    if args.check:
        sys.exit((args.source / "src/cpu/fd_guest.inc").read_bytes() != observer(args.swap))
    instrument(args.source, args.swap)
