"""独立验证原格式存档的容器和持久队伍数量。"""
import hashlib
import struct

SAVE_SIZE = FILE_SIZE = 0x59cb
META = 0x30c3
UNITS = 0x12a3
STRIDE = 0x50
SLOT_BASE, SLOT_STRIDE, ROSTER_SIZE = 0x312b, 0xa28, 0xa00
NO_TOWN = frozenset((22, 23, 24, 27, 28, 29))
TOWN_CITIES = {1: 0, 2: 2, 3: 0, 4: 0, 5: 2, 6: 2, 7: 0, 8: 0, 9: 2, 10: 2,
               11: 1, 12: 1, 13: 1, 14: 1, 15: 1, 16: 1, 17: 1, 18: 2, 19: 1, 20: 1, 21: 1, 25: 0, 26: 0}


def crypt(data):
    """FD2 存档容器对称流加密/解密（0xa5 / +0x9014 / rol3）。"""
    out = bytearray(data)
    state = 0xa5
    for index in range(len(out)):
        state = (state + 0x9014) & 0xffff
        state = ((state << 3) | (state >> 13)) & 0xffff
        out[index] ^= state & 0xff
    return bytes(out)


def decode_save(path):
    """仅检查已登记的 XOR/checksum 与活动快照；不构造原版状态。"""
    raw = path.read_bytes()
    if len(raw) != SAVE_SIZE:
        raise AssertionError("save size is not 0x59cb")
    data = crypt(raw)
    if sum(data[:-4]) != int.from_bytes(data[-4:], "little"):
        raise AssertionError("save checksum mismatch")
    return data


def check_roster_count(plain):
    """meta[9]是独立持续队伍表数量，不是活动actor数量的副本。"""
    count = plain[0x30cc]
    if count > 32:
        raise AssertionError("persistent roster count exceeds 32")
    return count


def measuring_focus(source, steps):
    if not steps:
        return source[META + 5:META + 9]
    sx, sy = steps[-1][1]
    if (sx - 4) % 24 or (sy - 4) % 24:
        raise ValueError("measurement navigation is not aligned to the viewport cells")
    rx, ry = (sx - 4) // 24, (sy - 4) // 24
    return bytes((source[META + 3] + rx, source[META + 4] + ry, rx, ry))


def check_load_measurement(source, measured, steps):
    """历史共用finite-Save门；活动Load须再用check_active_load_measurement。"""
    for data in (source, measured):
        if len(data) != SAVE_SIZE or sum(data[:-4]) != int.from_bytes(data[-4:], "little"):
            raise AssertionError("Load measurement save size/checksum invalid")
    count = source[META + 1]
    roster_count = check_roster_count(source)
    expected = bytearray(source)
    expected[META + 5:META + 9] = measuring_focus(source, steps)
    cache_changes = []
    for index in range(count):
        position = UNITS + index * STRIDE + 2
        expected[position] = measured[position]
        if source[position] != measured[position]:
            cache_changes.append({"actor": index, "source": source[position], "measured": measured[position]})
    mismatches = [position for position in range(len(source) - 4) if expected[position] != measured[position]]
    if mismatches:
        first = ", ".join(f"{position:#x}" for position in mismatches[:12])
        raise AssertionError(f"Load did not restore source A outside the declared cache/navigation fields: {first}")
    return {"turn": measured[META], "stage": measured[META + 2],
            "active_count": count, "roster_count": roster_count,
            "resource_and_options": list(measured[META + 10:META + 18]),
            "source_camera_focus": list(source[META + 3:META + 9]),
            "measurement_camera_focus": list(measured[META + 3:META + 9]),
            "cell_state": list(measured[0x30a3:META]),
            "raw_roster_sha256": hashlib.sha256(measured[0x8a3:UNITS]).hexdigest(),
            "cache_class_changes_excluded": cache_changes,
            "source_equal_except_declared_cache_and_measuring_focus": True}


def active_load_cache_classes(source):
    """原10010清cache后按raw次序调用11019；只读来源+7身份。"""
    if len(source) != SAVE_SIZE or source[META + 1] > 0x1e00 // STRIDE:
        raise AssertionError("active Load source exceeds the 96-record disk area")
    ids, classes = [], []
    for raw in range(source[META + 1]):
        identity = source[UNITS + raw * STRIDE + 7]
        if identity not in ids:
            ids.append(identity)
        classes.append(ids.index(identity))
    return tuple(classes)


def check_active_load_measurement(source, measured, steps):
    """原10010@1035c/1037c/10391：清cache后遍历全部raw，以+7身份重建+2。

    11019按首次ID返回class，hidden也参与。期望仅从来源A和原算法生成，
    不接受measured值作为expected，不把source中旧class强制保留。
    """
    classes = active_load_cache_classes(source)
    report = check_load_measurement(source, measured, steps)
    for raw, expected in enumerate(classes):
        if measured[UNITS + raw * STRIDE + 2] != expected:
            raise AssertionError(f"active Load raw{raw} cache class differs from original10010: expected {expected}")
    report["cache_class_rewrites_verified"] = report.pop("cache_class_changes_excluded")
    report["cache_classes_original_10010_verified"] = True
    return report


def villager_fixture(plain, encrypted, *, survivor=None):
    """第 1 关首回合。只在传入的副本中改村民隐藏位，保留 HP 和所有未解释字段。"""
    if (len(plain) != SAVE_SIZE or len(encrypted) != len(plain) or
            sum(plain[:-4]) != int.from_bytes(plain[-4:], "little") or
            plain[META:META+10] != bytes((1, 21, 1, 9, 13, 19, 14, 10, 1, 5)) or
            plain[UNITS:UNITS+2] != bytes((20, 14)) or plain[UNITS+5:UNITS+8] != bytes((0, 2, 0)) or
            survivor is not None and survivor not in range(5, 11)):
        raise ValueError("expected stage 1 first-turn entry")
    data = bytearray(plain)
    for raw in range(5, 11):
        at = UNITS + raw*STRIDE
        if plain[at+5:at+8] != bytes((0, 1, 133+raw%2)) or not any(plain[at+64:at+66]):
            raise ValueError("expected all six visible villagers")
        if raw != survivor:
            data[at+5] |= 1
    data[-4:] = sum(data[:-4]).to_bytes(4, "little")
    result = bytearray(encrypted)
    changes = []
    for offset, (a, b) in enumerate(zip(plain, data)):
        if a != b:
            result[offset] ^= a ^ b
            changes.append(dict(offset=offset, before=a, after=b))
    return bytes(result), bytes(data), changes


def terminal_save_fixture(plain, outcome):
    """编码受控终态：只改已确认隐藏位和checksum；运行证据须由对应场景另验。"""
    if len(plain) != SAVE_SIZE or sum(plain[:-4]) != int.from_bytes(plain[-4:], "little"):
        raise ValueError("terminal fixture requires a valid plaintext save")
    count = plain[META + 1]
    if plain[META + 2] != 0 or not 0 < count <= 64:
        raise ValueError("terminal fixture requires a supported stage 0 snapshot")
    if outcome not in ("victory", "defeat"):
        raise ValueError("unknown terminal outcome")
    data = bytearray(plain)
    targets = [index for index in range(count)
               if outcome == "victory" and data[UNITS + index * STRIDE + 6] == 0]
    if outcome == "defeat":
        if data[UNITS + 6] != 2:
            raise ValueError("terminal fixture leader is not a player actor")
        targets = [0]
    if not targets:
        raise ValueError("terminal fixture has no actors for the requested outcome")
    for index in targets:
        data[UNITS + index * STRIDE + 5] |= 1
    data[-4:] = sum(data[:-4]).to_bytes(4, "little")
    return crypt(data)


def write_manual_slot(source, state, index):
    """2968d只写整0xa00和meta0..9；slot3的checksum交叠另统一计算。"""
    if (len(source) != FILE_SIZE or
            sum(source[:-4]) != int.from_bytes(source[-4:], "little") or
            not 0 <= index < 4 or state["stage"] not in (*TOWN_CITIES, *NO_TOWN) or
            not 0 < state["count"] <= 32 or len(state["roster"]) != ROSTER_SIZE or
            len(state["options"]) != 4 or not 0 <= state["resource"] <= 0xffffffff):
        raise ValueError("B5手工slot模型参数非法或尚未支持该stage")
    changed = bytearray(source)
    start = SLOT_BASE + SLOT_STRIDE * index
    changed[start:start + ROSTER_SIZE] = state["roster"]
    changed[start + ROSTER_SIZE:start + ROSTER_SIZE + 10] = (
        bytes((state["stage"], state["count"])) +
        struct.pack("<I", state["resource"]) + bytes(state["options"]))
    changed[-4:] = sum(changed[:-4]).to_bytes(4, "little")
    return bytes(changed)
