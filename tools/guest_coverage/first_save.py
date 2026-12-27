"""首战首次写盘。核对原版构造器写过的字段，另查移植版初始化值和四个空手动槽。"""

from struct import pack

from fd2_save_checks import META, UNITS, STRIDE, SLOT_BASE, SLOT_STRIDE, ROSTER_SIZE, decode_save
from guest_coverage.report import check, digest


def fd2_layout(home, original_save):
    from ida.verify_f1_boundaries import machine
    from original_trace import original
    from run_original_comparison import archive_entry
    from verify_fd2_opening_records import run_template

    field = (home / "FDFIELD.DAT").read_bytes()
    metadata, placement = archive_entry(field, 1), archive_entry(field, 2)
    cpu, put, run, (_, roster, meta, places) = machine(original("fd2", home / "FD2.EXE")[0])
    writes = []
    for slot in range(12):
        results = []
        for fill in (0x5a, 0xa5):
            if slot < 4:
                put(0x53bfb, 0)
                unit = original_save[UNITS + slot * STRIDE + 8]
                trial = run(0x112a5, [unit], target=roster, preload=fill)
            else:
                trial = run_template(cpu, put, run, meta, places, metadata, placement, slot - 4, fill)
            offsets = set(trial["writes"])
            check(all(i in offsets or b == fill for i, b in enumerate(trial["record"])), "untracked FD2 writes")
            results.append(offsets)
        check(results[0] == results[1], "inconsistent FD2 constructor")
        writes.append(results[0])
    return bytes(metadata), writes


def fdps_layout(home):
    from unicorn import UC_HOOK_MEM_WRITE
    from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP
    from verify_fdps_callbacks import ACTORS, STACK, RETURN, put, word
    from guest_coverage.templates import fdps_builders

    # sub_20E90 @0x20e9e 创建主角。沿用模板生成器的固定位置和第 0 组，
    # 在场上 22 个原版模板的目标槽逐字节跟踪 sub_23830 的写入。
    pairs = []
    for fill, (_, metadata, cpu) in zip((0x5a, 0xa5), fdps_builders(home, [0, 0]), strict=True):
        check(metadata[2] == 22, "wrong MAP00 unit count")
        batch = bytearray(metadata)
        for i in range(batch[2]):
            batch[0x83 + 26 * i + 21] = 0
        cpu.mem_write(0x400000, bytes(batch))
        roster, sp = 0x47f000, STACK + 0xff00
        put(cpu, 0x64108, roster)
        put(cpu, 0x64114, 0)
        writes = []
        for pc, base, n, params in ((0x23bc0, roster, 1, (RETURN, 0)),
                                    (0x23830, ACTORS + STRIDE, 22, (RETURN, 0, 0, 1))):
            seen = set()

            def track(c, kind, addr, size, value, userdata):
                seen.update(range(addr - base, addr - base + size))

            cpu.mem_write(base, bytes([fill]) * (n * STRIDE))
            hook = cpu.hook_add(UC_HOOK_MEM_WRITE, track, begin=base, end=base + n * STRIDE - 1)
            cpu.mem_write(sp, pack(f"<{len(params)}I", *params))
            cpu.reg_write(UC_X86_REG_ESP, sp)
            cpu.emu_start(pc, RETURN, count=5000000)
            cpu.hook_del(hook)
            check(cpu.reg_read(UC_X86_REG_EIP) == RETURN and
                  word(cpu, 0x64114 if n == 1 else 0x60150) == (1 if n == 1 else 23), "wrong FDPS constructor")
            check(all(j in seen or b == fill for j, b in enumerate(cpu.mem_read(base, n * STRIDE))),
                  "untracked FDPS writes")
            for slot in range(n):
                writes.append({j for j in range(STRIDE) if slot * STRIDE + j in seen})
            put(cpu, 0x64114, 0)
        pairs.append(writes)
    check(pairs[0] == pairs[1], "inconsistent FDPS constructor")
    return bytes(metadata), pairs[0]


def verify_first_save(game, home, folder, save, record):
    fd2 = game == "fd2"
    party, total = (4, 12) if fd2 else (1, 23)
    original = decode_save(folder / "result.sav")
    actual = decode_save(save)
    meta, writes = fd2_layout(home, original) if fd2 else fdps_layout(home)
    check(len(meta) == (937 if fd2 else 703) and actual[:len(meta)] == original[:len(meta)] == meta,
          "wrong stage 0 metadata")
    check(original[META:META+3] == bytes([1, total, 0]) and original[META+9] == party and
          actual[UNITS + 96 * STRIDE:META + 18] == original[UNITS + 96 * STRIDE:META + 18],
          "wrong first save header or map flags")
    check(bytes.fromhex(record["samples"][-1]["data"]["actors"]) == original[UNITS:UNITS + total * STRIDE],
          "guest save disagrees with live field")
    # 初次分配的未使用部分没有原版输入可继承。仅在这两个无档场景核对移植版的默认值。
    blank = 255 if fd2 else 0
    expected = bytearray([blank]) * (len(actual) - 4)
    expected[:len(meta)] = meta
    expected[2211:UNITS] = bytes(UNITS - 2211)
    expected[UNITS:UNITS + total * STRIDE] = bytes(total * STRIDE)
    expected[UNITS + 96 * STRIDE:META + 18] = original[UNITS + 96 * STRIDE:META + 18]
    sizes = []
    for start, count in ((2211, party), (UNITS, total)):
        checked = 0
        for i in range(count):
            offsets = writes[i]
            omitted = set(range(STRIDE)) - offsets
            check(omitted == (set(range(40, 49)) | ({0, 1, 2, 3, 4, 23, 25, 50, 51, 52, 53, 54, 61}
                              if i < party else set())), "unexpected opening constructor fields")
            if start == UNITS:
                # 出场时另写地图位置、缓存槽和朝向。
                offsets = offsets | set(range(5))
            for j in offsets:
                pos = start + i * STRIDE + j
                expected[pos] = original[pos]
            checked += len(offsets)
        sizes.append(checked)
    for i in range(4):
        marker = SLOT_BASE + i * SLOT_STRIDE + ROSTER_SIZE
        check(original[marker] == 255, "guest manual slot is not empty")
        expected[marker] = 255
    if actual[:-4] != expected:
        at = next(i for i, b in enumerate(expected) if actual[i] != b)
        raise ValueError(f"first save differs at {at:#x}: {actual[at]} != {expected[at]}")
    return dict(map_bytes=len(meta), roster_bytes=sizes[0], actor_bytes=sizes[1],
                save_sha256=digest(save), raw_differences=sum(a != b for a, b in zip(original, actual, strict=True)))
