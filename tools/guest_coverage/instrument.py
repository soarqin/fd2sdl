"""将可选的本地取指探针放进 DOSBox 0.74-3 的独立构建树。"""

from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[2]


def instrument(source):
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
    (core.parent / "fd_guest.inc").write_bytes(Path(__file__).with_name("trace.inc").read_bytes())
    core.touch()


if __name__ == "__main__":
    instrument(Path(sys.argv[1]))
