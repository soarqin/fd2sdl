"""核对五个联动箱的战场默认命令和方向键。只读配对中的菜单，两端实窗无需重新执行。"""
import argparse
import json
from pathlib import Path
import struct
import subprocess
import tempfile

from audit_fd2_checkpoints import ROOT, load_json, sha
from fd2_chest58_evidence import LinkedChests, META, UNITS, prepare_chest
from fd2_opening_evidence import ORIGINAL
from fd2_original_cpu import checked_image, with_stack_check_stub
from fd2_settlement_evidence import checked_image as screenshot
from fd2_stage_settlement import checked_session
from run_original_comparison import archive_entry
from verify_fd2_event_cells import load_map

STACK, STOP, ACTORS, DISABLED = 0x88000, 0x81000, 0x82000, 0x85000


def original(image, data, grid, meta, attrs):
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    cpu = with_stack_check_stub(image)
    load_map(cpu, grid, meta, attrs)
    count = data[META+1]
    actors = data[UNITS:UNITS+count*80]
    cpu.mem_write(ACTORS, actors)
    cpu.mem_write(0x53a45, struct.pack("<I", ACTORS))
    cpu.mem_write(0x53beb, struct.pack("<I", count))
    cpu.mem_write(0x53ab1, struct.pack("<II", *actors[:2]))
    cpu.mem_write(STACK, struct.pack("<II", STOP, 0x90000))
    cpu.reg_write(UC_X86_REG_ESP, STACK)
    cpu.emu_start(0x4df4c, STOP, count=20000)
    if cpu.reg_read(UC_X86_REG_EIP) != STOP:
        raise ValueError("原版地图未初始化")
    opened = []

    def skip_open(c, address, size, user):
        # 只跳过图标展开，保留两次首项选择以及中间的物品和法术判定。
        sp = c.reg_read(UC_X86_REG_ESP)
        ret, _, table = struct.unpack("<III", c.mem_read(sp, 12))
        if table != DISABLED:
            raise ValueError("菜单禁用表或调用次数异常")
        opened.append(list(struct.unpack("<4I", c.mem_read(table, 16))))
        c.reg_write(UC_X86_REG_ESP, sp+4)
        c.reg_write(UC_X86_REG_EIP, ret)

    cpu.hook_add(UC_HOOK_CODE, skip_open, begin=0x1741c, end=0x1741c)
    if image[0x53f12:0x53f22] != bytes(16):
        raise ValueError("初始禁用表变化")
    cpu.mem_write(DISABLED, image[0x53f12:0x53f22])
    selections = []
    # @0x18890 的原地分支在下级取消后传回原表，只复算重开时的可用性。
    for i in range(2):
        cpu.mem_write(STACK, struct.pack("<IIII", STOP, 0, DISABLED, 0))
        cpu.reg_write(UC_X86_REG_ESP, STACK)
        cpu.emu_start(0x18d8c, 0x177fc, count=200000)
        if (cpu.reg_read(UC_X86_REG_EIP) != 0x177fc or len(opened) != i+1
                or cpu.mem_read(ACTORS, len(actors)) != actors):
            raise ValueError("未抵达首次等待或改写了单位")
        selections.append(struct.unpack("<I", cpu.mem_read(0x53c57, 4))[0])
    disabled = list(struct.unpack("<4I", cpu.mem_read(DISABLED, 16)))
    if selections[0] != selections[1] or disabled != opened[1]:
        raise ValueError("重开后选择或禁用表变化")
    return dict(opening=opened[0], disabled=disabled, selected=selections[0], reopen=opened[1])


def observed(oracle, side, kind):
    report = checked_session(side, kind)
    proc, = report["processes"]
    if (report["source"] != oracle.info or side["save_sha256"] != oracle.info["fixture_sha256"]
            or side["program"] != report["exe_sha256"]):
        raise ValueError("实窗输入不匹配")
    cmd, wait = [p for p in report["checkpoints"] if p["name"] in ("command", "wait")]
    down, = [k for k in report["inputs"] if k.get("key") == "DOWN"]
    msg = down["delivery"]
    if (down["pid"] != proc["pid"] or msg["pid"] != proc["pid"] or not msg["ok"] or
            msg["backend"] != "PostMessageW HWND" or not msg["key_down_sent"] or not msg["key_up_sent"]
            or not msg["foreground_guard_ok"] or not cmd["time"] <= down["time"] < wait["time"]):
        raise ValueError("无法确认下移输入")
    frames = {}
    for point in (cmd, wait):
        key = point["name"]
        frame = screenshot(point, Path(side["directory"])/(key+".bmp"))
        match = oracle.match(key, frame)
        if not match or match["matches"] != point["matches"]:
            raise ValueError("无法还原菜单图标")
        frames[key] = [m["frame"] for m in match["matches"]]
    if frames["command"] not in ([2, 5, 6, 9], [2, 5, 7, 9]) or frames["wait"] != [2, 5, 6, 10]:
        raise ValueError("命令禁用或高亮资源不同")
    return dict(report=side["report_sha256"], frames=frames)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("image", "probe", "pairs", "source"):
        parser.add_argument("--"+name, required=True, type=Path)
    args = parser.parse_args()
    image, count = checked_image(ORIGINAL/"FD2.EXE", args.image)
    field = (ORIGINAL/"FDFIELD.DAT").read_bytes()
    grid, meta = archive_entry(field, 75), archive_entry(field, 76)
    attrs = archive_entry((ORIGINAL/"FDSHAP.DAT").read_bytes(), meta[0]*2+1)
    probe = sha(args.probe)
    runs = (ROOT/"build/test-artifacts/runs").resolve(strict=True)
    for folder in (ORIGINAL, ROOT/"build/test-artifacts/dosbox-reference", args.source.parent):
        path = folder.resolve(strict=True)
        if path == runs or path in runs.parents or runs in path.parents:
            raise ValueError("临时目录与原件重合")
    outcomes, evidence = {}, []
    expected = {(i, "take") for i in range(5)} | {(2, s) for s in ("no", "cancel", "full")}
    with tempfile.TemporaryDirectory(dir=runs, prefix="commands25-") as temp:
        for path in sorted(args.pairs.glob("chest-stage25-*/pair.json")):
            pair = load_json(path)
            source = pair["source"]
            box, choice = source["box"], source["choice"]
            expected.remove((box, choice))
            fixture = source["fixture_sha256"]
            oracle = LinkedChests(args.source, box, choice)
            if oracle.info != source:
                raise ValueError("输入来源不匹配")
            if fixture not in outcomes:
                save = Path(temp)/f"{fixture}.sav"
                save.write_bytes(oracle.initial)
                _, data, _ = prepare_chest(args.source, box, choice)
                dos = original(image, data, grid, meta, attrs)
                sdl = json.loads(subprocess.check_output([args.probe.resolve(), save, "--command25"], cwd=ROOT, timeout=30))
                if sha(save) != fixture:
                    raise ValueError("输入档被改写")
                outcomes[fixture] = dict(original=dos, sdl=sdl, equal=(sdl == dict(dos, down=3) and
                    dos["selected"] == 2 and dos["disabled"] == [1, 1, 0, 0] and dos["opening"] == [1, 0, 0, 0]))
            evidence.append(dict(pair=sha(path), box=box, choice=choice, fixture=fixture,
                original=observed(oracle, pair["original"], "original"), sdl=observed(oracle, pair["sdl"], "sdl")))
    if expected or sha(args.probe) != probe:
        raise ValueError("路线不全或候选变化")
    errors = sum(not row["equal"] for row in outcomes.values())
    print(json.dumps(dict(image=sha(args.image), fixups=count, probe=probe, errors=errors,
                          entries=[0x18d8c, 0x177fc], stubs=[0x3702f, 0x1741c],
                          fixtures=outcomes, evidence=evidence), indent=2))
    return int(bool(errors))


if __name__ == "__main__":
    raise SystemExit(main())
