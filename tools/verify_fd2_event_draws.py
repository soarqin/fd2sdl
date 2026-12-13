"""按实测调用点复算 FD2 的出手顺序、回复和伤害。仅处理已取证的普通单击。"""
import struct
import subprocess
from collections import Counter

from fd2_original_cpu import machine
from run_original_comparison import archive_entry
from verify_fd2_event_hp import hp
from verify_fd2_strikes import PAIR, RNG, ROW, STACK, STATE, terrain


def advance(state):
    value = (state + 0x9014) & 0xffff
    return ((value << 3) | (value >> 13)) & 0xffff


def checked_draws(initial, observations):
    """每条输入都是 (调用点、调用前状态、返回值)，不跳过视觉调用。"""
    if not 0 <= initial <= 0xffff or not observations:
        raise ValueError("missing initial state or draws")
    state = initial
    counts = Counter()
    for index, (site, before, after) in enumerate(observations):
        if not site or before != state or after != advance(before):
            raise ValueError(f"broken RNG chain at draw {index}")
        counts[site] += 1
        state = after
    return dict(initial=initial, final=state, draws=len(observations), sites=dict(counts))


def align_draws(left, right):
    """只允许有记录的眨眼重取。首差和两条完整序列由调用方保留。"""
    extra = {"choice_blink", "dialog_blink"}
    def split(rows):
        fixed, blinks = [], []
        for index, (site, before, after) in enumerate(rows):
            if site in extra:
                if not fixed or fixed[-1] != site.removesuffix("_blink"):
                    raise ValueError(f"orphan blink at draw {index}")
                blinks.append(dict(index=index, after_event=len(fixed), site=site,
                                   before=before, after=after))
            else:
                fixed.append(site)
        return fixed, blinks

    a, a_blinks = split(left)
    b, b_blinks = split(right)
    if not a or a != b or left[0][1] != right[0][1]:
        raise ValueError("different entry or non-visual draw order")
    first = next((i for i, (x, y) in enumerate(zip(left, right)) if x != y), None)
    if first is None and len(left) != len(right):
        first = min(len(left), len(right))
    return dict(events=a, original_blinks=a_blinks, sdl_blinks=b_blinks, first_difference=first)


def unit(snapshot, index):
    records = bytes.fromhex(snapshot["records_hex"])
    if not 0 <= index < snapshot["count"] <= 96 or len(records) != snapshot["count"] * 80:
        raise ValueError("bad unit index or record size")
    return records[80*index:80*(index+1)]


def action(image, probe, original, stage, snapshot, seed):
    """在实窗断点的输入记录上执行原指令，再核生产函数。仅替代栈检查和地图查询。"""
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EAX, UC_X86_REG_EIP, UC_X86_REG_ESP

    entry = int(snapshot["va"], 16)
    a, b = snapshot["args"][:2]
    if entry == 0x2f7b6:  # sub_2F7B6 在摘要中返回伤害，由调用者扣血。
        if a == b:
            raise ValueError("self attack")
        attacker, target = unit(snapshot, a), unit(snapshot, b)
        field = archive_entry((original/"FDFIELD.DAT").read_bytes(), 3*stage)
        shapes = archive_entry((original/"FDSHAP.DAT").read_bytes(), 2*snapshot["resource"]+1)
        coords = {tuple(t[:2]): terrain(field, shapes, t) for t in (attacker, target)}
        if len(coords) != 2:
            raise ValueError("ambiguous map query")
        tiles = bytes(coords[tuple(t[:2])] for t in (attacker, target))
        args, data, row = ["--battle-summary"], attacker+target+tiles, ROW
        stack = struct.pack("<4I", 0x81000, a, b, 0x88000)
    elif entry == 0x1c916:  # field_hp_heal_apply，恢复量由物品记录传入。
        target = unit(snapshot, a)
        if (stage, a, b) != (8, 11, 120) or hp(target) != 1:
            raise ValueError("unexpected healing target or power")
        args, data, row = ["--item-heal"], target+struct.pack("<H", b), struct.Struct("<5I")
        coords = {}
        stack = struct.pack("<3I", 0x81000, a, b)
    else:
        raise ValueError("unmeasured calculation entry")

    result = subprocess.check_output([str(probe), *args], input=data, timeout=30)
    if len(result) != row.size * 65536 or not 0 <= seed <= 65535:
        raise ValueError("incomplete probe or invalid seed")
    expected = row.unpack_from(result, seed*row.size)
    cpu = machine(image)
    cpu.mem_write(0x53a45, struct.pack("<I", PAIR))
    cpu.mem_write(PAIR, bytes.fromhex(snapshot["records_hex"]))
    cpu.mem_write(STATE, struct.pack("<H", seed))
    cpu.mem_write(STACK, stack)
    cpu.mem_write(0x53ec8, struct.pack("<I", 777 if entry == 0x2f7b6 else 0))
    cpu.reg_write(UC_X86_REG_ESP, STACK)
    draws = []

    def observe(c, address, size, userdata):
        sp = c.reg_read(UC_X86_REG_ESP)
        ret, x, y, ptr = struct.unpack("<4I", c.mem_read(sp, 16))
        if address == RNG:
            draws.append([hex(ret), int.from_bytes(c.mem_read(STATE, 2), "little")])
            return
        if address == 0x12e38:
            c.mem_write(ptr+5, bytes((coords[x, y],)))
        c.reg_write(UC_X86_REG_ESP, sp+(8 if address == 0x3702f else 4))
        c.reg_write(UC_X86_REG_EIP, ret)

    for address in (0x3702f, 0x12e38, RNG):
        cpu.hook_add(UC_HOOK_CODE, observe, begin=address, end=address)
    cpu.emu_start(entry, 0x81000, count=3000)
    if cpu.reg_read(UC_X86_REG_EIP) != 0x81000:
        raise AssertionError("missing return from original calculation")
    final = int.from_bytes(cpu.mem_read(STATE, 2), "little")
    reward = int.from_bytes(cpu.mem_read(0x53ec8, 4), "little")
    if entry == 0x2f7b6:
        miss, critical, status, other, effect, damage = struct.unpack("<6I", cpu.mem_read(0x88000, 24))
        if status or other or effect or damage != cpu.reg_read(UC_X86_REG_EAX):
            raise ValueError("special attack outside this comparison")
        after = max(0, hp(target) - damage)
        actual = (seed, len(draws), final, 1-miss, critical, damage, after,
                  reward, hp(target)-after, int(after == 0))
    else:
        after = hp(bytes(cpu.mem_read(PAIR+80*a, 80)))
        actual = (seed, len(draws), final, after, reward)
    if actual != expected:
        raise AssertionError((hex(entry), a, b, actual, expected))
    return dict(entry=hex(entry), args=[a, b], seed=seed, final=final, draws=draws,
                hp_before=hp(target), hp_after=after, reward=reward)


def replay(image, probe, original, stage, snapshots, observations, *, check_calls=False):
    """只在已知动作范围内复算。另端复算复用原版现场，逐次传递已变更的 HP。"""
    checked_draws(observations[0][1], observations)
    actions = []
    hp_state = {}
    pos = 0
    for snapshot in snapshots:
        while pos < len(observations) and observations[pos][0] in (
                "choice", "choice_blink", "dialog", "dialog_blink", "sequence"):
            pos += 1
        a, b = snapshot["args"][:2]
        heal = snapshot["va"] == "0x1c916"
        expected_site = "heal" if heal else "hit"
        if pos >= len(observations) or observations[pos][0] != expected_site:
            raise ValueError(f"missing {expected_site} at {pos}")
        target = a if heal else b
        if heal:
            # 动作 30 把退场者换成入队者，沿用槽号但不继承旧 HP。
            hp_state.pop(target, None)
        records = bytearray.fromhex(snapshot["records_hex"])
        for index, value in hp_state.items():
            if check_calls and hp(unit(snapshot, index)) != value:
                raise ValueError("HP did not carry to the next observed action")
            struct.pack_into("<H", records, index*80+64, value)
        seed = observations[pos][1]
        if check_calls and snapshot["rng"] != seed:
            raise ValueError("action did not start at the observed state")
        result = action(image, probe, original, stage, dict(snapshot, records_hex=records.hex()), seed)
        calls = result["draws"]
        expected = ["heal"] if heal else ["hit", "critical", "spread"][:len(calls)]
        for site, (_, before) in zip(expected, calls, strict=True):
            if pos >= len(observations) or observations[pos][:2] != (site, before):
                raise ValueError(f"unexpected original draw at {pos}")
            pos += 1
        if result["final"] != observations[pos-1][2]:
            raise ValueError("different state after action")
        hp_state[target] = result["hp_after"]
        actions.append(result)
    if any(site not in ("choice", "choice_blink") for site, *_ in observations[pos:]):
        raise ValueError("unconsumed draw after last action")
    return actions, hp_state


def growth(image, before, draws):
    """复算 0x1e451..0x1e4cf 的五项成长，每次提示只重放实际记录的等待抽取。"""
    from unicorn import UC_HOOK_CODE
    from unicorn.x86_const import UC_X86_REG_EBP, UC_X86_REG_EIP, UC_X86_REG_ESI, UC_X86_REG_ESP
    from verify_fd2_growth import GROWTH_FIELDS, GROWTH_VA, START, STOP, UNIT

    if len(before) != 80 or not draws or image[0x1e548:0x1e54a] != b"\x74\x0e":
        raise ValueError("expected an unpatched growth block and an 80-byte unit")
    checked_draws(draws[0][1], draws)
    cpu = machine(image)
    messages = []
    pos = 0

    def read(addr, size=4):
        return int.from_bytes(cpu.mem_read(addr, size), "little")

    def observe(c, address, size, userdata):
        nonlocal pos
        sp = c.reg_read(UC_X86_REG_ESP)
        ret = read(sp)
        if address == RNG:
            if (ret != 0x1e54f or pos >= len(draws) or
                    draws[pos][:2] != ("growth", read(STATE, 2))):
                raise ValueError("unaccounted growth draw")
            pos += 1
            return
        if address == 0x15f84:
            messages.append([read(sp+8), read(0x53ae1)])
            if pos >= len(draws) or draws[pos][:2] != ("dialog", read(STATE, 2)):
                raise ValueError("missing growth message wait")
            c.mem_write(STATE, struct.pack("<H", draws[pos][2]))
            pos += 1
            while pos < len(draws) and draws[pos][0] == "dialog_blink":
                c.mem_write(STATE, struct.pack("<H", draws[pos][2]))
                pos += 1
        c.reg_write(UC_X86_REG_ESP, sp+(8 if address == 0x3702f else 4))
        c.reg_write(UC_X86_REG_EIP, ret)

    for addr in (RNG, 0x3702f, 0x16e24, 0x4e381, 0x15f84):
        cpu.hook_add(UC_HOOK_CODE, observe, begin=addr, end=addr)
    cpu.mem_write(UNIT, bytes(before))
    cpu.mem_write(STATE, struct.pack("<H", draws[0][1]))
    cpu.mem_write(STACK+8, struct.pack("<I", GROWTH_VA+before[7]*11))
    cpu.reg_write(UC_X86_REG_ESP, STACK)
    cpu.reg_write(UC_X86_REG_ESI, UNIT)
    cpu.reg_write(UC_X86_REG_EBP, 2)
    cpu.emu_start(START, STOP, count=1000)
    if (cpu.reg_read(UC_X86_REG_EIP) != STOP or cpu.reg_read(UC_X86_REG_ESP) != STACK or
            pos != len(draws) or read(STATE, 2) != draws[-1][2]):
        raise AssertionError("growth boundary or final state differs")
    values = {offset: read(UNIT+offset, 2) for offset, _ in GROWTH_FIELDS}
    return values, messages
