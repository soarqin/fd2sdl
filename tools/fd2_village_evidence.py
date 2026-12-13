"""第 1 关受控胜利。核对原版 22f37、1c220、11506 到第 2 关酒店手工保存。

沿用历史 373e5c0b 的脚本 14–16 与模板来源，在本轮介质上重新验证。
双方共用一个真实第 4 回合档，只在启动副本中隐藏敌人，可另填满玩家空背包。
"""
from hashlib import sha256
import struct

from fd2_item_list_oracle import item_table
from fd2_loot_oracle import inventory_append
from fd2_opening_evidence import ORIGINAL, TEMPLATE_UNWRITTEN, sha
from fd2_opening_oracle import build_pages
from fd2_original_cpu import checked_image
from fd2_reinforcement_evidence import village_resources
from fd2_save_checks import decode_save
from fd2_settlement_evidence import Settlement, differences
from fd2_transition_oracle import ROSTER_SIZE, SLOT_BASE, write_manual_slot
from fd2_wait_evidence import range_tiles
from run_original_comparison import archive_entry
from run_original_end_turn import META, STRIDE, UNITS, RoundOracle
from run_original_item_list import drop_derived
from run_original_load import active_load_cache_classes, focused_actor
from run_original_result import selection_state
from verify_fd2_opening_records import checked_templates
from verify_fd2_reinforcements import verify as verify_turns


def victory_fixture(source, encrypted, fill_bags):
    if (len(source) != 0x59cb or len(encrypted) != len(source) or
            sum(source[:-4]) != int.from_bytes(source[-4:], "little") or
            source[META:META+10] != bytes((4, 27, 1, 9, 8, 19, 14, 10, 6, 5)) or
            source[UNITS:UNITS+2] != bytes((20, 14)) or source[UNITS+5] != 0):
        raise ValueError("expected verified turn 4 in the village")
    changed = bytearray(source)
    survivors, filled = [], []
    for raw in range(27):
        at = UNITS+raw*STRIDE
        side = source[at+6]
        if side != (2 if raw < 5 else 1 if raw < 11 else 0):
            raise ValueError("unexpected active side")
        if side == 0:
            changed[at+5] |= 1
        elif side == 1:
            if bool(source[at+5] & 1) == any(source[at+64:at+66]):
                raise ValueError("inconsistent village casualty")
            if not source[at+5] & 1:
                survivors.append(raw)
        elif fill_bags:
            for slot in range(8):
                offset = at+10+2*slot
                if source[offset] & 128:
                    changed[offset:offset+2] = bytes((0, 192))
                    filled.append([raw, slot])
    if not survivors or fill_bags and (len(survivors) != 6 or not filled):
        raise ValueError("unsupported victory or inventory source")
    changed[-4:] = sum(changed[:-4]).to_bytes(4, "little")
    derived = bytes(a ^ b ^ c for a, b, c in zip(encrypted, source, changed))
    return derived, bytes(changed), dict(survivors=survivors, filled=filled,
                                        changes=differences(source, changed))


def new_member(image):
    # 原版 10c50 的模板 22。图像缓存由读档顺序独立计算。未写的九字节留给实测。
    field = (ORIGINAL/"FDFIELD.DAT").read_bytes()
    metadata, placement = archive_entry(field, 4), archive_entry(field, 5)
    if [i for i in range(40) if metadata[131+26*i+21] == 4] != [22]:
        raise ValueError("unexpected group 4")
    trial, omitted = checked_templates(image, metadata, placement, [22])[0]
    member = bytearray(trial["record"])
    for i in omitted:
        member[i] = 0
    if (omitted != TEMPLATE_UNWRITTEN or member[:2] != bytes((22, 4)) or member[5:9] != bytes((0, 2, 8, 8)) or
            struct.unpack_from("<4I", image, 0x627d8+4*14) != (0x62afe, 0x62b03, 0x62b10, 0x62b29) or
            image[0x62afe:0x62b29] != bytes.fromhex(
                "0102011b00 01800500000100020003000400 0603011b0102011b0201011b0101011b0203011b0103011b02")):
        raise AssertionError("unexpected recruit or movement scripts")
    # 14 向下两格，15 使原五人朝下，16 向左七格、向上六格。
    member[:2] = bytes((15, 0))
    member[3] = 2
    return member


def projection(before, member, items):
    units = [bytearray(before[UNITS+i*STRIDE:UNITS+(i+1)*STRIDE]) for i in range(27)]
    if (any(u[:2] == bytes((22, 4)) and not u[5] & 1 for u in units) or
            [u[7] for u in units[:5]] != [0, 9, 4, 30, 1] or any(u[7] != u[8] for u in units)):
        raise ValueError("unsupported position or text identity")
    fragment = 7 if any(u[5] & 1 for u in units[5:11]) else 6
    recipient = None
    if fragment == 6:
        for raw, actor in enumerate(units[:5]):
            if any(flag & 128 for flag in actor[10:26:2]):
                units[raw] = bytearray(inventory_append(actor, 198))
                recipient = raw
                break
    roster = bytearray(before[0x8a3:UNITS])
    cache = active_load_cache_classes(before)
    for index, actor in enumerate(units[:5]+[member.copy()]):
        actor[2] = cache[index] if index < 5 else max(cache)+1
        if index < 5:
            actor[3] = 0
        actor[5] &= 1
        actor[34:40] = bytes(6)
        if not actor[5]:
            actor[64:66] = actor[66:68]
        actor[68:70] = actor[70:72]
        struct.pack_into("<4H", actor, 72, *drop_derived(actor, items))
        roster[index*STRIDE:(index+1)*STRIDE] = actor
    state = dict(stage=2, count=6, roster=bytes(roster), resource=struct.unpack_from("<I", before, META+10)[0],
                 options=bytes(before[META+i] for i in (15, 14, 16, 17)))
    return state, fragment, recipient


class VillageVictory(Settlement):
    trigger = "ESC"

    def __init__(self, args, previous):
        self.assets, self.titles = previous.assets, previous.titles
        entry = args.entry/"stage1-entry-measured.SAV"
        data = village_resources(ORIGINAL, self.assets, decode_save(entry))
        kind = "sdl" if args.turn_game else "original"
        record, _ = verify_turns(args.turns, kind, args.turn_game, entry, data, self.assets)
        if record["result"] != "saved_turn_4":
            raise ValueError("missing village reinforcements")
        self.source = args.turns.resolve(strict=True)/"turn-004.SAV"
        self.encoded, self.before, fixture = victory_fixture(
            decode_save(self.source), self.source.read_bytes(), args.fill_bags)
        self.input_digest = sha256(self.encoded).hexdigest()
        image, fixups = checked_image(ORIGINAL/"FD2.EXE", args.image)
        self.image = image
        self.expected, fragment, recipient = projection(self.before, new_member(image), item_table(ORIGINAL/"FD2.EXE")[0])
        self.identity = dict(controlled=True, origin=kind, source_sha256=sha(self.source),
                             report_sha256=record["report_sha256"], fixture_sha256=self.input_digest,
                             image_sha256=sha(args.image), fixups=fixups, fragment=fragment,
                             item198_recipient=recipient, **fixture)
        ids = list(self.before[UNITS+7:UNITS+27*STRIDE:STRIDE])+[8]
        self.pages = build_pages(ORIGINAL, self.assets, stage_plan=((1, 17),), identities_by_stage={1: ids},
                                 text_identities_by_stage={1: {i: i for i in ids}},
                                 fragment_indices_by_stage={1: [fragment, 8, 9, 10]})
        if len(self.pages) != 30 or list(dict.fromkeys(p["fragment"] for p in self.pages)) != [fragment, 8, 9, 10]:
            raise ValueError("unknown victory dialogue")
        self.focus = (244, 148)
        self.menu = RoundOracle(self.assets, self.focus)
        self.actor = dict(raw_actor=0, unit_id=0,
                          templates=[p.crop((0, 0, 24, 24)) for p in self.assets["leader_cursors"]])
        _, ranges = range_tiles(ORIGINAL, self.before, data, self.assets, (19, 14))
        self.probe = dict(actor_position=(268, 148), position=self.focus, ranges=ranges)
        self.prepare_town(2)

    def actions(self):
        yield "focused", "Z"
        yield "selected", "ENTER"

    def match(self, name, frame, after=None):
        if name == "focused":
            hit = focused_actor(frame, self.assets, self.actor)
            if hit and tuple(hit["focus_screen"]) == self.probe["actor_position"]:
                return hit
            return None
        if name in ("selected", "armed"):
            return selection_state(frame, self.assets, self.actor, self.probe)
        return super().match(name, frame, after)

    def manual_state(self, before, measured):
        expected = write_manual_slot(before, self.expected, 0)
        # 只允许新建 raw27 中 10c50 未写的字节不同。原始差异仍由配对报告逐字节列出。
        holes = {SLOT_BASE+5*STRIDE+i for i in TEMPLATE_UNWRITTEN}
        unexpected = [(hex(i), a, b) for i, (a, b) in enumerate(zip(expected[:-4], measured[:-4]))
                      if a != b and i not in holes]
        if unexpected or len(measured) != len(expected) or sum(measured[:-4]) != int.from_bytes(measured[-4:], "little"):
            raise AssertionError(f"wrong village reward, roster or unrelated writes: {unexpected[:16]}")
        # 后续 LOAD 必须从该份实测名册开始，原版构造未写的字节也要随旧档保留。
        return dict(self.expected, roster=measured[SLOT_BASE:SLOT_BASE+ROSTER_SIZE])
