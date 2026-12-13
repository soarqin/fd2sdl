"""原版 1a813 对照 30 关的回合表查询，另验第 26 关 65 的首次和重复回调。"""
import argparse
import json
from pathlib import Path
import struct
import subprocess

from audit_fd2_checkpoints import ROOT, recording, sha
from fd2_original_cpu import checked_image, with_stack_check_stub
from fd2_save_checks import decode_save
from original_reference import REFERENCE, load_json
from run_original_comparison import archive_entry
from run_original_end_turn import META
from verify_fd2_event_checkpoints import snapshot

STACK, STOP, TABLE, FLAGS = 0x88000, 0x81000, 0x90000, 0x91000


def schedule(image, field, probe):
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP, UC_X86_REG_EAX, UC_X86_REG_EBX

    call, resume = 0x1a85a, 0x1a861
    if image[call:resume] != bytes.fromhex("ff 14 85 91 1b 05 00"):
        raise AssertionError("unverified field_turn_event_check call")
    cpu = with_stack_check_stub(image)
    cpu.mem_write(0x53a55, struct.pack("<I", TABLE))
    found = []

    def observe(c, address, size, data):
        # 只比较 slot 顺序、编号、阶段和输入回合。保留回调前的现场并跳到调用者清栈处。
        found.append((c.reg_read(UC_X86_REG_EBX), c.reg_read(UC_X86_REG_EAX)))
        c.reg_write(UC_X86_REG_EIP, resume)

    cpu.hook_add(UC_HOOK_CODE, observe, begin=call, end=call)
    lines = subprocess.check_output([str(probe), "--turns"], timeout=90, cwd=ROOT).decode("ascii").splitlines()
    records, count = iter(lines), 0
    cases = []
    for stage in range(30):
        if next(records, None) != f"STAGE {stage}":
            raise AssertionError("missing stage or extra event")
        metadata = archive_entry(field, 3*stage+1)
        cpu.mem_write(TABLE, metadata)
        entries = []
        for turn in range(257):
            cpu.mem_write(0x53bef, struct.pack("<I", turn))
            for phase in range(3):
                found.clear()
                cpu.mem_write(STACK, struct.pack("<II", STOP, phase))
                cpu.reg_write(UC_X86_REG_ESP, STACK)
                cpu.emu_start(0x1a813, STOP, count=1000)
                if cpu.reg_read(UC_X86_REG_EIP) != STOP:
                    raise AssertionError("original turn query did not return")
                for slot, code in found:
                    expected = f"DUE {turn} {phase} {slot} {code}"
                    if next(records, None) != expected:
                        raise AssertionError(f"stage {stage}, expected {expected}")
                    entries.append((turn, phase, slot, code))
                count += 1
        if len(entries) != 16 or sorted(r[2] for r in entries) != list(range(16)):
            raise AssertionError("unobserved or repeated schedule slot")
        cases.append(dict(stage=stage, slots=entries))
    if next(records, None) is not None:
        raise AssertionError("unexpected extra turn events")
    return dict(queries=count, slots=sum(len(r["slots"]) for r in cases),
                empty=sum(a[3] == 255 for r in cases for a in r["slots"]), cases=cases)


def callback65(image, source, probe):
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    record = recording(source, load_json(REFERENCE))
    path = source/"turn-003.SAV"
    digest = sha(path)
    if (record["stage"] != 26 or record["issues"] or not any(
            s["file"] == path.name and s["sha256"] == digest for s in record["saves"])):
        raise ValueError("unverified action 63 source")
    plain = decode_save(path)
    start, = struct.unpack_from("<I", image, 0x51b91+65*4)
    if (start != 0x35cf1 or plain[META] != 3 or plain[0x30b3] or
            plain[3:12] != bytes((2, 63, 0, 255, 65, 0, 255, 255, 0))):
        raise AssertionError("wrong source or dispatch")
    output = subprocess.check_output([str(probe), str(path), "--scheduled-65"], timeout=30, cwd=ROOT)
    events = [json.loads(line[6:]) for line in output.splitlines() if line.startswith(b"EVENT ")]
    if len(events) != 2 or sha(path) != digest:
        raise AssertionError("missing callbacks or changed original save")
    cpu = with_stack_check_stub(image)
    cpu.mem_write(0x53a55, struct.pack("<I", TABLE))
    cpu.mem_write(0x53ad5, struct.pack("<I", FLAGS))
    cpu.mem_write(0x53bef, struct.pack("<I", 255))
    cpu.mem_write(TABLE, plain[:0x8a3])
    cpu.mem_write(FLAGS, plain[0x30a3:META])
    expected = snapshot(plain)
    expected["turn"] = 255
    results = []
    for number, event in enumerate(events):
        if (event["before"] != expected or event["binding"] != "stage.026.action.065" or
                event["leaves"] or event["draws"] or event["appended"]):
            raise AssertionError("wrong trigger or effects")
        cpu.mem_write(STACK, struct.pack("<II", STOP, 0))
        cpu.reg_write(UC_X86_REG_ESP, STACK)
        cpu.emu_start(start, STOP, count=80)
        expected["events"] = list(cpu.mem_read(FLAGS, META-0x30a3))
        expected["schedule"] = list(cpu.mem_read(TABLE+3, 48)[::3])
        if (cpu.reg_read(UC_X86_REG_EIP) != STOP or event["after"] != expected or
                expected["events"][16] != 1 or expected["schedule"][0] != 255 or
                (event["before"] == expected) != bool(number)):
            raise AssertionError("action 65 differs")
        results.append(dict(repeat=bool(number), schedule=expected["schedule"], events=expected["events"]))
    return dict(sha256=digest, manifest=record["manifest_sha256"], actor=0, source_turn=3, turn=255,
                address=hex(start), dispatch_slot=1, next_code=255, results=results)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("image", "probe", "references"):
        parser.add_argument("--"+name, type=Path, required=True)
    args = parser.parse_args()
    original = ROOT/"original_game"
    image, fixups = checked_image(original/"FD2.EXE", args.image)
    probe = args.probe.resolve(strict=True)
    case = callback65(image, args.references/"opcode62-63-chapter27", probe)
    result = schedule(image, (original/"FDFIELD.DAT").read_bytes(), probe)
    print(json.dumps(dict(image=sha(args.image), probe=sha(probe), fixups=fixups, action65=case, **result,
                          scope="Dispatch queries and two isolated action 65 calls only. No callback 255 or full turn.")))


if __name__ == "__main__":
    main()
