"""在独立的 Unicorn 进程内记录两个 LE 程序实际到达的原指令。

地址只取 object 1 的 relbase VA。原版对照常在代码钩子内代替被调用者，
因此最后登记采样钩子，核对 EIP 与本次重定位后的指令字节。
"""
from contextlib import contextmanager
from hashlib import sha256
import json
from pathlib import Path
import runpy
import sys
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[1]


def digest(path):
    h = sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def original(game, executable):
    """只接受当前参照程序，不沿用旧镜像或运行时线性地址。"""
    from rebuild_fd2_analysis import parse_le, parse_objects
    if game == "fd2":
        manifest, key, name = "formats/original-reference.json", "files", "FD2.EXE"
    elif game == "fdps":
        manifest, key, name = "fdps/reference-identity.json", "installation", "FDPS.EXE"
    else:
        raise ValueError(game)
    expected = json.loads((ROOT / "docs" / manifest).read_bytes())[key][name]
    data = executable.read_bytes()
    if len(data) != expected["size"] or sha256(data).hexdigest() != expected["sha256"]:
        raise ValueError(f"wrong original executable: {executable}")
    if game == "fd2":
        from fd2_original_cpu import checked_image
        image, _ = checked_image(executable, None)
        objects = parse_objects(data, parse_le(data))
    else:
        from fdps.check_le import read_model, relocate
        _, objects, _, raw, fixups = read_model(data)
        image = bytes(relocate(raw, fixups, {obj.index: obj.relbase for obj in objects}))
    code = objects[0]
    if code.index != 1 or code.relbase != 0x10000 or not code.flags & 4:
        raise ValueError("unexpected code object")
    return image, dict(game=game, executable_sha256=expected["sha256"],
                       image_sha256=sha256(image).hexdigest(), base=code.relbase, size=code.vsize)


@contextmanager
def trace(image, identity):
    import unicorn
    from unicorn.x86_const import UC_X86_REG_EIP
    begin = identity["base"]
    end = begin + identity["size"]
    hits = {}
    redirects = set()
    starts = 0
    result = {}
    start = unicorn.Uc.emu_start
    add = unicorn.Uc.hook_add

    def observe(cpu, pc, size, _):
        if pc in hits:
            return
        # emu_stop 会中断后续钩子，reg_write(EIP) 跳过的地址仍可能进入这里。
        if cpu.reg_read(UC_X86_REG_EIP) != pc:
            redirects.add(pc)
            return
        if not (1 <= size <= 15 and begin <= pc and pc + size <= end):
            raise ValueError(f"invalid instruction {pc:#x}+{size}")
        if cpu.mem_read(pc, size) != image[pc:pc+size]:
            raise ValueError(f"modified code at {pc:#x}")
        hits[pc] = size

    def hook(cpu, kind, *args, **kwargs):
        # 有的测试在两次 emu_start 之间才添加替身。
        if kind & unicorn.UC_HOOK_CODE and hasattr(cpu, "_fd_trace"):
            cpu.hook_del(cpu._fd_trace)
            del cpu._fd_trace
        return add(cpu, kind, *args, **kwargs)

    def execute(cpu, *args, **kwargs):
        nonlocal starts
        if not hasattr(cpu, "_fd_trace"):
            cpu._fd_trace = add(cpu, unicorn.UC_HOOK_CODE, observe, begin=begin, end=end-1)
        starts += 1
        return start(cpu, *args, **kwargs)

    with patch.object(unicorn.Uc, "hook_add", hook), patch.object(unicorn.Uc, "emu_start", execute):
        yield result
    if not hits:
        raise ValueError("no original instructions observed")
    result.update(identity=identity, unicorn=unicorn.__version__, starts=starts,
                  redirected=sorted(redirects), instructions=sorted(hits.items()))


def measure(game, executable, output, script, args):
    if not __debug__:
        raise RuntimeError("reference assertions must be enabled")
    root = ROOT / "build/test-artifacts/runs"
    if root.resolve() != root or not output.resolve().is_relative_to(root) or output.is_symlink():
        raise ValueError("trace must be a new file under build/test-artifacts/runs")
    image, identity = original(game, executable)
    sys.path.insert(0, str(script.parent))
    sys.argv = [str(script), *args]
    with trace(image, identity) as report:
        try:
            runpy.run_path(str(script), run_name="__main__")
        except SystemExit as exit_status:
            if exit_status.code not in (None, 0):
                raise
    if digest(executable) != identity["executable_sha256"]:
        raise ValueError("original changed during test")
    scripts = {script, Path(__file__).resolve()}
    for module in tuple(sys.modules.values()):
        path = getattr(module, "__file__", None)
        if path and str(path).endswith(".py") and Path(path).is_relative_to(ROOT / "tools"):
            scripts.add(Path(path).resolve())
    report["sources"] = {path.relative_to(ROOT).as_posix(): digest(path) for path in sorted(scripts)}
    with output.open("x", encoding="utf-8") as stream:
        json.dump(report, stream)


if __name__ == "__main__":
    game, exe, output, script, *args = sys.argv[1:]
    measure(game, Path(exe), Path(output), Path(script).resolve(strict=True), args)
