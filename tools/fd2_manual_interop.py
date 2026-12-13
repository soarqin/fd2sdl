"""四个手工槽的标题与酒店交叉读回。只在第一步组合有配对回执的准备档。"""
from pathlib import Path

from audit_fd2_checkpoints import checked_session, sha
from fd2_save_checks import ROSTER_SIZE, SLOT_BASE, SLOT_STRIDE, decode_save, write_manual_slot
from original_reference import load_json


def read_slot(plain, slot):
    if slot not in range(4):
        raise ValueError("invalid slot")
    start = SLOT_BASE + slot * SLOT_STRIDE
    meta = start + ROSTER_SIZE
    state = dict(stage=plain[meta], count=plain[meta+1], roster=plain[start:meta],
                 resource=int.from_bytes(plain[meta+2:meta+6], "little"), options=plain[meta+6:meta+10])
    if write_manual_slot(plain, state, slot) != plain:
        raise ValueError("manual slot did not round-trip")
    return state


def seed(pairs, kind):
    """首档使用另一端的实测字节。保留首档活动区、槽 1 和每槽未写尾部。"""
    source = "original" if kind == "sdl" else "sdl"
    identities, files = [], []
    if len(pairs) != 3:
        raise ValueError("need three paired hotel saves for stages 4, 5 and 11")
    for path, stage in zip(pairs, (4, 5, 11)):
        pair = load_json(path)
        if not pair["same_result"] or pair["original"]["save_sha256"] != pair["sdl"]["save_sha256"]:
            raise ValueError("need two identical hotel saves")
        for side in ("original", "sdl"):
            r = checked_session(pair[side], side)
            file = Path(pair[side]["directory"]) / "hotel.SAV"
            if (sha(file) != r["measured_save_sha256"] or sha(file) != pair[side]["save_sha256"]
                    or read_slot(decode_save(file), 0)["stage"] != stage):
                raise ValueError("wrong hotel recording")
            if side == source:
                files.append(file)
                identities.append(dict(pair=sha(path), side=side, report=sha(file.parent/"report.json"),
                                       save=sha(file), stage=stage))
    plain = decode_save(files[0])
    result = plain
    for i, path in enumerate(files[1:], 2):
        result = write_manual_slot(result, read_slot(decode_save(path), 0), i)
    if [read_slot(result, i)["stage"] for i in range(4)] != [4, 1, 5, 11]:
        raise ValueError("unexpected source slots")
    encoded = bytes(c ^ a ^ b for c, a, b in zip(files[0].read_bytes(), plain, result, strict=True))
    return encoded, dict(seeds=identities)


def transfer(directory, kind, index):
    """后续每次原样读另一实现的上次输出，拒绝同端或错序的回执。"""
    path = directory / "report.json"
    side = "original" if kind == "sdl" else "sdl"
    report = checked_session(dict(directory=directory, report_sha256=sha(path)), side)
    saved = directory / "hotel.SAV"
    if (index not in (1, 2, 3) or report["slot"] != index-1 or not report["verified"]
            or sha(saved) != report["measured_save_sha256"]):
        raise ValueError("wrong source for next title LOAD")
    decode_save(saved)
    return saved.read_bytes(), dict(previous=sha(path), side=side, save=sha(saved))


def project(plain, index):
    """标题读 i 后写 i+1。酒店读 i+2 后写 i。两个读入点都必须能独立辨认。"""
    if index not in range(4):
        raise ValueError("invalid title index")

    def unique(data, slot, stage):
        rows = [read_slot(data, i) for i in range(4)]
        state = rows[slot]
        if state["stage"] != stage or sum(r["stage"] == stage for r in rows) != 1:
            raise ValueError("ambiguous load")
        return state

    title = unique(plain, index, 4)
    middle = write_manual_slot(plain, title, (index+1) % 4)
    hotel = unique(middle, (index+2) % 4, (5, 11)[index % 2])
    end = write_manual_slot(middle, hotel, index)
    if plain == middle or middle == end:
        raise ValueError("save would not prove changed data")
    return title, middle, hotel, end


def route(index):
    if index not in range(4):
        raise ValueError("invalid title index")

    def picker(name, slot):
        for selected in range(slot+1):
            yield f"{name}-{selected}", "DOWN" if selected else "ENTER", "picker", selected

    def write(name, slot):
        yield from picker(name+"-save", slot)
        yield name+"-notice", "ENTER", "write", slot
        yield name+"-reopened", "ENTER", "picker", slot
        yield name+"-cancel", "ESC", "hotel", (1, 586)

    yield "title", None, "title", 0
    yield "title-load", "DOWN", "title", 1
    yield from picker("title-picker", index)
    yield "town-before", "ENTER", "town", 0
    yield "hotel-greeting", "ENTER", "hotel", (0, 585)
    yield "hotel-save", "RIGHT", "hotel", (1, 585)
    yield from write("title-copy", (index+1) % 4)
    yield "hotel-load", "RIGHT", "hotel", (2, 586)
    yield from picker("hotel-picker", (index+2) % 4)
    yield "hotel-loaded", "ENTER", "load", 478
    yield "hotel-returned", "ENTER", "hotel", (2, 586)
    yield "hotel-save-again", "LEFT", "hotel", (1, 586)
    yield from write("hotel-copy", index)
    yield "town-after", "ESC", "town", 1
