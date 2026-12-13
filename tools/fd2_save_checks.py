"""独立验证原格式存档的容器和持久队伍数量。"""

def decode_save(path):
    """仅检查已登记的 XOR/checksum 与活动快照；不构造原版状态。"""
    data = bytearray(path.read_bytes())
    if len(data) != 0x59cb:
        raise AssertionError("save size is not 0x59cb")
    state = 0xa5
    for index in range(len(data)):
        state = (state + 0x9014) & 0xffff
        state = ((state << 3) | (state >> 13)) & 0xffff
        data[index] ^= state & 0xff
    if sum(data[:-4]) != int.from_bytes(data[-4:], "little"):
        raise AssertionError("save checksum mismatch")
    return bytes(data)


def check_roster_count(plain):
    """meta[9]是独立持续队伍表数量，不是活动actor数量的副本。"""
    count = plain[0x30cc]
    if count > 32:
        raise AssertionError("persistent roster count exceeds 32")
    return count


def villager_fixture(plain, encrypted, *, survivor=None):
    """第 1 关首回合。只在传入的副本中改村民隐藏位，保留 HP 和所有未解释字段。"""
    if (len(plain) != 0x59cb or len(encrypted) != len(plain) or
            sum(plain[:-4]) != int.from_bytes(plain[-4:], "little") or
            plain[0x30c3:0x30cd] != bytes((1, 21, 1, 9, 13, 19, 14, 10, 1, 5)) or
            plain[0x12a3:0x12a5] != bytes((20, 14)) or plain[0x12a8:0x12ab] != bytes((0, 2, 0)) or
            survivor is not None and survivor not in range(5, 11)):
        raise ValueError("expected stage 1 first-turn entry")
    data = bytearray(plain)
    for raw in range(5, 11):
        at = 0x12a3 + raw*80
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
    if len(plain) != 0x59cb or sum(plain[:-4]) != int.from_bytes(plain[-4:], "little"):
        raise ValueError("terminal fixture requires a valid plaintext save")
    count = plain[0x30c4]
    if plain[0x30c5] != 0 or not 0 < count <= 64:
        raise ValueError("terminal fixture requires a supported stage 0 snapshot")
    if outcome not in ("victory", "defeat"):
        raise ValueError("unknown terminal outcome")
    data = bytearray(plain)
    targets = [index for index in range(count)
               if outcome == "victory" and data[0x12a3 + index * 0x50 + 6] == 0]
    if outcome == "defeat":
        if data[0x12a3 + 6] != 2:
            raise ValueError("terminal fixture leader is not a player actor")
        targets = [0]
    if not targets:
        raise ValueError("terminal fixture has no actors for the requested outcome")
    for index in targets:
        data[0x12a3 + index * 0x50 + 5] |= 1
    data[-4:] = sum(data[:-4]).to_bytes(4, "little")
    state = 0xa5
    for index in range(len(data)):
        state = (state + 0x9014) & 0xffff
        state = ((state << 3) | (state >> 13)) & 0xffff
        data[index] ^= state & 0xff
    return bytes(data)
