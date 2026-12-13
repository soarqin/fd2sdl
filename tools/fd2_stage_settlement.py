"""从原版活动档派生结算分支。记录回合、胜利条件、物品、退场与光标改动。"""
import argparse
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
from typing import NamedTuple

from audit_fd2_checkpoints import recording
from fd2_opening_evidence import ORIGINAL, TEMPLATE_UNWRITTEN, sha
from fd2_opening_oracle import build_pages, portrait_identities
from fd2_save_checks import decode_save
from fd2_settlement_evidence import differences, resume_cursor
from fd2_transition_oracle import ENTRY_SPECS, ROSTER_SIZE, SLOT_BASE, entry_spec, write_manual_slot
from fd2_village_evidence import VillageVictory
from fd2_wait_evidence import range_tiles
from original_reference import REFERENCE, load_json
from run_original_comparison import archive_entry, compare, title_templates
from run_original_end_turn import META, STRIDE, UNITS, RoundOracle, round_assets


class Route(NamedTuple):
    stage: int
    turn: int
    units: int
    probe: tuple
    fragment: int
    pages: int
    recruit: int | None
    saved: bool = False
    following: tuple = ()
    additional: tuple = ()
    arrival_group: int | None = None
    casualty: bool = False
    without_member12: bool = False
    without_member24: bool = False
    terminal: bool = False

    def needs_arrival(self, defeat_slot):
        # 第 18 关的失败分支也需要先加入保护对象。第 25 关仅在有成员 31 时引入动作 61。
        return (self.stage == 18 or (defeat_slot is None and self.stage in LATE_ARRIVALS and
                                     (self.stage != 25 or self.fragment == 6)))


# 原版结算脚本 22f37。第 2 关由 raw6 的退场位决定对白和是否追加角色 2。
ROUTES = {
    "opcode9-hidden": Route(2, 2, 15, (6, 22), 6, 6, None, saved=True),
    "opcode9-visible": Route(2, 2, 15, (6, 22), 7, 12, 2, saved=True),
    "opcode11-chapter4": Route(3, 4, 24, (9, 10), 4, 4, None),
    "opcode17-chapter5": Route(4, 8, 52, (15, 19), 9, 28, 10),
    # 指挥官掉落 23 必须已结算。早期追加隐藏的 raw33，晚期增援本来就占用了该槽。
    "opcode23-early-chapter6": Route(5, 7, 34, (13, 22), 6, 23, 13, saved=True, arrival_group=3),
    "opcode23-late-chapter6": Route(5, 16, 46, (13, 22), 6, 23, 13, saved=True, arrival_group=3),
    "opcode25-gate-closed-chapter7": Route(6, 10, 34, (7, 13), 5, 4, None),
    "opcode26-25-linked-chapter7": Route(6, 11, 44, (10, 13), 4, 9, 12, saved=True),
    "opcode26-25-linked-chapter7-casualty": Route(6, 11, 44, (10, 13), 5, 4, None,
                                                 saved=True, casualty=True),
    "opcode29-chapter8": Route(7, 9, 41, (14, 38), 3, 10, 5, saved=True, following=(4,)),
    "opcode30-31-linked-chapter9": Route(8, 5, 47, (8, 33), 4, 7, None, saved=True, arrival_group=4),
    "opcode32-chapter10": Route(9, 5, 53, (18, 40), 4, 48, 11, following=(5,), additional=(6,)),
    "stage10-entry": Route(10, 1, 39, (17, 10), 3, 14, 14),
    "opcode37-chapter12": Route(11, 7, 45, (14, 44), 3, 14, 17, saved=True, following=(4,)),
    "opcode7-chapter13": Route(12, 10, 72, (4, 15), 9, 19, 3, saved=True),
    "stage13-entry": Route(13, 1, 67, (31, 33), 2, 24, None, following=(3,), arrival_group=1),
    "stage13-entry-absent": Route(13, 1, 67, (31, 33), 2, 24, None, following=(3,),
                                  arrival_group=1, without_member12=True),
    "stage14-entry": Route(14, 1, 74, (37, 45), 12, 20, 15),
    "stage14-entry-absent": Route(14, 1, 74, (37, 45), 13, 19, 15, without_member12=True),
    "stage15-recruit": Route(15, 1, 76, (11, 7), 4, 22, 18),
    "stage15-losses": Route(15, 1, 76, (11, 7), 2, 10, None, following=(3,)),
    "stage16-present": Route(16, 1, 52, (23, 35), 5, 37, 16, following=(6, 8), arrival_group=3),
    "stage16-absent": Route(16, 1, 53, (23, 35), 7, 35, 16, following=(6, 8), arrival_group=3),
    "stage17-entry": Route(17, 1, 53, (7, 8), 7, 32, 21, following=(8, 9, 10), additional=(7,)),
    "stage18-entry": Route(18, 1, 64, (11, 36), 3, 14, None),
    "stage19-early": Route(19, 1, 83, (29, 35), 11, 42, 25, following=(12, 14, 15, 16, 13),
                           additional=(28,), arrival_group=1),
    "stage19-late": Route(19, 1, 83, (29, 35), 11, 23, 25, following=(12, 13)),
    "stage20-five": Route(20, 1, 75, (36, 17), 5, 24, 24, following=(6,), additional=(23,)),
    "stage20-six": Route(20, 1, 75, (36, 17), 5, 42, 24, following=(7, 8, 9, 10), additional=(23,)),
    "stage21-five": Route(21, 1, 66, (22, 30), 4, 15, None, following=(5, 6)),
    "stage21-six": Route(21, 1, 66, (22, 30), 4, 15, None, following=(5, 6)),
    "stage22-five": Route(22, 1, 42, (19, 34), 9, 48, None, following=(10, 11, 14, 15, 16, 17)),
    "stage22-six": Route(22, 1, 42, (19, 34), 8, 53, 22, following=(10, 11, 14, 15, 16, 17)),
    "stage23-five": Route(23, 1, 20, (20, 18), 2, 13, None, following=(3,)),
    "stage23-six": Route(23, 1, 20, (20, 18), 2, 13, None, following=(3,)),
    "stage24-five": Route(24, 1, 62, (7, 42), 6, 27, 26, following=(7,), additional=(29,), arrival_group=2),
    "stage24-six": Route(24, 1, 62, (7, 42), 6, 27, 26, following=(7,), additional=(29,), arrival_group=2),
    "stage25-five": Route(25, 1, 57, (14, 43), 5, 23, None, following=(7, 8, 10, 11)),
    "stage25-six": Route(25, 1, 57, (14, 43), 6, 47, None, following=(7, 9, 10, 11)),
    "stage26-five": Route(26, 1, 63, (14, 53), 8, 24, None, following=(13, 14, 15, 16), terminal=True),
    "stage26-six": Route(26, 1, 63, (14, 53), 8, 36, None, following=(9, 10, 11, 12)),
    "stage27-six": Route(27, 1, 34, (32, 23), 7, 6, None),
    "stage28-six": Route(28, 1, 76, (14, 59), 10, 42, None, following=(11, 12, 13, 14, 15), arrival_group=9),
    "stage29-six": Route(29, 1, 27, (22, 22), 9, 57, None, following=(10,), terminal=True),
}

# 只接受指定上游的原版输出。第 13 关旧事件档有 31 人，不能作为本次招募分支的输入。
UPSTREAM = {"stage10-entry": ("opcode32-chapter10", 13),
            "stage13-entry": ("opcode7-chapter13", 16), "stage13-entry-absent": ("opcode7-chapter13", 16),
            "stage14-entry": ("stage13-entry", 16), "stage14-entry-absent": ("stage13-entry-absent", 15),
            "stage15-recruit": ("stage14-entry", 17), "stage15-losses": ("stage14-entry", 17),
            "stage16-present": ("stage15-recruit", 18), "stage16-absent": ("stage15-losses", 17),
            "stage17-entry": ("stage16-present", 19), "stage18-entry": ("stage17-entry", 21),
            "stage19-early": ("stage18-entry", 22), "stage19-late": ("stage18-entry", 22),
            "stage20-five": ("stage19-late", 23), "stage20-six": ("stage19-early", 24)}
for suffix in ("five", "six"):
    key = f"stage20-{suffix}"
    ROUTES[key+"-unique"] = ROUTES[key]._replace(without_member24=True)
    UPSTREAM[key+"-unique"] = UPSTREAM[key]
for stage, counts in ((21, (24, 25)), (22, (25, 26)), (23, (25, 27)), (24, (25, 27)), (25, (27, 29))):
    for suffix, count in zip(("five", "six"), counts):
        parent = f"stage{stage-1}-{suffix}" + ("-unique" if stage == 21 else "")
        UPSTREAM[f"stage{stage}-{suffix}"] = (parent, count)
UPSTREAM["stage26-five"] = ("stage25-five", 27)
for stage in (26, 27, 28, 29):
    UPSTREAM[f"stage{stage}-six"] = (f"stage{stage-1}-six", 30)
DEFEAT_SLOTS = {9: (50, 51), 11: (14,), 12: (15, 59, "15+59"), 14: (64,), 15: (65,),
                16: (52,), 17: (16, 17), 18: (64,), 19: (52, 53), 20: (16, 17),
                21: (1,), 22: (1, 16, 17), 24: (16,), 25: (1, 2), 26: (1,), 27: (1,), 28: (1,), 29: (1,)}
DEFEAT_PAGES = {(12, 15): [10], (12, 59): [2, 2], (12, "15+59"): [10, 2, 2],
                (16, 52): [2], (19, 53): [10], (28, 1): [9], (29, 1): [7]}

# stage.result.000 共用的主角退场。只接受已核过的输入，Z 应聚焦槽 1。
# 每行记录槽 1 的角色、文本编号、世界坐标、镜头左上角和选中后的范围观测格。
LEADER_DEFEATS = {
    ROUTES["opcode9-hidden"]: (9, 9, (9, 22), (3, 18), (10, 22)),
    ROUTES["opcode11-chapter4"]: (9, 9, (8, 9), (2, 5), (8, 10)),
    ROUTES["opcode17-chapter5"]: (9, 9, (32, 10), (26, 6), (33, 10)),
    ROUTES["opcode23-early-chapter6"]: (9, 9, (7, 23), (1, 18), (8, 23)),
    ROUTES["opcode25-gate-closed-chapter7"]: (9, 9, (15, 30), (9, 25), (16, 30)),
    ROUTES["opcode29-chapter8"]: (9, 9, (13, 38), (7, 34), (14, 38)),
    ROUTES["opcode30-31-linked-chapter9"]: (9, 9, (11, 33), (5, 28), (12, 33)),
    ROUTES["stage10-entry"]: (9, 9, (6, 12), (0, 8), (7, 12)),
    ROUTES["stage13-entry"]: (52, 9, (34, 32), (27, 28), (35, 32)),
    ROUTES["stage23-five"]: (24, 24, (21, 19), (15, 15), (22, 19)),
}
DEFEAT_SLOTS.update({route.stage: (0,) for route in LEADER_DEFEATS})


# 槽 3 和后到的槽 16 都用编号 24，同步名册时后者会覆盖前者。两者都不放材料。
MATERIAL_HOLDERS = (0, 1, 2, 4, 5, 6)


def quest_items(records, count):
    return [(raw, records[i+1]) for raw in range(count)
            for i in range(raw*STRIDE+10, raw*STRIDE+26, 2)
            if not records[i] & 128 and (records[i+1] == 100 or 209 <= records[i+1] <= 214)]


def check_late_items(records, count, six):
    """按文本编号检查持有人，允许选人及强制前移改变槽号。"""
    items = sorted((records[raw*STRIDE+8], item) for raw, item in quest_items(records, count))
    expected = [(0, 100)] if six else [(0, 209), (4, 212), (9, 211), (21, 210), (30, 213)]
    if items != expected:
        raise ValueError("wrong material branch or recipient")


def stage20_materials(state, count):
    """保留原装备。先清除来源已有的 100，分别在活动表和名册放入同样的材料。"""
    size = state[META+9]
    if (state[META:META+3] != bytes((1, 75, 20)) or (count, size) not in ((5, 23), (6, 24)) or
            quest_items(state[UNITS:], 75) != [(0, 100)] or quest_items(state[0x8a3:], size) != [(0, 100)]):
        raise ValueError("unexpected party or existing quest items")
    ids = state[UNITS+8:UNITS+75*STRIDE:STRIDE]
    if (ids[:16] != state[0x8a3+8:0x8a3+16*STRIDE:STRIDE] or ids[3] != ids[16] or
            ids[16:18] != bytes((24, 23)) or any(ids.count(ids[i]) != 1 for i in MATERIAL_HOLDERS)):
        raise ValueError("ambiguous item recipient")
    changes = []
    for n, raw in enumerate(MATERIAL_HOLDERS[:count]):
        start = raw*STRIDE+10
        bag = state[UNITS+start:UNITS+start+16]
        if (bag != state[0x8a3+start:0x8a3+start+16] or
                not raw and bag[:2] != bytes((0, 100))):
            raise ValueError("different inventory or missing initial item 100")
        pos = next((i for i in range(0, 16, 2) if bag[i] & 128), None) if raw else 0
        if pos is None:
            raise ValueError("no free item slot")
        changes.append((start+pos, 209+n))
    for offset, item in changes:
        for area in (0x8a3, UNITS):
            state[area+offset:area+offset+2] = bytes((0, item))


def omit_member24(state):
    """原第 13 关事件档提前带入了 24。仅从胜利副本去掉旧记录，保留槽 16 的剧情入队。"""
    size = state[META+9]
    ids = state[0x8a3+8:0x8a3+size*STRIDE:STRIDE]
    if (tuple(state[META:META+3]) != (1, 75, 20) or size not in (23, 24) or
            ids.count(24) != 1 or ids[3] != 24 or state[UNITS+16*STRIDE+8] != 24 or
            ids[:16] != state[UNITS+8:UNITS+16*STRIDE:STRIDE]):
        raise ValueError("unexpected stage 20 duplicate")
    for base, count in ((0x8a3, size), (UNITS, 16)):
        state[base+3*STRIDE:base+(count-1)*STRIDE] = state[base+4*STRIDE:base+count*STRIDE]
    state[UNITS+15*STRIDE:UNITS+16*STRIDE] = bytes(5)+bytes([1])+bytes(STRIDE-6)
    state[META+9] -= 1


def omit_member12(state):
    """用于关间分支的受控副本。保留原有名册尾部，移除出阵记录后按 1088d 置空末席。"""
    if tuple(state[META:META+3]) != (1, 67, 13) or state[META+9] != 16:
        raise ValueError("expected the complete stage 13 deployment")
    ids = list(state[0x8a3+8:0x8a3+16*STRIDE:STRIDE])
    if ids.count(12) != 1 or ids != list(state[UNITS+8:UNITS+16*STRIDE:STRIDE]):
        raise ValueError("member 12 missing or deployment differs")
    slot = ids.index(12)
    if not slot or state[UNITS+slot*STRIDE+6] != 2:
        raise ValueError("not a deployed companion")
    for base in (0x8a3, UNITS):
        state[base+slot*STRIDE:base+15*STRIDE] = state[base+(slot+1)*STRIDE:base+16*STRIDE]
    state[UNITS+15*STRIDE:UNITS+16*STRIDE] = bytes(5)+bytes([1])+bytes(STRIDE-6)
    state[META+9] = 15


def stage18_arrival(directory):
    """旧动作 46 的实测输出只提供成员 27 的两条记录，不替换本批其他同伴。"""
    if directory is None:
        raise ValueError("stage 18 needs opcode46-chapter19")
    receipt = recording(directory, load_json(REFERENCE))
    path = directory/"turn-007.SAV"
    if (directory.name != "opcode46-chapter19" or receipt["issues"] or receipt["stage"] != 18 or
            not any(r["file"] == path.name and r["sha256"] == sha(path) for r in receipt["saves"])):
        raise ValueError("unverified stage 18 arrival")
    return path, dict(manifest=receipt["manifest_sha256"], save=sha(path))


def add_member27(changed, arrival):
    if (arrival is None or arrival[META:META+3] != bytes((7, 65, 18)) or arrival[META+9] != 22 or
            changed[META+9] != 21 or 27 in changed[0x8a3+8:0x8a3+21*STRIDE:STRIDE]):
        raise ValueError("wrong stage 18 party")
    for base in (UNITS+64*STRIDE, 0x8a3+21*STRIDE):
        if arrival[base+5:base+9] != bytes((0, 2, 27, 27)):
            raise ValueError("wrong member 27 record")
        changed[base:base+STRIDE] = arrival[base:base+STRIDE]
    x, y = changed[UNITS+64*STRIDE:UNITS+64*STRIDE+2]
    from run_original_player import visible_actor_at
    if visible_actor_at(changed, (x, y)) is not None:
        raise ValueError("occupied arrival point")
    changed[META:META+2] = bytes((7, 65))
    changed[META+9] = 22


LATE_ARRIVALS = {21: ("opcode50-chapter22", 5, 66, 73), 24: ("opcode56-chapter25", 7, 62, 70),
                 25: ("opcode61-with-key", 2, 57, 58)}


def late_arrival(directory, stage):
    name, turn, first, end = LATE_ARRIVALS[stage]
    if directory is None or directory.name != name:
        raise ValueError(f"stage {stage} needs {name}")
    receipt = recording(directory, load_json(REFERENCE))
    path = directory/("after.SAV" if stage == 25 else f"turn-{turn:03d}.SAV")
    if (receipt["issues"] or receipt["stage"] != stage or not any(
            r["file"] == path.name and r["sha256"] == sha(path) for r in receipt["saves"])):
        raise ValueError("unverified reinforcement save")
    return decode_save(path), dict(manifest=receipt["manifest_sha256"], save=sha(path), slots=[first, end-1])


def add_late_group(changed, arrival, stage):
    # 胜利脚本 66 和 75 分别使用槽 72、70。只取前置增援，保留两路原有名册和物品。
    _, turn, first, end = LATE_ARRIVALS[stage]
    if (arrival is None or arrival[META:META+3] != bytes((turn, end, stage)) or
            changed[META:META+3] != bytes((1, first, stage)) or
            arrival[0x83:0x83+70*26] != changed[0x83:0x83+70*26]):
        raise ValueError("wrong reinforcement checkpoint")
    occupied = {tuple(changed[i:i+2]) for i in range(UNITS, UNITS+first*STRIDE, STRIDE) if not changed[i+5] & 1}
    for raw in range(first, end):
        start = UNITS+raw*STRIDE
        expected = {21: (0, 2, 20, 20) if raw == 72 else (4, 0, 108, 108),
                    24: (0, 1, 73, 73), 25: (0, 2, 31, 31)}[stage]
        point = tuple(arrival[start:start+2])
        if (arrival[start+5:start+9] != bytes(expected) or point in occupied or
                not any(arrival[start+64:start+66])):
            raise ValueError("wrong reinforcement or occupied position")
        occupied.add(point)
    if stage == 25:
        # 动作 61 的实测档只有 5 人。只取新队员和事件位，不移入旧队伍或钥匙。
        src, dst = 0x8a3+4*STRIDE, 0x8a3+29*STRIDE
        if (changed[META+9] != 29 or arrival[META+9] != 5 or arrival[UNITS+57*STRIDE:UNITS+57*STRIDE+2] != bytes((1, 45)) or
                changed[0x30af] or arrival[0x30af] != 1 or 31 in changed[0x8a3+8:dst:STRIDE] or
                arrival[src+5:src+9] != bytes((0, 2, 31, 31))):
            raise ValueError("wrong member 31 or recruitment state")
        changed[dst:dst+STRIDE] = arrival[src:src+STRIDE]
        changed[META+9] += 1
        changed[0x30af] = 1
    if stage == 21:
        n = changed[META+9]
        start = 0x8a3+21*STRIDE
        slot = 0x8a3+n*STRIDE
        if (n not in (24, 25) or 20 in changed[0x8a3+8:slot:STRIDE] or arrival[META+9] != 22 or
                arrival[start+5:start+9] != bytes((0, 2, 20, 20))):
            raise ValueError("wrong member 20")
        changed[slot:slot+STRIDE] = arrival[start:start+STRIDE]
        changed[META+9] += 1
    span = slice(UNITS+first*STRIDE, UNITS+end*STRIDE)
    changed[span] = arrival[span]
    changed[META:META+2] = bytes((turn, end))


def fixture(source, encrypted, route, defeat_slot=None, *, arrival=None):
    if (len(source) != 0x59cb or len(encrypted) != len(source) or
            sum(source[:-4]) != int.from_bytes(source[-4:], "little") or
            source[META:META+3] != bytes((route.turn, route.units, route.stage)) or
            source[UNITS+5:UNITS+9] != bytes((0, 2, 50 if route.stage >= 12 else 0, 0))):
        raise ValueError("unexpected active source or leader")
    if route.stage == 2:
        ally = UNITS+6*STRIDE
        if source[ally+5:ally+9] != bytes((5 if route.recruit is None else 4, 1, 2, 2)):
            raise ValueError("wrong recruitment branch")
    changed = bytearray(source)
    if route.stage == 18:
        add_member27(changed, arrival)
    if route.stage == 20 and defeat_slot is None:
        stage20_materials(changed, 5 if route.following == (6,) else 6)
        if route.without_member24:
            omit_member24(changed)
    if route.stage in LATE_ARRIVALS and route.needs_arrival(defeat_slot):
        add_late_group(changed, arrival, route.stage)
    if route.stage >= 21:
        six = source[META+9] == UPSTREAM[f"stage{route.stage}-six"][1]
        check_late_items(changed[0x8a3:], changed[META+9], six)
        check_late_items(changed[UNITS:], 16, six)
    if route.stage == 25 and (six != (route.fragment == 6) or source[0x30af] or
                              31 in source[0x8a3+8:0x8a3+source[META+9]*STRIDE:STRIDE]):
        raise ValueError("unexpected stage 25 branch")
    if route.stage >= 26 and (six != (route.stage != 26 or not route.terminal) or
                              changed[UNITS+STRIDE+5:UNITS+STRIDE+9] != bytes((0, 2, 52, 9))):
        raise ValueError("wrong ending branch or protected actor")
    if route.stage == 29 and source[UNITS+20*STRIDE+5:UNITS+20*STRIDE+9] != bytes((0, 0, 126, 126)):
        raise ValueError("missing stage 29 commander")
    if route.stage == 22:
        ids = source[0x8a3+8:0x8a3+source[META+9]*STRIDE:STRIDE]
        if (not {13, 18, 20}.issubset(ids) or 19 in ids or 22 in ids or
                source[UNITS+18*STRIDE+5:UNITS+18*STRIDE+9] != bytes((0, 0, 116, 116)) or
                ((0, 100) in quest_items(source[UNITS:], 16)) != (route.fragment == 8)):
            raise ValueError("unexpected stage 22 gate")
    if route.stage == 19 and defeat_slot is None:
        # 原版先追加 25 再同步名册。第 15 回合仍走有 28 的分支。
        changed[META] = 15 if route.additional else 16
    if route.stage == 17 and source[UNITS+52*STRIDE+5:UNITS+52*STRIDE+9] != bytes((0, 0, 85, 85)):
        raise ValueError("missing stage 17 commander")
    if route.stage == 16:
        present = 18 in source[0x8a3+8:0x8a3+source[META+9]*STRIDE:STRIDE]
        if (present != (route.fragment == 5) or present and defeat_slot is not None or
                not present and source[UNITS+52*STRIDE+5:UNITS+52*STRIDE+9] != bytes((0, 2, 18, 18))):
            raise ValueError("wrong stage 16 ally")
    if route.stage == 15:
        # sub_23A0A 先读 66–73 隐藏数。固定首回合、原始最大 HP，只变动 4／5 人边界。
        if (18 in source[0x8a3+8:0x8a3+source[META+9]*STRIDE:STRIDE] or
                int.from_bytes(source[UNITS+66:UNITS+68], "little") < 320 or
                source[UNITS+65*STRIDE+5:UNITS+65*STRIDE+9] != bytes((0, 1, 18, 18))):
            raise ValueError("wrong stage 15 recruitment input")
        for raw in range(66, 74):
            base = UNITS+raw*STRIDE
            if source[base+5:base+9] != bytes((0, 1, 68, 68)) or not any(source[base+64:base+66]):
                raise ValueError("wrong stage 15 protection group")
            if defeat_slot is None and raw < (70 if route.recruit else 71):
                changed[base+5] |= 1
                changed[base+64:base+66] = bytes(2)
    if route.stage == 13 and route.without_member12:
        omit_member12(changed)
    if route.stage in (13, 14):
        members = changed[0x8a3+8:0x8a3+changed[META+9]*STRIDE:STRIDE]
        if (len(members) != 16-int(route.without_member12) or members.count(12) != int(not route.without_member12)
                or (route.stage == 14 and 15 in members)):
            raise ValueError("wrong member 12 branch or duplicate recruit")
    if route.stage == 5:
        extra = UNITS+33*STRIDE
        if (not source[UNITS+8*STRIDE+5] & 1 or route.units < 34 or
                (source[extra+7], source[extra+5] & 1) != ((76, 1) if route.turn < 15 else (118, 0))):
            raise ValueError("missing stage 5 commander drop or reinforcements")
    if route.stage == 6:
        if source[0x30b4] != int(route.saved):
            raise ValueError("wrong stage 6 event flag")
        if route.saved:
            ally = UNITS+43*STRIDE
            if source[ally+5:ally+9] != bytes((0, 1, 12, 12)) or not any(source[ally+64:ally+66]):
                raise ValueError("missing allied actor 12")
            if route.casualty:
                changed[ally+5] |= 1
                changed[ally+64:ally+66] = bytes(2)
    if defeat_slot == 0:
        if route not in LEADER_DEFEATS:
            raise ValueError("unverified leader defeat")
        actor, identity, position, camera, probe = LEADER_DEFEATS[route]
        ally = UNITS+STRIDE
        if (source[ally:ally+2] != bytes(position) or
                source[ally+5:ally+9] != bytes((0, 2, actor, identity)) or
                not any(source[ally+64:ally+66]) or not any(source[UNITS+64:UNITS+66])):
            raise ValueError("missing leader or next selectable ally")
        changed[UNITS+5] |= 1
        changed[UNITS+64:UNITS+66] = bytes(2)
        changed[META+3:META+5] = bytes(camera)
    elif defeat_slot is not None:
        # 每次只改指定的退场条件，保留全体敌人。第 12 关另验两组判负同时成立。
        if defeat_slot not in DEFEAT_SLOTS.get(route.stage, ()):
            raise ValueError("unverified defeat condition")
        protected = {9: {50: 135, 51: 11}, 11: {14: 17}, 12: {**dict.fromkeys(range(15, 27), 72), 59: 3},
                     14: {64: 15}, 15: {65: 18}, 16: {52: 18}, 17: {16: 21, 17: 7}, 18: {64: 27},
                     19: {52: 25, **dict.fromkeys(range(53, 61), 72)}, 20: {16: 24, 17: 23},
                     21: {1: 24}, 22: {1: 24, 16: 22, 17: 19}, 24: {16: 26}, 25: {1: 29, 2: 9},
                     26: {1: 9}, 27: {1: 9}, 28: {1: 9}, 29: {1: 9}}[route.stage]
        targets = {defeat_slot}
        if route.stage == 19 and defeat_slot == 53:
            targets = set(range(53, 61))
        if route.stage == 12:
            if route.turn <= 5:
                raise ValueError("late check not active")
            targets = set(range(15, 27)) if defeat_slot != 59 else set()
            if defeat_slot != 15:
                targets.add(59)
        # 第 14 关使用第一回合实测档，保护对象仍可行动。其余分支取自较晚回合。
        flags = 0 if route.stage >= 14 else 4
        for raw, identity in protected.items():
            base = UNITS+raw*STRIDE
            side = 2 if route.stage >= 20 or route.stage in (16, 18) or (route.stage == 19 and raw == 52) else 1
            actor = 52 if route.stage >= 25 and identity == 9 else identity
            if (changed[base+5:base+9] != bytes((flags, side, actor, identity)) or
                    not any(changed[base+64:base+66])):
                raise ValueError("missing protected actor")
        for raw in targets:
            start = UNITS+raw*STRIDE
            changed[start+5] |= 1
            changed[start+64:start+66] = bytes(2)
    elif route.stage == 28:
        # 20b72 先判事件位，再判主角与槽 1 退场。保持所有敌人的位置和 HP。
        if any(changed[0x30b5:0x30b8]):
            raise ValueError("stage 28 flags already set")
        changed[0x30b5:0x30b8] = bytes((1, 1, 1))
    else:
        # 208cf、20aaf、20bf5 各只隐藏指定目标，20957 仅消去指定两组。
        targets = {17: (52,), 19: (*range(36, 52), *range(61, 83)), 22: (18,), 29: (20,)}.get(
            route.stage, range(changed[META+1]))
        for i in targets:
            start = UNITS+i*STRIDE
            if not changed[start+6]:
                changed[start+5] |= 1
    x, y = probe if defeat_slot == 0 else route.probe
    cx, cy = changed[META+3:META+5]
    changed[META+5:META+9] = bytes((x, y, x-cx, y-cy))
    changed[-4:] = sum(changed[:-4]).to_bytes(4, "little")
    return bytes(a ^ b ^ c for a, b, c in zip(encrypted, source, changed)), bytes(changed)


def route_source(directory, name):
    route = ROUTES[name]
    if name in UPSTREAM:
        upstream, count = UPSTREAM[name]
        pair = directory/"pair.json"
        result = paired_result(pair)
        if (result["case"] != upstream or result["phase"] != "entry" or
                result["stage"] != route.stage or result["roster"] != count or result["details"]["unresolved"]):
            raise ValueError(f"expected the verified stage {route.stage} handoff")
        info = load_json(pair)
        source = Path(info["original"]["directory"])/result["file"]
        if (Path(info["sdl"]["directory"]).resolve() != directory or sha(source) != result["output"]):
            raise ValueError("unrelated entry or changed original save")
        return source, result["comparison"]
    receipt = recording(directory, load_json(REFERENCE))
    if directory.name != name.removesuffix("-casualty") or receipt["issues"] or receipt["stage"] != route.stage:
        raise ValueError("wrong or incomplete archive")
    source = directory/(f"turn-{route.turn:03d}.SAV" if route.saved else "fixture.sav")
    digest = sha(source)
    if route.saved and not any(r["file"] == source.name and r["sha256"] == digest for r in receipt["saves"]):
        raise ValueError("unverified turn save")
    return source, receipt["manifest_sha256"]


def settlement_pages(route, defeat_slot, assets, ids, mapping, identity):
    # 第 25 关槽 1、2 的退场可以早于成员 31 入队。判负时不能要求胜利对白的说话人在场。
    stage = route.stage
    if defeat_slot is None:
        fragments = [route.fragment, *route.following]
        if route.following or route.additional:
            identity.update(fragments=fragments, additional=list(route.additional))
    else:
        # 20765 判负后仍查槽 59。全灭对白 10 在角色 3 的对白 2 之前。
        expected = DEFEAT_PAGES.get((stage, defeat_slot), [])
        fragments = list(dict.fromkeys(expected))
        identity.update(defeat_slot=defeat_slot, fragment=None, recruit=None)
        if expected:
            identity["defeat_fragments"] = expected
    pages = [page for part in fragments for page in build_pages(
        ORIGINAL, assets, stage_plan=((stage, part+1),), identities_by_stage={stage: ids},
        text_identities_by_stage={stage: mapping}, fragment_indices_by_stage={stage: [part]})]
    order = [page["fragment"] for page in pages]
    if defeat_slot is None:
        if len(pages) != route.pages or list(dict.fromkeys(order)) != fragments:
            raise ValueError("unknown victory dialogue")
    elif order != expected:
        raise ValueError("wrong defeat story order")
    return pages


class StageVictory(VillageVictory):
    def __init__(self, directory, name, defeat_slot=None, reinforcement=None):
        directory = directory.resolve(strict=True)
        route = self.route = ROUTES[name]
        stage = route.stage
        self.source, manifest = route_source(directory, name)
        plain = decode_save(self.source)
        extra = {}
        arrival = None
        if stage == 18:
            path, extra["reinforcement"] = stage18_arrival(reinforcement)
            arrival = decode_save(path)
        elif route.needs_arrival(defeat_slot):
            arrival, extra["reinforcement"] = late_arrival(reinforcement, stage)
        self.encoded, self.before = fixture(plain, self.source.read_bytes(), route, defeat_slot, arrival=arrival)
        self.input_digest = sha256(self.encoded).hexdigest()
        self.identity = dict(case=name, manifest=manifest, source_sha256=sha(self.source),
                             fixture_sha256=self.input_digest, changes=differences(plain, self.before),
                             stage=stage, fragment=route.fragment, recruit=route.recruit, **extra)
        self.assets = round_assets(ORIGINAL)
        self.titles = title_templates(ORIGINAL/"FDOTHER.DAT")[3]
        count = self.before[META+1]
        ids = list(self.before[UNITS+7:UNITS+count*STRIDE:STRIDE])
        actors = [self.before[UNITS+STRIDE*i:UNITS+STRIDE*(i+1)] for i in range(count)]
        roster = [self.before[0x8a3+STRIDE*i:0x8a3+STRIDE*(i+1)] for i in range(self.before[META+9])]
        if route.arrival_group is not None and defeat_slot is None:
            actor, = [plain[132+i*26] for i in range(plain[2]) if plain[152+i*26] == route.arrival_group]
            ids.append(actor)
            actors.append(bytes(7)+bytes((actor, actor)))
        mapping = portrait_identities(actors, roster)
        self.pages = settlement_pages(route, defeat_slot, self.assets, ids, mapping, self.identity)
        self.focus = tuple(4+24*i for i in self.before[META+7:META+9])
        from run_original_player import cursor_assets, lower_cursor_frames
        raw_actor = 1 if defeat_slot == 0 else 0
        base = UNITS+raw_actor*STRIDE
        probe = tuple(self.before[META+5:META+7])
        lower, frames = lower_cursor_frames(ORIGINAL, self.before, self.assets, probe)
        self.resume_frames = resume_cursor(enumerate(frames))
        self.menu = RoundOracle(self.assets, self.focus, cursor_frames=self.resume_frames)
        _, cursors = cursor_assets(ORIGINAL/"FDICON.B24", self.before, self.assets, raw_actor=raw_actor)
        self.actor = dict(raw_actor=raw_actor, unit_id=self.before[base+7],
                          templates=[p.crop((0, 0, 24, 24)) for p, offset in cursors if offset == -6])
        field = (ORIGINAL/"FDFIELD.DAT").read_bytes()
        shape = (ORIGINAL/"FDSHAP.DAT").read_bytes()
        index = archive_entry(field, 3*stage+1)[0]
        data = dict(grid=archive_entry(field, 3*stage), tiles=archive_entry(shape, 2*index),
                    attrs=archive_entry(shape, 2*index+1))
        _, ranges = range_tiles(ORIGINAL, self.before, data, self.assets, probe, lower_actor=lower,
                                raw_actor=raw_actor)
        actor = tuple(4+24*(self.before[base+i]-self.before[META+3+i]) for i in (0, 1))
        self.probe = dict(actor_position=actor, position=self.focus, ranges=ranges)
        if defeat_slot is None and route.terminal:
            from fd2_ending_evidence import Ending, ending_pages
            self.ending = Ending(ORIGINAL, self.assets, roster)
            self.pages += ending_pages(ORIGINAL, self.assets, stage, roster)
            self.identity.update(terminal=True, dialogue_pages=len(self.pages), roster=len(roster))
        elif defeat_slot is None:
            self.prepare_town(stage+1)
        else:
            from run_original_result import result_templates
            self.defeat = result_templates(ORIGINAL, self.assets)["defeat"]

    def after_first_page(self):
        if self.identity.get("terminal"):
            from fd2_ending_evidence import ending_steps
            yield from ending_steps(len(self.pages))
        else:
            yield from super().after_first_page()

    def steps(self):
        if "defeat_slot" not in self.identity:
            yield from super().steps()
            return
        yield "title", None
        yield "continue-selected", "UP"
        yield "restored", "ENTER"
        yield from self.actions()
        yield "armed", None
        trigger = self.trigger
        for i, _ in enumerate(self.identity.get("defeat_fragments", ())):
            yield f"story-{i:02d}", trigger
            trigger = "ENTER"
        yield "defeat", trigger
        yield "game-over", None
        yield "return-title", None

    def match(self, name, frame, after=None):
        if self.identity.get("terminal") and name.startswith(("credits-", "logo", "caption-", "terminal")):
            return self.ending.match(name, frame)
        if name in ("defeat", "game-over", "return-title"):
            expected = self.titles[0] if name == "return-title" else self.defeat[int(name == "game-over")]
            return dict(kind=name) if compare(expected, frame)["ok"] else None
        return super().match(name, frame, after)

    def manual_state(self, before, measured):
        # 只用实测名册中的活动队员记录，独立核对入队、次序和整个 slot 之外的字节。
        members = list(before[0x8a3+8:0x8a3+before[META+9]*STRIDE:STRIDE])
        if self.route.recruit is not None:
            members.append(self.route.recruit)
        members.extend(self.route.additional)
        size = len(members)*STRIDE
        roster = measured[SLOT_BASE:SLOT_BASE+ROSTER_SIZE]
        if self.route.stage == 20:
            holders = range(5) if self.route.without_member24 else MATERIAL_HOLDERS[:5]
            expected = ([(raw, 209+n) for n, raw in enumerate(holders)]
                        if self.route.following == (6,) else [(0, 100)])
            if quest_items(roster, len(members)) != expected:
                raise AssertionError("wrong stage 20 consumption or recipient")
        if self.route.stage >= 21:
            check_late_items(roster, len(members), self.identity["case"].endswith("-six"))
        state = dict(stage=self.route.stage+1, count=len(members), roster=roster,
                     resource=int.from_bytes(before[META+10:META+14], "little"),
                     options=bytes(before[META+i] for i in (15, 14, 16, 17)))
        if (list(roster[8:size:STRIDE]) != members or roster[size:] != before[0x8a3+size:UNITS] or
                write_manual_slot(before, state, 0) != measured):
            raise AssertionError("wrong chapter, roster, gold, settings or out-of-slot write")
        return state


def classify_entry(rows, stage, metadata=None, roster_ids=()):
    """按原始偏移分类，保留全部原始差异和严格失败码。"""
    spec = entry_spec(stage, roster_ids)
    slots, templates = spec.capacity
    omitted = set()
    if metadata is not None:
        # 10c50 在第一件装备为 FF 时只写第二槽的空标志，不写 +13 的物品号。
        # 组顺序与 checked_templates 已测的写集对应，不能放宽所有角色的 +13。
        if len(metadata) != 131+26*templates or metadata[:3] != bytes((stage, slots, templates)):
            raise ValueError("wrong entry templates")
        indices = [i for group in spec.groups for i in range(templates)
                   if metadata[152+26*i] == group]
        if len(indices) != spec.npcs:
            raise ValueError("wrong entry template count")
        omitted = {slots+n for n, i in enumerate(indices) if metadata[136+26*i] == 255}
    result = Counter()
    for offset, _, value in rows:
        i = int(offset, 16)
        raw, column = divmod(i-UNITS, STRIDE)
        if 131+26*templates <= i < 0x8a3:
            result["metadata_tail"] += 1
        elif (slots <= raw < slots+spec.npcs and not value and
              (column in TEMPLATE_UNWRITTEN or column == 13 and raw in omitted)):
            result["unwritten"] += 1
        elif 0x59c7 <= i < 0x59cb:
            result["checksum"] += 1
        else:
            result["unresolved"] += 1
    return result


def checked_session(summary, kind):
    path = Path(summary["directory"])/"report.json"
    if sha(path) != summary["report_sha256"]:
        raise ValueError("changed capture report")
    session = load_json(path)
    job, = session["processes"]
    if (session["kind"] != kind or not session["collected"] or not session["original_unchanged"] or
            job["forced_cleanup"] or not job["cleaned"] or job["exit_code"] != 0):
        raise ValueError("unfinished capture or process cleanup")
    return session


def paired_defeat(path, settlements):
    report = load_json(path)
    source, frames = report["source"], report["frames"]
    case, slot = source["case"], source["defeat_slot"]
    parent_case = case
    if case == "stage20-six" and case not in settlements:
        parent_case = "stage20-six-unique"
    if parent_case not in settlements:
        raise ValueError("missing victory from the same source")
    parent = settlements[parent_case]
    if (any(source[key] != parent[key] for key in ("manifest", "stage", "source_sha256")) or
            source["fixture_sha256"] == parent["fixture_sha256"] or
            source["stage"] != ROUTES[case].stage or slot not in DEFEAT_SLOTS.get(source["stage"], ()) or
            (slot == 0 and ROUTES[case] not in LEADER_DEFEATS)):
        raise ValueError("unrelated defeat")
    fragments = DEFEAT_PAGES.get((source["stage"], slot), [])
    if source.get("defeat_fragments", []) != fragments:
        raise ValueError("wrong defeat fragments")
    names = ["title", "continue-selected", "restored", "focused", "selected", "armed",
             *(f"story-{i:02d}" for i in range(len(fragments))), "defeat", "game-over", "return-title"]
    if (not report["same_result"] or report["differences"] or frames["paired"] != len(names) or
            frames["original_only"] or frames["sdl_only"]):
        raise ValueError("incomplete defeat")
    identity = {}
    for kind in ("original", "sdl"):
        side = report[kind]
        session = checked_session(side, kind)
        actual = [p["name"] for p in session["checkpoints"] if "-wgc-retry-" not in p["name"]]
        if (side["result"] != "defeat_return_title" or side["defeat_slot"] != slot or
                side["checkpoints"] != len(names) or actual != names or session["source"] != source or
                not source["fixture_sha256"] == side["save_sha256"] == session["pre_start_save"]
                == session["measured_save_sha256"]):
            raise ValueError("changed defeat save, input or sequence")
        identity[kind] = session["exe_sha256"]
    return dict(case=case, slot=slot, comparison=sha(path), input=source["fixture_sha256"],
                candidate=identity["sdl"], original=identity["original"], pages=fragments,
                frames=len(names), changed_frames=len(frames["different"]))


def paired_terminal(path, report, route):
    from fd2_ending_evidence import ending_steps
    source, frames = report["source"], report["frames"]
    total = route.pages+(7 if route.stage == 26 else 28)
    names = ["title", "continue-selected", "restored", "focused", "selected", "armed", "story-00",
             *(name for name, _ in ending_steps(total))]
    if (not source.get("terminal") or source["dialogue_pages"] != total or source["stage"] != route.stage or
            source["roster"] != UPSTREAM[source["case"]][1] or not report["same_result"] or report["differences"] or
            frames["paired"] != len(names) or frames["original_only"] or frames["sdl_only"]):
        raise ValueError("wrong ending, missing frames or unexpected save")
    identities = {}
    for kind in ("original", "sdl"):
        side = report[kind]
        session = checked_session(side, kind)
        points = [p for p in session["checkpoints"] if "-wgc-retry-" not in p["name"]]
        if (side["result"] != "terminal_wait" or session["source"] != source or
                side["checkpoints"] != len(names) or [p["name"] for p in points] != names or
                side["held"] != points[-1]["time"]-points[-2]["time"] or side["held"] < 0.5 or
                not source["fixture_sha256"] == side["save_sha256"] == session["pre_start_save"]
                == session["measured_save_sha256"]):
            raise ValueError("changed ending input, output or sequence")
        identities[kind] = session["exe_sha256"]
    return dict(case=source["case"], phase="terminal", comparison=sha(path), stage=route.stage,
                candidate=identities["sdl"], original=identities["original"], roster=source["roster"],
                input=source["fixture_sha256"], output=source["fixture_sha256"], pages=total,
                frames=len(names), changed_frames=len(frames["different"]), changed_bytes=0, details=Counter())


def paired_result(path):
    report = load_json(path)
    left, right = report["original"], report["sdl"]
    case = report["source"]["case"]
    route = ROUTES[case]
    if route.terminal:
        return paired_terminal(path, report, route)
    entry = "measurement" in left
    restart = "comparison" in left
    stage = route.stage+1
    filename = f"stage{stage}-entry-measured.SAV" if entry else "measured.SAV" if restart else "hotel.SAV"
    frames = report["frames"]
    if (set(report["differences"]) != {filename} or not report["same_result"] or
            frames["original_only"] or frames["sdl_only"] or
            not frames["paired"] or not left["checkpoints"] == right["checkpoints"] == frames["paired"]):
        raise ValueError("missing counterpart")
    if entry:
        for key in ("stage", "turn", "active_count", "actors", "camera", "first_focus",
                    "measuring_focus", "initialized_actor_bytes_checked", "metadata_prefix_sha256"):
            if left["measurement"][key] != right["measurement"][key]:
                raise ValueError("entry measurement changed: "+key)
    elif restart:
        if (left["comparison"] != right["comparison"] or left["comparison"]["stage"] != stage or
                not left["comparison"]["source_equal_except_declared_cache_and_measuring_focus"] or
                not left["comparison"]["cache_classes_original_10010_verified"]):
            raise ValueError("restart measurement changed")
    elif left["slot"] != right["slot"]:
        raise ValueError("settlement slot changed")
    data = []
    session = []
    for kind, side in (("original", left), ("sdl", right)):
        root = Path(side["directory"])
        if sha(root/filename) != side["save_sha256"]:
            raise ValueError("changed save")
        session.append(checked_session(side, kind))
        data.append(decode_save(root/filename))
    if (session[0]["source"] != session[1]["source"] or session[0]["pre_start_save"] != session[1]["pre_start_save"] or
            not entry and not restart and report["source"] != session[0]["source"]):
        raise ValueError("different inputs")
    rows = differences(*data)
    if rows != report["differences"][filename]:
        raise ValueError("changed save differences")
    details = Counter(unresolved=len(rows))
    if entry:
        prefix = data[0][:131+26*ENTRY_SPECS[stage].capacity[1]]
        if data[1][:len(prefix)] != prefix or sha256(prefix).hexdigest() != left["measurement"]["metadata_prefix_sha256"]:
            raise ValueError("unverified entry metadata")
        details = classify_entry(rows, stage, prefix, data[0][0x8a3+8:0x8a3+STRIDE*data[0][META+9]:STRIDE])
    return dict(case=case, phase="entry" if entry else "restart" if restart else "settle",
                file=filename, comparison=sha(path),
                candidate=session[1]["exe_sha256"], original=session[0]["exe_sha256"],
                input=session[0]["pre_start_save"], output=left["save_sha256"],
                stage=stage, roster=data[0][META+9] if entry or restart else left["slot"]["count"],
                pages=left["entry_pages"] if entry else 0 if restart else route.pages,
                frames=frames["paired"], changed_frames=len(frames["different"]),
                changed_bytes=len(rows), details=details)


def recorded_entry(path, pair, directory):
    """实窗回放更换了 SDL 的配对。上游原版存档、回执和触发条件必须与录制时完全一致。"""
    recorded = directory/path.parent.name/"pair.json"
    archived = load_json(recorded)
    if (not path.parent.name.startswith("entry-") or "measurement" not in pair["original"] or
            archived["original"] != pair["original"] or archived["source"] != pair["source"]):
        raise ValueError("different original entry or fixture in replay")
    return sha(recorded)


def item_chain(rows, paths, recorded_entries=None):
    """从第 20 关兑换后追踪两路持有人，逐段核对原版上游和双方落盘。"""
    index = {(r["case"], r["phase"]): (r, path) for r, path in zip(rows, paths)}
    if len(rows) != len(paths) or len(index) != len(rows):
        raise ValueError("duplicate or missing item records")
    follow = ("settle", "entry", "restart")
    entered_26 = any(name.startswith("stage25-") and phase != "settle" for name, phase in index)
    output = []
    for suffix in ("five", "six"):
        previous = None
        for stage in range(20, 26):
            name = f"stage{stage}-{suffix}" + ("-unique" if stage == 20 else "")
            phases = ("settle",) if stage == 25 and not entered_26 else follow
            origin = upstream = None
            for phase in phases:
                if (name, phase) not in index:
                    raise ValueError(f"missing item record {name} {phase}")
                row, path = index.pop((name, phase))
                pair = load_json(path)
                if sha(path) != row["comparison"]:
                    raise ValueError("changed item record")
                if phase == "settle":
                    origin = pair["source"]
                    if previous and (origin["manifest"] != previous["comparison"] or
                                     origin["source_sha256"] != previous["output"]):
                        raise ValueError("item chain skips an upstream entry")
                elif pair["source"] != origin or row["input"] != upstream["save_sha256"]:
                    raise ValueError("unrelated save in item chain")
                source = {}
                if phase == "entry" and stage < 25:
                    previous = row
                    if recorded_entries is not None:
                        manifest = recorded_entry(path, pair, recorded_entries)
                        source["recorded_entry"] = manifest
                        previous = dict(comparison=manifest, output=row["output"])
                held = {}
                for kind in ("original", "sdl"):
                    if upstream and checked_session(pair[kind], kind)["source"] != upstream:
                        raise ValueError("unrelated receipt in item chain")
                    save = decode_save(Path(pair[kind]["directory"])/row["file"])
                    start = SLOT_BASE if phase == "settle" else 0x8a3
                    groups = [("roster", start, row["roster"])]
                    if phase != "settle":
                        groups.append(("active", UNITS, 16))
                    for group, base, count in groups:
                        records = save[base:base+STRIDE*count]
                        check_late_items(records, count, suffix == "six")
                        items = [(slot, records[slot*STRIDE+8], item) for slot, item in quest_items(records, count)]
                        if held.setdefault(group, items) != items:
                            raise ValueError("different holder slots in item chain")
                upstream = pair["original"]
                output.append(dict(case=name, phase=phase, comparison=row["comparison"], **source, **held))
    if index:
        raise ValueError("unexpected extra item record")
    return output


def selection_delta(left, right, left_template, right_template):
    # 只比较实际不同的像素。模板使用同一 FDOTHER 调色板，0 是透明背景。
    # 两相位索引相同处只要有一像素偏离，就不能归入相位覆盖。
    from PIL import ImageChops
    if (left.mode != "RGB" or right.mode != "RGB" or left_template.mode != "P" or right_template.mode != "P" or
            len({p.size for p in (left, right, left_template, right_template)}) != 1):
        raise ValueError("incompatible selection layers")
    raw = ImageChops.difference(left, right)
    changed = sum(n for n, color in raw.getcolors(raw.width*raw.height) if color != (0, 0, 0))
    outside = sum(1 for pixel, a, b in zip(raw.getdata(), left_template.tobytes(), right_template.tobytes())
                  if pixel != (0, 0, 0) and a == b)
    return changed, outside


def selection_phases(path):
    """从原酒店档重建选人页，用原始 WGC 像素独立核对整格各相位。原始比较不改写。"""
    from fd2_settlement_evidence import checked_image
    from fd2_transition_oracle import resources, selection_templates, selection_match
    pair = load_json(path)
    sides = (pair["original"], pair["sdl"])
    sessions = [checked_session(side, kind) for side, kind in zip(sides, ("original", "sdl"))]
    receipt = sessions[0]["source"]
    hotel = Path(receipt["directory"])/"hotel.SAV"
    if any(s["source"] != receipt or s["pre_start_save"] != sha(hotel) for s in sessions):
        raise ValueError("unexpected hotel input")
    saved = decode_save(hotel)
    state = dict(receipt["slot"], roster=saved[SLOT_BASE:SLOT_BASE+ROSTER_SIZE])
    templates = selection_templates(ORIGINAL, resources(ORIGINAL, state["stage"]), state)
    points = [[p for p in s["checkpoints"] if p["name"].startswith("entry-select-") and
               "-wgc-retry-" not in p["name"]] for s in sessions]
    if any(len(rows) != len(templates) for rows in points):
        raise ValueError("missing deployment selection")
    counts = {d["name"]: d["pixels"] for d in pair["frames"]["different"]}
    result = []
    for index, step in enumerate(templates):
        name = f"entry-select-{index:02d}"
        frames, phases = [], []
        for rows, side in zip(points, sides):
            point = rows[index]
            frame = checked_image(point, Path(side["directory"])/(name+".bmp"))
            found = selection_match(frame, templates, index)
            if point["name"] != name or not found or any(point[k] != v for k, v in found.items()):
                raise ValueError("changed selection or unverified phase")
            frames.append(frame)
            phases.append(found["phase"])
        changed, outside = selection_delta(*frames, *(step["phases"][i] for i in phases))
        if counts.get(name, 0) != changed:
            raise ValueError("changed number of different pixels")
        result.append(dict(name=name, key=step["key"], phases=phases, pixels=changed, outside=outside))
    return result


def candidate_inventory(results, defeats, programs):
    """默认要求同一个候选。修复后按实物哈希分列旧证据，不把旧结果记到新版本。"""
    records = results+defeats
    versions = {r["candidate"] for r in records}
    if len({r["original"] for r in records}) != 1:
        raise ValueError("different original programs")
    if not programs:
        if len(versions) != 1:
            raise ValueError("do not combine different programs")
    elif len(versions) != len(programs) or versions != {sha(path) for path in programs}:
        raise ValueError("unverified candidate inventory")
    for case in {r["case"] for r in results}:
        if len({r["candidate"] for r in results if r["case"] == case}) != 1:
            raise ValueError("candidate changed within a handoff")
    return {version: dict(
        phases=[[r["case"], r["phase"]] for r in results if r["candidate"] == version],
        defeats=[[r["case"], r["slot"]] for r in defeats if r["candidate"] == version])
        for version in sorted(versions)}


def main():
    parser = argparse.ArgumentParser(description="合并结算、入场、重启与两种结局的配对结果。")
    parser.add_argument("pairs", type=Path, nargs="+")
    parser.add_argument("--defeats", type=Path, nargs="+", help="从同一原始关卡档派生的战败配对")
    parser.add_argument("--gates", type=Path, help="引用第 5 关新队员的独立构造对照")
    parser.add_argument("--candidates", type=Path, nargs="+", help="分列不同候选的局部证据，逐一核对程序文件")
    parser.add_argument("--selection-phases", action="store_true", help="复核选人页的动画相位和差异范围")
    parser.add_argument("--item-chain", action="store_true", help="追踪第 20 关兑换至第 25 关结算或第 26 关重启的双方物品")
    parser.add_argument("--recorded-entries", type=Path, help="物品链回放关联的第 20–24 关原录制配对目录")
    args = parser.parse_args()
    if args.recorded_entries and not args.item_chain:
        parser.error("--recorded-entries requires --item-chain")
    result = [paired_result(path) for path in args.pairs]
    if args.item_chain:
        if args.defeats or args.gates or args.candidates or args.selection_phases:
            parser.error("--item-chain needs only the two routes and their save records")
        print(json.dumps(item_chain(result, args.pairs, args.recorded_entries), indent=2))
        return 0
    if args.gates:
        for name, item in load_json(args.gates)["recruit"].items():
            row, = [r for r in result if r["case"] == name and r["phase"] == "settle"]
            if (ROUTES[name].stage != 5 or row["comparison"] != item["comparison"] or
                    item["unwritten"]+item["checksum"] != row["changed_bytes"]):
                raise ValueError("unrelated recruitment comparison")
            row["details"] = Counter(unwritten=item["unwritten"], checksum=item["checksum"])
    defeats = []
    if args.defeats:
        sources = {r["case"]: load_json(p)["source"] for r, p in zip(result, args.pairs)
                   if r["phase"] in ("settle", "terminal")}
        defeats = [paired_defeat(path, sources) for path in args.defeats]
        if len({(item["case"], item["slot"]) for item in defeats}) != len(defeats):
            raise ValueError("duplicate defeat")
    versions = candidate_inventory(result, defeats, args.candidates)
    for name in {r["case"] for r in result}:
        if ROUTES[name].terminal:
            ending, = [r for r in result if r["case"] == name]
            previous, = [r for r in result if r["case"] == UPSTREAM[name][0] and r["phase"] == "entry"]
            source = load_json(args.pairs[result.index(ending)])["source"]
            if source["source_sha256"] != previous["output"] or source["manifest"] != previous["comparison"]:
                raise ValueError("wrong upstream ending save")
            continue
        end, = [r for r in result if r["case"] == name and r["phase"] == "settle"]
        start, = [r for r in result if r["case"] == name and r["phase"] == "entry"]
        restart, = [r for r in result if r["case"] == name and r["phase"] == "restart"]
        if end["output"] != start["input"] or end["roster"] != start["roster"]:
            raise ValueError("wrong hotel handoff")
        if start["output"] != restart["input"] or start["roster"] != restart["roster"]:
            raise ValueError("wrong restart source")
    totals = {key: sum(r[key] for r in result) for key in ("pages", "frames", "changed_frames", "changed_bytes")}
    totals["details"] = sum((r["details"] for r in result), Counter())
    output = dict(results=result, totals=totals)
    if args.candidates:
        output["candidates"] = versions
    if args.selection_phases:
        output["selection"] = {row["case"]: selection_phases(path) for row, path in zip(result, args.pairs)
                               if row["phase"] == "entry" and row["roster"] > ENTRY_SPECS[row["stage"]].capacity[0]}
    if defeats:
        output.update(defeats=defeats, defeat_totals={
            key: sum(r[key] for r in defeats) for key in ("frames", "changed_frames")})
    print(json.dumps(output, indent=2))
    return int(bool(totals["changed_frames"] or totals["changed_bytes"] or
                    any(r["changed_frames"] for r in defeats)))


if __name__ == "__main__":
    raise SystemExit(main())
