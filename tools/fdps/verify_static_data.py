"""用 FDPS.EXE 原始 LE 页核对冷表，可连同安装版地图逐格核对事件绑定。"""
import argparse
import hashlib
from pathlib import Path
from struct import unpack_from
import sys

from check_le import read_model
from index_inputs import iter_resources

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/static_data"))
from table_schema import load_json


def zip_strict(*sequences):
    if len({len(seq) for seq in sequences}) > 1:
        raise ValueError("mismatched sequence lengths")
    return zip(*sequences)


def call_target(raw, pos):
    return pos + 5 + unpack_from("<i", raw, pos + 1)[0] if raw[pos] == 0xe8 else None


def check_call(raw, site, target, label):
    if call_target(raw, site) != target:
        raise ValueError(f"{label} differs at {site:#x}")


def verify_ai_revival(raw, document, clip):
    # sub_10010 / sub_10760：原程序只对特定小像扫描，在每段演出返回后才恢复单位记录。
    flow = next(flow for flow in document["flows"] if flow["id"] == "revival.11")
    nodes = {node["id"]: node for node in flow["nodes"]}
    caster = nodes[flow["entry"]]
    scan = nodes[caster["on"]["yes"]]
    target = nodes[scan["on"]["yes"]]
    if (caster["op"], caster["args"], scan["op"], scan["args"], target["op"], target["args"]) != (
            "caster_icons", [raw[0x10669], raw[0x10679]], "next_absent", [raw[0x107a7], raw[0x107b7]],
            "target_icon", [raw[0x1080c]]):
        raise ValueError("original revival icon tests differ")
    for edge, address in (("yes", 0x1080f), ("no", 0x1081f)):
        landing = nodes[target["on"][edge]]
        args = [unpack_from("<I", raw, address + offset)[0] for offset in (3, 10)] + [raw[0x108d0]]
        if landing["op"] != "nearest_free" or landing["args"] != args:
            raise ValueError("original revival landing differs")
        node = nodes[landing["on"]["next"]]
        for op, args in (("focus_target", []), ("fade_white", [raw[0x1092e], raw[0x10964]]),
                         ("poison_saf", []), ("restore_unit", [])):
            if (node["op"], node["args"]) != (op, args):
                raise ValueError("original revival presentation or commit differs")
            node = nodes[node["on"]["next"]]
        if node is not scan:
            raise ValueError("original revival does not continue the actor scan")
    for site, callee in ((0x1067e,0x10760), (0x107be,0x109b0), (0x107d6,0x10b90), (0x107e0,0x10b90),
                         (0x108bf,0x2ba00), (0x10923,0x2da50), (0x1095b,0x22f40), (0x10981,0x26e00)):
        check_call(raw, site, callee, "original revival call")
    offset = unpack_from("<I", raw, 0x10976)[0]
    asset = raw[0x60000+offset:0x60000+offset+11].split(b"\0", 1)[0].upper()
    if (asset != clip.encode("ascii") or
            raw[0x108b3] != 0x7e or raw[0x1098c:0x10990] != bytes.fromhex("c6 40 05 00") or
            raw[0x10993:0x10997] != bytes.fromhex("66 8b 50 42") or raw[0x1099a:0x1099e] != bytes.fromhex("66 89 50 40")):
        raise ValueError("original revival effect or actor fields differ")


def verify_field_commands(raw, fixups, document):
    # sub_14AB0 / sub_14EA0 的问题、肯定答复和否定答复各有独立的原版调用点。
    sites = {
        "field.1": (0x14BCA, 0x14C02, 0x14D7C),
        "field.3": (0x14DDD, 0x14E11, 0x14E65),
        "system.1": (0x150A2, 0x15328, 0x1535D),
        "system.2": (0x153BA, 0x153EE, 0x1542D),
        "system.3": (0x14FBB, 0x14FEF, 0x1503A),
    }
    flows = {flow["id"]: flow for flow in document["flows"]}

    def check_push(address, value):
        if raw[address] != 0x68 or unpack_from("<I", raw, address + 1)[0] != value:
            raise ValueError(f"field command at LE VA {address:#x}: expected push {value:#x}")

    for key, (question_va, yes_va, no_va) in sites.items():
        flow = flows[key]
        nodes = {node["id"]: node for node in flow["nodes"]}
        question = nodes[flow["entry"]]
        check_push(question_va, question["args"][0])
        for answer, address in (("yes", yes_va), ("no", no_va)):
            reply = nodes[question["on"][answer]]
            if answer == "yes" and key == "system.1":
                reply = nodes[reply["on"]["next"]]
            if answer == "yes" and key == "system.2":
                read = nodes[reply["on"]["next"]]
                message = nodes[read["on"]["error"]]
                check_push(0x23EE9, message["args"][0])
                check_push(0x23EE4, 0xA0000 + 320 * 131 + 138)
            fragment, y, delay = reply["args"]
            check_push(address, fragment)
            check_push(address - 5, 0xA0000 + 320 * y + 138)
            check_push(address + 0x13, delay)
    # sub_184F0 按地形选择提问，满包提问接在拾取提示后。
    flow = flows["chest.0"]
    nodes = {node["id"]: node for node in flow["nodes"]}
    terrain = nodes[flow["entry"]]
    # sub_184F0 先播放 CHESS.WAV，类型 2 等待、收框，再按奖励编号调用 0x601c4 的事件表。
    event = nodes[nodes["open_sound"]["on"]["next"]]
    if (event["op"] != "chest_event" or event["on"] != {"yes": "award", "no": "reward_type"} or
            raw[0x188d8:0x188da] != b"\xff\x92" or fixups.get(0x188da) != (4, 2, 0x1c4) or
            fixups.get(0x601c4 + 7 * 4) != (4, 1, 0x270e0)):
        raise ValueError("original player chest event dispatch differs")
    check_push(0x188b8, event["args"][0])
    check_call(raw, 0x188bd, 0x3d370, "chest event delay")
    check_call(raw, 0x188c5, 0x20820, "chest event panel close")
    for edge, address in (("no", 0x1859D), ("yes", 0x185A6)):
        question = nodes[terrain["on"][edge]]
        if raw[address:address + 3] != bytes.fromhex("c745f8") or \
                unpack_from("<I", raw, address + 3)[0] != question["args"][0]:
            raise ValueError(f"original player chest question differs at {address:#x}")
    for label, address in (("refuse", 0x1890F), ("found", 0x18660), ("replace", 0x186B4),
                           ("replaced", 0x18779), ("abandon", 0x187BA), ("abandon", 0x187FB),
                           ("empty", 0x1885C), ("funds", 0x18884)):
        check_push(address, nodes[label]["args"][0])
    return len(sites) + 1


def verify_field_items(raw, document, hit_alias):
    # sub_262A0 从角色记录读头像或基础角色，在 sub_1FF60 返回后才改写角色和背包。
    flows = {flow["id"]: flow for flow in document["flows"]}

    def call(site, target):
        check_call(raw, site, target, "original field item call")

    def immediate(address):
        if raw[address] != 0x68:
            raise ValueError(f"expected push imm32 at {address:#x}")
        return unpack_from("<I", raw, address + 1)[0]

    def path(nodes, node, expected):
        for op, args, edge in expected:
            if (node["op"], node["args"]) != (op, args):
                raise ValueError(f"original item action differs at {node['id']}: expected {op} {args}")
            if edge:
                node = nodes[node["on"][edge]]

    for kind, address in enumerate((0x2635A, 0x263B7, 0x26414), 1):
        flow = flows[f"damage.{kind}"]
        alias = document["bindings"][f"damage.{kind+6}"]
        if alias != flow["id"] or raw[address-0x1b] != kind or raw[address-0x11] != kind+6:
            raise ValueError("original paired attack effects differ")
        call(address, 0x26E00)
        call(address + 0x14, 0x26230)
        call(address + 0x2e, 0x25CC0)
        offset = unpack_from("<I", raw, address-13)[0]
        asset = raw[0x60000+offset:0x60000+offset+9].upper()
        if asset[:3] != b"EMG" or asset[5:] != b".SAF" or raw[address+0x21:address+0x26] != bytes((0x83,0xf8,kind,0x75,0x10)):
            raise ValueError("original attack SAF or inventory branch differs")
        nodes = {node["id"]: node for node in flow["nodes"]}
        first = nodes[flow["entry"]]
        path(nodes, first, [("attack_saf", [int(asset[3:5])], "next"), ("damage_targets", [], "next"), ("effect_is", [kind], "")])
        branch = nodes[nodes[first["on"]["next"]]["on"]["next"]]
        tail = [("resolve_fallen", [], "next"), ("end", [], "")]
        path(nodes, nodes[branch["on"]["yes"]], [("consume", [], "next"), *tail])
        path(nodes, nodes[branch["on"]["no"]], tail)
    for address, target in ((0x26267, 0x28460), (0x26286, 0x1F510), (0x26290, 0x1F340),
                            (0x26DCD, 0x26180), (0x26DD8, 0x1D6C0), (0x26DEC, 0x1D990),
                            (0x26473, 0x2A140), (0x26488, 0x30A00), (0x264B7, 0x42CF8),
                            (0x264D0, 0x42CF8), (0x264FF, 0x2BEB0), (0x26522, 0x26230),
                            (0x2653C, 0x25CC0), (0x26AAB, 0x28460), (0x26ACA, 0x1F510), (0x26AD4, 0x1F340)):
        call(address, target)
    if (raw[0x264A7:0x264AD] != bytes.fromhex("83 7d d4 19 7c 0a") or
        raw[0x264BE:0x264CD] != raw[0x264D7:0x264E6] or
        raw[0x26506:0x26516] != bytes.fromhex("8b45f0 a3e49c0000 8b45dc a3e09c0000")):
        raise ValueError("original earthquake loop, axes or camera restoration differs")
    if raw[0x2652F:0x26534] != bytes.fromhex("83 f8 04 75 10") or raw[0x26A5E:0x26A63] != bytes.fromhex("83 f8 1e 0f 85"):
        raise ValueError("original earthquake consumption or direct ray branch differs")
    shake = [("earthquake_sound", [], "next"),
             ("shake_map", [raw[0x264AA], unpack_from("<I", raw, 0x264BF)[0], raw[0x264CC]], "next"),
             ("restore_camera", [], "next")]
    hit, consume, fall, end = ("damage_targets", [], "next"), ("consume", [], "next"), ("resolve_fallen", [], "next"), ("end", [], "")
    for identity, steps in (("quake.10", [*shake, end]), ("damage.4", [*shake, hit, consume, fall, end]), ("damage.30", [hit, fall, end])):
        flow = flows[identity]
        nodes = {node["id"]: node for node in flow["nodes"]}
        path(nodes, nodes[flow["entry"]], steps)

    # sub_288F0 单独播放 EARQU.WAV、摇动并恢复镜头，再交给地图 SAF；每个目标先投命中再判职业。
    for address, target in ((0x1a551, 0x288f0), (0x2891c, 0x29100), (0x28a09, 0x2a140), (0x28a1e, 0x30a00),
                            (0x28a4d, 0x42cf8), (0x28a66, 0x42cf8), (0x28a95, 0x2beb0),
                            (0x28ab8, 0x26e00), (0x28e4f, 0x28320), (0x283ee, 0x42cf8),
                            (0x28416, 0x12550), (0x28435, 0x28460)):
        call(address, target)
    sound = 0x60000 + unpack_from("<I", raw, 0x289fe)[0]
    if (raw[sound:sound+10].upper() != b"EARQU.WAV\0" or raw[0x28a54:0x28a63] != raw[0x28a6d:0x28a7c] or
            raw[0x28a9c:0x28aac] != bytes.fromhex("8b45f4 a3e49c0000 8b45f8 a3e09c0000")):
        raise ValueError("original earthquake spell sound, axes or restoration differs")
    flow = flows[document["bindings"][f"spell_intro.{raw[0x289f0]}"]]
    nodes = {node["id"]: node for node in flow["nodes"]}
    spell_shake = [shake[0], ("shake_map", [raw[0x28a40], unpack_from("<I", raw, 0x28a55)[0], raw[0x28a62]], "next"),
                   shake[2], end]
    path(nodes, nodes[flow["entry"]], spell_shake)

    # sub_28610 的两段 SAF 都静音。片尾由 sub_22F40 写白光，逐档调回地图基色。
    for address, target in ((0x289b1, 0x28610), (0x2862f, 0x2a140), (0x28690, 0x14550), (0x28725, 0x14140),
                            (0x28734, 0x14550), (0x287d6, 0x14140), (0x287e5, 0x14550), (0x2887f, 0x22f40),
                            (0x288ce, 0x22f40), (0x288d6, 0x2beb0)):
        call(address, target)
    spell_id = raw[0x28979]
    asset = 0x60000 + unpack_from("<I", raw, 0x28624)[0]
    if (raw[0x28994:0x28999] != bytes.fromhex("8b4518 48 50") or hit_alias != [spell_id, spell_id - 1] or
            raw[0x289ae] != spell_id or raw[0x289f6] != spell_id or
            raw[asset:asset+10].upper() != f"MAG{spell_id:02}.SAF\0".encode("ascii") or
            raw[0x2871e:0x28721] != b"\x31\xc0\x50" or raw[0x287cf:0x287d2] != raw[0x2871e:0x28721] or
            raw[0x286be:0x286c5] != bytes.fromhex("c745d0 09000000")):
        raise ValueError("original earthquake film, hit alias, forced mix or silent draw differs")
    flow = flows[f"spell_intro.{spell_id}"]
    nodes = {node["id"]: node for node in flow["nodes"]}
    path(nodes, nodes[flow["entry"]], [("quake_film", [spell_id, raw[0x286c8]], "next"),
                                      ("fade_in_map", [raw[0x2889e], raw[0x288b5]], "next"), *spell_shake])

    # sub_288F0 @0x289b8 先在地图叠画 EMG33-1，再播目标 SAF，最后逐人治疗并排入浮字。
    group_heal = raw[0x289bb]
    asset = 0x60000 + unpack_from("<I", raw, 0x289bf)[0]
    name = f"EMG{group_heal:02}-1.SAF\0".encode("ascii")
    if (raw[asset:asset+len(name)].upper() != name or raw[0x28acf] != group_heal or raw[0x1a53e] != group_heal):
        raise ValueError("original group heal dispatch, animation or recovery differs")
    for address, target in ((0x289ca, 0x2a140), (0x289d9, 0x222c0), (0x28ab8, 0x26e00),
                            (0x28b2b, 0x27070), (0x28b50, 0x1f510)):
        call(address, target)
    flow = flows[f"spell_intro.{group_heal}"]
    nodes = {node["id"]: node for node in flow["nodes"]}
    path(nodes, nodes[flow["entry"]], [("map_overlay_saf", [group_heal], "next"), end])

    # sub_288F0 的三轮加成各自重算属性、加入浮字、等浮字结束。传送先移镜头再改坐标。
    for address, target in ((0x28dc4, 0x28f70), (0x28dee, 0x1fc00), (0x28e04, 0x24d70),
                            (0x28e0e, 0x1f340), (0x28b75, 0x2d7c0), (0x28b88, 0x2d210), (0x28bb6, 0x26e00)):
        call(address, target)
    if raw[0x28b9c:0x28b9e] != bytes.fromhex("8810") or raw[0x28ba7:0x28baa] != bytes.fromhex("885001"):
        raise ValueError("original teleport coordinate stores differ")
    for spell, operations in ((raw[0x28d78], [("boost_targets", [i], "next") for i in range(raw[0x28d89])]),
                              (raw[0x28b62], [("teleport_target", [], "next"), ("repeat_target_saf", [], "next")])):
        flow = flows[f"spell_effect.{spell}"]
        nodes = {node["id"]: node for node in flow["nodes"]}
        path(nodes, nodes[flow["entry"]], [*operations, end])

    for kind, selector, refused, accepted in ((33, 0x26B14, 0x26B34, 0x26B5C),
                                              (34, 0x26BFD, 0x26C1D, 0x26C45),
                                              (35, 0x26CB0, 0x26CD0, 0x26D43)):
        flow = flows[f"item.{kind}"]
        nodes = {node["id"]: node for node in flow["nodes"]}
        speaker = nodes[flow["entry"]]
        if raw[selector:selector+2] != b"\x8a\x40" or raw[selector+8:selector+10] != b"\x83\xf8":
            raise ValueError(f"unexpected original item identity check at {selector:#x}")
        path(nodes, speaker, [("speaker_is", [raw[selector+2] - 7, raw[selector+10]], "")])
        end = ("end", [], "")
        path(nodes, nodes[speaker["on"]["no"]], [("dialogue", [immediate(refused)], "ack"), end])
        success = nodes[speaker["on"]["yes"]]
        consume = ("consume", [], "next")
        if kind == 33:
            if raw[0x26B82:0x26B85] != b"\xfe\x40\x3b":
                raise ValueError("original item movement increment differs")
            actions = [("raise_stats", [raw[0x26B76], raw[0x26B7E], 1], "next"),
                       ("learn_spell", [raw[0x26B86]], "next"), consume, ("refresh_equipment", [], "next")]
        elif kind == 34:
            actions = [("raise_max_hp", [raw[0x26C5F]], "next"), consume]
        else:
            path(nodes, success, [("has_item", [immediate(0x26CE8)], "")])
            path(nodes, nodes[success["on"]["no"]], [("dialogue", [immediate(0x26D18)], "ack"), end])
            success = nodes[success["on"]["yes"]]
            actions = [consume, ("remove_item", [immediate(0x26D6D)], "next"),
                       ("give_item", [immediate(0x26D9F)], "next")]
        path(nodes, success, [("dialogue", [immediate(accepted)], "ack"), *actions, end])


def verify_chapter_entries(raw, campaign, images):
    # sub_31210 比较当前关号，特殊关在标题读档后跳过 sub_241E0。
    cutoffs = []
    for address, branches in ((0x3123D, "7e 09"), (0x31246, "7e 09"),
                              (0x3124F, "75 02 eb 09"), (0x3125A, "75 02 eb 0d"),
                              (0x31265, "0f 8e 82 00 00 00")):
        jumps = bytes.fromhex(branches)
        if (raw[address:address + 6] != bytes.fromhex("83 3d f4 9c 00 00") or
                raw[address + 7:address + 7 + len(jumps)] != jumps):
            raise ValueError(f"original stage comparison or branch at {address:#x} differs")
        cutoffs.append(raw[address + 6])
    low, high, first, second, last = cutoffs
    if raw[0x3127C:0x31285] != bytes.fromhex("80 3d 31 01 00 00 00 75 6a"):
        raise ValueError("original manual-load branch at 0x3127c differs")
    flows = {flow["id"]: flow for flow in campaign["flows"]}
    for stage in range(30):
        key = f"chapter.{stage}"
        flow = flows[campaign["bindings"].get(key, key)]
        nodes = {node["id"]: node for node in flow["nodes"]}
        special = low < stage <= high or stage in (first, second) or stage > last
        for loaded in (False, True):
            node = nodes[flow["entry"]]
            if node["op"] == "from_manual_slot":
                node = nodes[node["on"]["yes" if loaded else "no"]]
            expected = ("begin_chapter" if loaded else "manual_save") if special else "visit_village"
            if node["op"] != expected or node["on"]:
                raise ValueError(f"stage {stage}, manual load {loaded}: expected {expected}")
    for field, address in (("save", 0x24204), ("load", 0x244AD), ("selection", 0x24663)):
        start = 0x60000 + unpack_from("<I", raw, address + 1)[0]
        name = raw[start:raw.index(b"\0", start)].decode("ascii").upper()
        if raw[address] != 0xb8 or name != images[field]:
            raise ValueError(f"manual slot image at {address:#x}: expected {name}")


def verify_victory_routes(raw, campaign, routes):
    # 逐分支读 sub_21650 的原版实参，再读关号或结局标记。
    sites = {(0, 0): (0x3A42D, 0x3A440), (1, 0): (0x3A481, 0x3A494), (2, 0): (0x3A536, 0x3A549),
             (3, 0): (0x3A5A6, 0x3A5B9), (4, 0): (0x3A616, 0x3A629), (5, 0): (0x3A686, 0x3A699),
             (6, 0): (0x3A6E6, 0x3A6F9), (7, 0): (0x3A816, 0x3A829),
             (8, 0): (0x3A896, 0x3A8A9), (9, 0): (0x3A976, 0x3A989),
             (10, 0): (0x3A9E6, 0x3A9F9), (11, 0): (0x3AA46, 0x3AA59),
             (12, 0): (0x3AAA6, 0x3AAB9), (13, 0): (0x3AB06, 0x3AB19), (14, 0): (0x3AC7D, 0x3AC90),
             (15, 0): (0x3ACE6, 0x3ACF9), (16, 0): (0x3AD56, 0x3AD69),
             (17, 0): (0x3AE4D, 0x3AE60), (17, 1): (0x3AE3D, 0x3AE60),
             (18, 0): (0x3B12A, 0x3B13D), (19, 0): (0x3B1E6, 0x3B1F9), (20, 0): (0x3B246, 0x3B259),
             (21, 0): (0x3B2B6, 0x3B2C9), (22, 0): (0x3B3AA, 0x3B3BD),
             (23, 0): (0x3B67F, 0x3B692), (24, 0): (0x3B736, 0x3B749),
             (25, 0): (0x3B86E, 0x3B881),
             (26, 0): (0x3B96E, 0x3B981), (26, 1): (0x3B94F, 0x3B962),
             (27, 0): (0x3B9C6, 0x3B9D9), (28, 0): (0x3BA26, 0x3BA39), (29, 0): (0x3BA96, 0x3BAD2)}
    expected = {}
    for key, (at, destination) in sites.items():
        if (raw[at] != 0xb8 or raw[at + 5:at + 7] != b"\x50\xe8" or
                at + 11 + unpack_from("<i", raw, at + 7)[0] != 0x21650):
            raise ValueError(f"original script dispatch differs at {at:#x}")
        name = 0x60000 + unpack_from("<I", raw, at + 1)[0]
        if raw[destination:destination + 6] == bytes.fromhex("c7 05 f4 9c 00 00"):
            stage = unpack_from("<I", raw, destination + 6)[0]
        elif raw[destination:destination + 7] == bytes.fromhex("c6 05 eb 43 00 00 01"):
            stage = -1
        else:
            raise ValueError(f"original victory destination differs at {destination:#x}")
        expected[key] = stage, raw[name:raw.index(b"\0", name)].decode("ascii").upper()
    if len(routes) != len(expected) or expected != {
            (row["stage"], row["alternate"]): (row["next_stage"], row["script"]) for row in routes}:
        raise ValueError("victory script or destination differs from FDPS.EXE")
    # sub_388B0 读取击倒者的角色号和空格。两处短跳均越过对白和发奖，直接写胜利。
    fallen = next(flow for flow in campaign["flows"] if flow["id"] == "fallen.21.32")
    nodes = {n["id"]: n for n in fallen["nodes"]}
    path = [nodes[fallen["entry"]]]
    for port in ("yes", "yes", "next", "next", "next"):
        path.append(nodes[path[-1]["on"][port]])
    boss = raw[0x388ef]
    if (unpack_from("<I", raw, 0x601c4 + 32 * 4)[0] + 0x10000 != 0x388b0 or
            raw[0x388d9:0x388db] != b"\x75\x11" or raw[0x388ec:0x388ee] != b"\xeb\x48" or
            raw[0x388e7:0x388ec] != bytes.fromhex("83f8087502") or
            raw[0x38936:0x38940] != bytes.fromhex("c705a09d000002000000") or
            [(n["op"], n["args"]) for n in path] != [
                ("recipient_character", [raw[0x388d8]]), ("recipient_item_space", []),
                ("unit_flags", [boss, boss + 1, raw[0x38901]]), ("dialogue", [raw[0x38916]]),
                ("give_recipient_item", [unpack_from("<I", raw, 0x38926)[0]]), ("result", [3])] or
            any(n["on"]["no"] != path[-1]["id"] for n in path[:2])):
        raise ValueError("stage 21 fallen reward differs from FDPS.EXE")
    # sub_38950 的两处失败分支共用写胜利的出口。物品 186 从已用槽移除后，220 进入第一个空格。
    exchange = next(flow for flow in campaign["flows"] if flow["id"] == "fallen.22.33")
    nodes = {n["id"]: n for n in exchange["nodes"]}
    path = [nodes[exchange["entry"]]]
    for port in ("next", "next", "yes", "yes", "next", "next", "next"):
        path.append(nodes[path[-1]["on"][port]])
    boss = raw[0x3895d]
    item = unpack_from("<I", raw, 0x389a3)[0]
    if (unpack_from("<I", raw, 0x601c4 + 33 * 4)[0] + 0x10000 != 0x38950 or
            raw[0x389c4:0x389ce] != bytes.fromhex("7506837dfcff7502eb44") or
            raw[0x38a12:0x38a1c] != bytes.fromhex("c705a09d000002000000") or
            any(n["on"]["no"] != path[-1]["id"] for n in path[2:4]) or
            [(n["op"], n["args"]) for n in path] != [
                ("unit_flags", [boss, boss + 1, raw[0x3896f]]), ("dialogue", [raw[0x38984]]),
                ("recipient_character", [raw[0x389c3]]), ("recipient_has_item", [item]),
                ("dialogue", [raw[0x389e2]]), ("remove_recipient_item", [item]),
                ("give_recipient_item", [unpack_from("<I", raw, 0x38a02)[0]]), ("result", [3])]):
        raise ValueError("stage 22 boss dialogue or exchange differs from FDPS.EXE")
    preparation = next(flow for flow in campaign["flows"] if flow["id"] == "prepare.22")
    nodes = {n["id"]: n for n in preparation["nodes"]}
    clear = nodes[preparation["entry"]]
    allies = nodes[clear["on"]["next"]]
    if (clear["op"] != "clear_enemy_hp" or allies["op"] != "side_flags" or
            allies["args"] != [unpack_from("<I", raw, 0x3b364)[0], raw[0x3b399], raw[0x3b3a2]] or
            nodes[allies["on"]["next"]]["op"] != "sync_roster"):
        raise ValueError("stage 22 allied departure differs from FDPS.EXE")
    # sub_3A2E0 查到结果非零时跳到返回处。只有直接调用并返回的入口才能共用这张图。
    for stage in (1, 6, 11, 12, 13, 15, 17, 20, 27, 28):
        at = 0x10000 + unpack_from("<I", raw, 0x6028c + 4 * stage)[0] + 12
        key = f"outcome.{stage}"
        if (campaign["bindings"].get(key, key) != "outcome.17" or raw[at] != 0xe8 or
                at + 5 + unpack_from("<i", raw, at + 1)[0] != 0x3a2e0 or raw[at + 5:at + 10] != bytes.fromhex("5d 5f 5e 5b c3")):
            raise ValueError(f"stage {stage} does not have the original common outcome")
    schedule = next(flow for flow in campaign["flows"] if flow["id"] == "before_outcome.19")
    nodes = {n["id"]: n for n in schedule["nodes"]}
    guard = nodes[schedule["entry"]]
    if (unpack_from("<I", raw, 0x6028c + 19 * 4)[0] + 0x10000 != 0x3b150 or
            raw[0x3b15c:0x3b162] != bytes.fromhex("833de89c0000") or raw[0x3b163:0x3b165] != b"\x7f\x54" or
            guard["op"] != "turn_at_most" or guard["args"] != [raw[0x3b162]]):
        raise ValueError("stage 19 strategy release window differs from FDPS.EXE")
    key = guard["on"]["yes"]
    for at in (0x3b165, 0x3b181, 0x3b19d):
        op = nodes[key]
        # push 0 后两次压入相同的回合相对槽位，sub_36B60 的区间含两端。
        span = raw[at + 2:at + 11]
        if (raw[at:at + 2] != b"\x6a\x00" or span != raw[at + 11:at + 20] or
                span[:7] != bytes.fromhex("a1e89c000083c0") or span[8] != 0x50 or
                op["op"] != "release_by_turn" or op["args"] != [span[7]] or raw[at + 20] != 0xe8 or
                at + 25 + unpack_from("<i", raw, at + 21)[0] != 0x36b60):
            raise ValueError(f"stage 19 strategy or slot differs at {at:#x}")
        key = op["on"]["next"]
    if (key != guard["on"]["no"] or nodes[key]["op"] != "end" or raw[0x3b1b9] != 0xe8 or
            0x3b1be + unpack_from("<i", raw, 0x3b1ba)[0] != 0x3a2e0 or
            campaign["bindings"]["outcome.19"] != "outcome.17"):
        raise ValueError("stage 19 does not join the common outcome after releasing units")
    common = next(flow for flow in campaign["flows"] if flow["id"] == "outcome.17")
    nodes = {node["id"]: node for node in common["nodes"]}
    first = nodes[nodes[common["entry"]]["on"]["yes"]]
    if (raw[0x3a2ec:0x3a2f5] != bytes.fromhex("83 3d a0 9d 00 00 00 0f 85") or first["op"] != "victory_latched" or
            nodes[first["on"]["yes"]]["args"] != [3] or nodes[first["on"]["no"]]["op"] != "absent"):
        raise ValueError("common outcome discards a previously settled victory")
    outcome = next(flow for flow in campaign["flows"] if flow["id"] == "outcome.2")
    objectives = {node["id"]: node for node in outcome["nodes"]}
    for name, site, op in (("leader", 0x3A4BC, "absent"), ("boss", 0x3A4D6, "absent"),
                           ("dialogue", 0x3A4F7, "victory_dialogue")):
        if raw[site] != 0x6a or (objectives[name]["op"], objectives[name]["args"]) != (op, [raw[site + 1]]):
            raise ValueError(f"stage 2 objective differs at {site:#x}")
    for stage, at in ((3, 0x3A56C), (4, 0x3A5DC), (5, 0x3A64C), (10, 0x3A9AC), (16, 0x3AD1C)):
        gate = f"outcome.{stage}"
        flow_id = campaign["bindings"].get(gate, gate)
        ally = next(node for flow in campaign["flows"] if flow["id"] == flow_id
                    for node in flow["nodes"] if node["id"] == "ally")
        if (raw[at] != 0xe8 or
                at + 5 + unpack_from("<i", raw, at + 1)[0] != 0x3a2e0 or
                raw[at + 5:at + 8] != bytes((0x6a, ally["args"][0], 0xe8)) or
                ally["op"] != "absent" or at + 12 + unpack_from("<i", raw, at + 8)[0] != 0x109b0):
            raise ValueError(f"stage {stage} protected unit check differs from FDPS.EXE")
    protected = next(flow for flow in campaign["flows"] if flow["id"] == "outcome.8")
    nodes = {node["id"]: node for node in protected["nodes"]}
    for name, site in (("first_ally", 0x3A851), ("second_ally", 0x3A85F)):
        if (raw[site] != 0x6a or raw[site + 2] != 0xe8 or
                site + 7 + unpack_from("<i", raw, site + 3)[0] != 0x109b0 or
                (nodes[name]["op"], nodes[name]["args"]) != ("absent", [raw[site + 1]])):
            raise ValueError(f"stage 8 protected unit differs at {site:#x}")
    exit_flow = next(flow for flow in campaign["flows"] if flow["id"] == "outcome.9")
    nodes = {node["id"]: node for node in exit_flow["nodes"]}
    if (raw[0x3A8DA:0x3A8DD] != bytes.fromhex("83 7d f8") or raw[0x3A904:0x3A906] != b"\x83\xf8" or
            raw[0x3A93B:0x3A93E] != bytes.fromhex("83 7d fc") or
            raw[0x3A8DD] != raw[0x3A93E] or nodes["exit"]["op"] != "on_row_or_absent" or
            nodes["exit"]["args"] != [raw[0x3A8DD], raw[0x3A906]] or
            raw[0x3A921:0x3A924] != b"\x6a\x00\xe8" or nodes["leader"]["args"] != [raw[0x3A922]]):
        raise ValueError("stage 9 escape count, exit row or leader differs from FDPS.EXE")
    rescue = next(flow for flow in campaign["flows"] if flow["id"] == "outcome.7")
    nodes = {node["id"]: node for node in rescue["nodes"]}
    for name, site, op in (("leader", 0x3A71C, "absent"), ("ally", 0x3A73D, "absent"),
                           ("loss_dialogue", 0x3A7BB, "ally_fallen"), ("farewell", 0x3A7E0, "victory_dialogue")):
        if raw[site] != 0x6a or (nodes[name]["op"], nodes[name]["args"]) != (op, [raw[site + 1]]):
            raise ValueError(f"stage 7 objective operand differs at {site:#x}")
    escorts = [raw[at + 1] for at in (0x3a757, 0x3a765, 0x3a775, 0x3a785) if raw[at] == 0x6a]
    first, end = nodes["escorts"]["args"]
    if (nodes["escorts"]["op"] != "all_absent" or escorts != list(range(first, end)) or
            nodes["early"]["args"] != [raw[0x3a73a]] or
            nodes["rescued"]["args"] != [unpack_from("<I", raw, 0x3a797)[0] - 0x40d8] or
            raw[0x3a79e:0x3a7a8] != bytes.fromhex("c7 05 a0 9d 00 00 01 00 00 00") or
            raw[0x3a7f0:0x3a7fa] != bytes.fromhex("c7 05 a0 9d 00 00 02 00 00 00") or
            nodes["failed"]["op"] != "latch_defeat" or nodes["farewell"]["on"] != {"next": "won"}):
        raise ValueError("stage 7 rescue counter, escort range or dialogue commit differs from FDPS.EXE")
    bosses = next(flow for flow in campaign["flows"] if flow["id"] == "outcome.24")
    nodes = {node["id"]: node for node in bosses["nodes"]}
    first, end = nodes["bosses"]["args"]
    if (nodes["bosses"]["op"] != "all_absent" or
            [raw[a+1] for a in (0x3b6bc, 0x3b6ca, 0x3b6da) if raw[a] == 0x6a] != list(range(first, end)) or
            raw[0x3b6ea:0x3b6f4] != bytes.fromhex("c7 05 a0 9d 00 00 02 00 00 00") or
            raw[0x3b6f4:0x3b6f6] != bytes((0x6a, nodes["leader"]["args"][0])) or
            raw[0x3b702:0x3b70c] != bytes.fromhex("c7 05 a0 9d 00 00 01 00 00 00")):
        raise ValueError("stage 24 boss slots or leader defeat priority differs from FDPS.EXE")
    bosses = next(flow for flow in campaign["flows"] if flow["id"] == "outcome.25")
    nodes = {node["id"]: node for node in bosses["nodes"]}
    first, end = nodes["bosses"]["args"]
    if (nodes["bosses"]["op"] != "all_absent" or
            [raw[a+1] for a in (0x3b76c, 0x3b77a, 0x3b78a, 0x3b79a) if raw[a] == 0x6a] != list(range(first, end)) or
            raw[0x3b7ce] != 0xa0 or raw[0x3b7d3:0x3b7d5] != b"\x83\xf8" or
            nodes["guard"]["args"] != [unpack_from("<I", raw, 0x3b7cf)[0] - 0x40d8, raw[0x3b7d5]] or
            nodes["guard"]["op"] != "map_byte_equals" or
            raw[0x3b7b4:0x3b7b6] != bytes((0x6a, nodes["leader"]["args"][0])) or
            raw[0x3b7d8:0x3b7da] != bytes((0x6a, nodes["ally"]["args"][0]))):
        raise ValueError("stage 25 boss slots or protected ally condition differs from FDPS.EXE")
    if (nodes["owned"]["args"] != [raw[0x3b812], unpack_from("<I", raw, 0x3b80d)[0]] or
            nodes["space"]["args"] != [raw[0x3b825]] or raw[0x3b82e:0x3b835] != bytes.fromhex("83 f8 08 75 02 eb 2f") or
            nodes["speak"]["args"] != [raw[0x3b849]] or nodes["give"]["args"] != [raw[0x3b85b], raw[0x3b859]] or
            campaign["bindings"]["retreat.25"] != "retreat.2" or campaign["bindings"]["prepare.25"] != "prepare.6" or
            any(raw[a] != 0xe8 or a + 5 + unpack_from("<i", raw, a + 1)[0] != target for a, target in
                ((0x3b850, 0x1ff60), (0x3b85c, 0x25d20), (0x3b864, 0x39e10), (0x3b869, 0x23980)))):
        raise ValueError("stage 25 victory gift or retreat order differs from FDPS.EXE")
    for stage in (2, 7, 9, 24, 26, 29):
        start = 0x10000 + unpack_from("<I", raw, 0x60304 + 4 * stage)[0]
        at = start + 12
        key = f"retreat.{stage}"
        if (campaign["bindings"].get(key, key) != "retreat.2" or raw[at] != 0xe8 or
                at + 5 + unpack_from("<i", raw, at + 1)[0] != 0x39e10):
            raise ValueError(f"stage {stage} original enemy retreat differs")
    prepare = next(flow for flow in campaign["flows"] if flow["id"] == "prepare.17")
    nodes = {n["op"]: n for n in prepare["nodes"]}
    for op, at in (("has_item", 0x3ADB4), ("give_item", 0x3AE1A)):
        if (raw[at] != 0x68 or raw[at + 5] != 0x6a or
                nodes[op]["args"] != [raw[at + 6], unpack_from("<I", raw, at + 1)[0]]):
            raise ValueError(f"stage 17 inventory arguments differ at {at:#x}")
    if nodes["remove_item"]["args"] != nodes["has_item"]["args"] or nodes["base_icons"]["args"] != [raw[0x3ADD6]]:
        raise ValueError("stage 17 item removal or icon count differs")


def verify_fallen_and_duels(raw, campaign):
    flows = {flow["id"]: {n["id"]: n for n in flow["nodes"]} for flow in campaign["flows"]}
    def u32(at):
        return unpack_from("<I", raw, at)[0]

    def push(at):
        if raw[at] == 0x6a:
            return raw[at + 1]
        if raw[at] == 0x68:
            return u32(at + 1)
        raise ValueError(f"expected event argument at {at:#x}")

    def check_node(flow, name, op, *args):
        node = flows[flow][name]
        if (node["op"], node["args"]) != (op, list(args)):
            raise ValueError(f"original argument differs: {flow}/{name}")

    # 原始 LE 页中的代码指针尚未加 object 1 基址，地图状态也只含 object 2 偏移。
    state_base = 0x40d8
    for code, address in ((8, 0x37170), (11, 0x37440), (18, 0x379d0), (20, 0x37af0), (21, 0x37b70),
                          (42, 0x393b0), (43, 0x39440), (48, 0x39840), (49, 0x398c0)):
        if u32(0x601c4 + code * 4) + 0x10000 != address:
            raise ValueError(f"original fallen dispatch differs for event {code}")
    for entry, pos, fixed in (("fallen.5.8", 0x3717f, False), ("fallen.26.43", 0x394c3, False),
                              ("fallen.29.48", 0x39888, True), ("fallen.29.49", 0x398d9, True)):
        mode = bytes.fromhex("b8 01 00 00 00 50" if fixed else "31 c0 50")
        if raw[pos-len(mode):pos] != mode:
            raise ValueError(f"wrong deployment mode in {entry}")
        check_call(raw, pos+8, 0x23830, entry)
        check_node(entry, "reinforce", "spawn_fixed" if fixed else "spawn_group", push(pos))
    for entry, name, pos in (("fallen.5.8", "talk", 0x371ca), ("fallen.7.11", "talk", 0x374c6),
                             ("fallen.25.42", "talk", 0x39418), ("fallen.26.43", "talk", 0x394b0),
                             ("fallen.29.48", "before", 0x39866), ("fallen.29.48", "after", 0x398ab)):
        check_call(raw, pos+8, 0x1ff60, entry)
        check_node(entry, name, "dialogue", push(pos))
    check_call(raw, 0x37191, 0x2da50, "focus")
    check_call(raw, 0x371b0, 0x2beb0, "hold")
    check_node("fallen.5.8", "focus", "focus_actor", push(0x3718f), raw[0x371a3])
    check_node("fallen.5.8", "release", "release", u32(0x371dd), u32(0x371e4)+1)
    check_node("fallen.12.18", "release", "release", u32(0x379e6), u32(0x379ed)+1)
    for entry, name, pos in (("fallen.7.11", "guard", 0x37456), ("fallen.26.43", "boss", 0x394d6)):
        if u32(pos) != u32(pos+7):
            raise ValueError(f"expected a single strategy slot in {entry}")
        check_node(entry, name, "strategy", u32(pos), u32(pos+14))
    for entry, gate, first, mark in (("fallen.25.42", 0x393c3, 0x393e8, 0x39428),
                                    ("fallen.26.43", 0x39453, 0x3947c, 0x39533)):
        check_call(raw, first+2, 0x109b0, entry)
        if raw[gate:gate+2] != b"\x80\x3d" or raw[gate+6] != 0 or raw[mark:mark+2] != b"\xc6\x05":
            raise ValueError(f"original flag access differs in {entry}")
        check_node(entry, "done", "map_flag", u32(gate+2)-state_base)
        check_node(entry, "last", "all_absent", raw[first], raw[first]+raw[first-18])
        check_node(entry, "mark", "set_flag", u32(mark+2)-state_base, raw[mark+6])
    check_node("fallen.29.48", "open", "terrain", u32(0x39878)-state_base, raw[0x3987c])
    check_call(raw, 0x3987d, 0x2e910, "final terrain")

    # 指令给出实参和调用顺序，两个答复的可观察效果另用同档实跑核对。
    for at, dest in ((0x37b7c, 0x39e10), (0x37b8c, 0x109b0), (0x37ba8, 0x23830), (0x37bcb, 0x1ff60),
                     (0x37bd5, 0x205b0), (0x37bf8, 0x1ff60), (0x37c00, 0x17990), (0x37c32, 0x1ff60),
                     (0x37ca7, 0x1ff60), (0x3ab45, 0x3a2e0), (0x3abc7, 0x25240), (0x3abfe, 0x25d20),
                     (0x3ac78, 0x23980), (0x15fdf, 0x1dd30), (0x15ff3, 0x1d990),
                     (0x12ffc, 0x1d990), (0x13022, 0x1dd30)):
        if raw[at] != 0xe8 or at + 5 + unpack_from("<i", raw, at + 1)[0] != dest:
            raise ValueError(f"stage 14 original call differs at {at:#x}")
    check_node("fallen.14.20", "release", "release", u32(0x37b06), u32(0x37b0d) + 1)
    entry = "fallen.14.21"
    check_node(entry, "time", "turn_at_most", raw[0x37b87])
    check_node(entry, "ally", "absent", push(0x37b8a))
    check_node(entry, "spawn", "spawn_group", push(0x37ba0))
    check_node(entry, "offer", "question", push(0x37bf0), push(0x37bd3))
    for name, at in (("intro", 0x37bc3), ("accept", 0x37c2a), ("decline", 0x37c9f)):
        check_node(entry, name, "dialogue", push(at))
    keep, end, last = raw[0x37c54], raw[0x37c44], push(0x37c6f)
    check_node(entry, "hide_first", "unit_flags", 0, keep, raw[0x37c6c])
    check_node(entry, "hide_second", "unit_flags", keep + 1, end, raw[0x37c6c])
    check_node(entry, "hide_last", "unit_flags", last, last + 1, raw[0x37c82])
    check_node(entry, "duel", "set_flag", u32(0x37c85) - state_base, raw[0x37c89])
    outcome = "outcome.14"
    check_node(outcome, "duel", "map_flag", u32(0x3ab3e) - state_base)
    check_node(outcome, "ally", "absent", push(0x3ab4f))
    check_node(outcome, "opponent", "absent", push(0x3ab5d))
    for name, at in (("lost_duel", 0x3ab90), ("won_duel", 0x3abb5), ("reward", 0x3abe7)):
        check_node(outcome, name, "victory_dialogue", push(at))
    check_node(outcome, "space", "item_space", push(0x3abc5))
    check_node(outcome, "give", "give_item", push(0x3abfc), push(0x3abf7))
    check_node("prepare.14", "duel", "map_flag", u32(0x3ac2e) - state_base)
    check_node("prepare.14", "restore", "unit_flags", u32(0x3ac38), raw[0x3ac3f], raw[0x3ac61])
    check_node("prepare.14", "strategy", "clear_strategy", push(0x3ac64))
    entry = "outcome.23"
    check_node(entry, "duel", "map_flag", u32(0x3b3de) - 0x40d8)
    check_node(entry, "opponent", "absent", push(0x3b40f))
    check_node(entry, "duelist", "absent", push(0x3b3ef))
    check_node(entry, "won_duel", "victory_dialogue", push(0x3b430))
    check_node(entry, "original_item", "has_item", push(0x3b445), push(0x3b440))
    check_node(entry, "give", "give_item", push(0x3b46b), push(0x3b466))
    check_node(entry, "lost_duel", "victory_dialogue", push(0x3b48a))
    check_node(entry, "time", "turn_at_most", raw[0x3b4aa])
    check_node(entry, "available", "absent", push(0x3b4c3))
    check_node(entry, "qualified", "has_item", push(0x3b4d8), push(0x3b4d3))
    check_node(entry, "spawn", "spawn_group", push(0x3b4ef))
    check_node(entry, "intro", "dialogue", push(0x3b512))
    check_node(entry, "ask", "question", push(0x3b53f), push(0x3b522))
    check_node(entry, "accept", "dialogue", push(0x3b575))
    check_node(entry, "isolate", "isolate_duel", raw[0x3b5b3])
    check_node(entry, "decline", "dialogue", push(0x3b5de))
    check_node(entry, "start_duel", "set_flag", u32(0x3b5f0) - 0x40d8, raw[0x3b5f4])
    check_node("retreat.23", "duel", "map_flag", u32(0x3b60e) - 0x40d8)
    check_node("retreat.23", "restore", "restore_members", raw[0x3b64d])
    for at, dest in ((0x3b4f7, 0x23830), (0x3b675, 0x39e10), (0x3b67a, 0x23980)):
        check_call(raw, at, dest, "stage 23 original call")


def verify_title_demo(raw, flow):
    # sub_2AC10 单独编队，绕过章节入口表。逐条核对加入次序、坐标、法术和演示专用属性。
    if unpack_from("<I", raw, 0x2ac22)[0] != 25 or raw[0x2acfe:0x2ad02] != bytes.fromhex("83 7d f4 0c"):
        raise ValueError("unexpected demo stage or roster size")
    steps = []
    for site in range(0x2ac37, 0x2acaf, 10):
        if raw[site] != 0x6a or raw[site + 7:site + 10] != bytes.fromhex("83 c4 04"):
            raise ValueError(f"unexpected demo recruit at {site:#x}")
        check_call(raw, site + 2, 0x23bc0, "demo recruit")
        steps.append(("recruit", [raw[site + 1]]))
    check_call(raw, 0x2acaf, 0x22750, "demo deployment")
    check_call(raw, 0x2acc0, 0x2d210, "demo positioning")
    if raw[0x2acbe] != 0x6a or raw[0x2acce:0x2acd0] != b"\xc6\x00":
        raise ValueError("unexpected demo position")
    steps.extend([("deploy", []), ("demo_position", [raw[0x2acbf], raw[0x2acd0]])])
    for site in (0x2acdf, 0x2aceb):
        if raw[site:site + 4:2] != b"\x6a\x6a":
            raise ValueError(f"unexpected demo spell at {site:#x}")
        check_call(raw, site + 4, 0x282b0, "demo spell")
        steps.append(("learn_spell", [raw[site + 3], raw[site + 1]]))
    stats = []
    for i, offset in enumerate((64, 66, 68, 70, 72, 76)):
        site = 0x2ad27 + i * 9
        if raw[site:site + 4] != bytes((0x66, 0xc7, 0x40, offset)):
            raise ValueError(f"unexpected demo stat at {site:#x}")
        stats.append(unpack_from("<H", raw, site + 4)[0])
    if (stats[0] != stats[1] or stats[2] != stats[3] or raw[0x2ad20:0x2ad24] != bytes.fromhex("c6 40 06 01")
            or raw[0x2ad5c:0x2ad5f] != bytes.fromhex("c7 45 f8")
            or raw[0x2adc5:0x2adc8] != bytes.fromhex("83 7d f4")):
        raise ValueError("unexpected demo attributes or loop")
    for site in (0x2adcb, 0x2adea):
        check_call(raw, site, 0x2db50, "demo action reset")
    steps.append(("demo_start", [stats[0], stats[2], *stats[4:], unpack_from("<I", raw, 0x2ad5f)[0], raw[0x2adc8]]))
    nodes = {node["id"]: node for node in flow["nodes"]}
    key = flow["entry"]
    for op, args in steps:
        node = nodes.pop(key)
        if (node["op"], node["args"]) != (op, args):
            raise ValueError(f"demo deployment differs at {key}")
        key = node["on"].get("next")
    if key or nodes:
        raise ValueError("unexpected demo continuation")


def verify_deployments(raw, document):
    flows = {flow["id"]: flow for flow in document["flows"]}
    verify_title_demo(raw, flows["demo.25"])

    for stage in range(30):
        key = f"stage.{stage}"
        flow = flows[document["bindings"].get(key, key)]
        nodes = {node["id"]: node for node in flow["nodes"]}
        node = nodes[flow["entry"]]
        observed = []
        at = 0x10000 + unpack_from("<I", raw, 0x60074 + 4 * stage)[0] + 12

        # 从入口表逐条读到 sub_21650。调用参数、加入顺序和先部署后加入的情形均据原指令核对。
        while raw[at] != 0xb8:
            if raw[at] == 0x6a and call_target(raw, at + 2) == 0x23bc0 and raw[at + 7:at + 10] == bytes.fromhex("83 c4 04"):
                observed.append(("recruit", [raw[at + 1]]))
                at += 10
            elif call_target(raw, at) == 0x22750:
                observed.append(("deploy", []))
                at += 5
            else:
                raise ValueError(f"unknown chapter {stage} setup at {at:#x}")
        name = 0x60000 + unpack_from("<I", raw, at + 1)[0]
        script = raw[name:raw.index(b"\0", name)].decode("ascii").upper()
        if script != f"ICON{stage:02}.DAT" or raw[at + 5] != 0x50 or call_target(raw, at + 6) != 0x21650:
            raise ValueError(f"chapter {stage} script dispatch at {at:#x} differs")
        for op, args in observed:
            if (node["op"], node["args"]) != (op, args):
                raise ValueError(f"chapter {stage} deployment differs at {node['id']}")
            node = nodes[node["on"]["next"]]
        if node["op"] != "script":
            raise ValueError(f"chapter {stage} deployment did not reach the script")
        if call_target(raw, at + 19) == 0x2db50:
            if (call_target(raw, at + 14) != 0x20c60 or raw[at + 24:at + 26] != b"\x6a\x00" or
                    call_target(raw, at + 26) != 0x2da50 or raw[0x2db8a:0x2db8e] != bytes.fromhex("80 60 05 7f") or
                    nodes[node["on"]["next"]]["op"] != "clear_actions"):
                raise ValueError(f"chapter {stage} action reset before focusing the leader differs")
        elif node["on"]:
            raise ValueError(f"unexpected chapter {stage} action after script")

    # sub_22600：两次 sub_17990 返回非零分别跳到另一房间和放弃。三路都显示同一末段对白。
    rooms = flows["rooms.11"]
    nodes = {node["id"]: node for node in rooms["nodes"]}
    if (call_target(raw, 0x21dad) != 0x22600 or raw[0x21db2:0x21db5] != bytes.fromhex("89 45 ec") or
            raw[0x2192d:0x21931] != bytes.fromhex("8b 45 ec 50") or call_target(raw, 0x21937) != 0x23830):
        raise ValueError("FDPS.EXE room selection or dynamic group dispatch differs")
    if (raw[0x22724] != 0x6a or raw[0x22651:0x22653] != bytes.fromhex("75 2f") or raw[0x226c0:0x226c2] != bytes.fromhex("75 2c") or
            raw[0x2267d:0x22682] != bytes.fromhex("e9 8f 00 00 00") or raw[0x226ec:0x226ee] != b"\xeb\x23"):
        raise ValueError("FDPS.EXE room dialogue branch destinations differ")
    for answers, reply, assign in ((("yes",), 0x22666, 0x22676),
                                   (("no", "yes"), 0x226d5, 0x226e5), (("no", "no"), 0x22701, 0x2260c)):
        node = nodes[rooms["entry"]]
        for answer, (portrait, fragment, call) in zip(answers, ((0x22613, 0x22630, 0x22640), (0x22682, 0x2269f, 0x226af))):
            if (raw[portrait] != 0x6a or raw[fragment] != 0x6a or call_target(raw, call) != 0x17990 or
                    (node["op"], node["args"]) != ("question", [raw[fragment + 1], raw[portrait + 1]])):
                raise ValueError(f"room choice differs at {call:#x}")
            node = nodes[node["on"][answer]]
        for op, args in (("dialogue", [raw[reply + 1]]), ("select_group", [unpack_from("<I", raw, assign + 3)[0]]),
                         ("dialogue", [raw[0x22725]])):
            if raw[reply] != 0x6a or raw[assign:assign + 3] != b"\xc7\x45\xf4" or (node["op"], node["args"]) != (op, args):
                raise ValueError(f"original room reply or deployment differs at {node['id']}")
            node = nodes[node["on"]["next"]]
        if node["op"] != "script" or node["on"]:
            raise ValueError("room dialogue must return to ICON11")
    verify_scripted_ray(raw, flows["ray.14"])


def verify_scripted_ray(raw, flow):
    # ICON 62 的 AI 在 sub_27180 中演出直线道具，效果 30 在 sub_262A0 中结算。
    calls = ((0x21d9f, 0x10010), (0x105fa, 0x27180), (0x2721a, 0x2da50), (0x27269, 0x13670),
             (0x272ad, 0x3d370), (0x272f9, 0x1c2e0), (0x27306, 0x3d370), (0x2733e, 0x22f40),
             (0x27348, 0x3d370), (0x27467, 0x2d7c0), (0x27490, 0x2beb0), (0x274a2, 0x2da50),
             (0x274bc, 0x262a0), (0x26aab, 0x28460), (0x26aca, 0x1f510), (0x26ad4, 0x1f340),
             (0x1f4f7, 0x3d370), (0x26dd8, 0x1d6c0), (0x1d7ba, 0x2beb0), (0x1d82d, 0x39cf0),
             (0x10749, 0x2beb0))
    for site, target in calls:
        check_call(raw, site, target, "scripted ray call")
    # sub_27180 读取偏移 0、2 的两个有符号字，光标到达上限时取上限减一。
    if (raw[0x27360:0x27377] != bytes.fromhex("a1b09c00000fbf008945f0a1b09c00000fbf40028945f4") or
            raw[0x273fd:0x27412] != bytes.fromhex("a1983f00003b45f07c0b8b45f048a3983f0000eb13") or
            raw[0x27425:0x2743a] != bytes.fromhex("a1943f00003b45f47c0b8b45f448a3943f0000eb13")):
        raise ValueError("AI ray cursor bounds differ")
    name = 0x60000 + unpack_from("<I", raw, 0x1d822)[0]
    if (raw[name:name + 10] != b"Explo.Saf\0" or raw[0x26a5e:0x26a61] != bytes.fromhex("83 f8 1e") or
            raw[0x1d727:0x1d72e] != bytes.fromhex("66 83 78 40 00 74 02") or
            raw[0x1d7f9:0x1d7fd] != bytes.fromhex("c6 40 05 01") or
            raw[0x10745:0x10749] != bytes.fromhex("80 48 05 80")):
        raise ValueError("scripted ray effect, defeat condition or actor flags differ")
    def dword(at):
        return unpack_from("<I", raw, at)[0]

    nodes = {node["id"]: node for node in flow["nodes"]}
    for fallen in (False, True):
        sequence = [("choose_item", []), ("focus_unit", [0]), ("delay", [dword(0x272a9)]), ("face_target", []),
                    ("delay", [dword(0x27302)]), ("flash_white", [dword(0x27311), raw[0x27347]]), ("sweep_ray", []),
                    ("world_frames", [raw[0x27483] - dword(0x2747c)]), ("focus_unit", [1]), ("item_damage", []),
                    ("show_damage", [raw[0x1f373]]), ("delay", [dword(0x1f4f3)]), ("fallen", [])]
        if fallen:
            sequence += [("spin", [raw[0x1d760]]), ("remove_target", []), ("explosion", [])]
        sequence += [("mark_acted", []), ("world_frames", [1])]
        node = nodes[flow["entry"]]
        for op, args in sequence:
            if (node["op"], node["args"]) != (op, args):
                raise ValueError(f"scripted ray differs at {node['id']}, expected {op} {args}")
            edge = ("yes" if fallen else "no") if op == "fallen" else "next"
            node = nodes[node["on"][edge]]
        if node["op"] != "script" or node["on"]:
            raise ValueError("scripted ray must return to ICON14")


def verify_village_services(raw, shops, document, growth_fragments):
    def call(site, target):
        check_call(raw, site, target, "original village service call")

    def fragment(site, chapter=False):
        width = 1 if chapter else 4
        ptr = site + 1 + width
        archive = 0x124 if chapter else 0x43c4
        if (raw[site] != (0x6a if chapter else 0x68) or raw[ptr:ptr+2] != b"\xff\x35" or
                unpack_from("<I", raw, ptr+2)[0] != archive):
            raise ValueError(f"original village text source differs at {site:#x}")
        call(ptr + 6, 0x1ff60)
        return int.from_bytes(raw[site+1:ptr], "little")

    sites = ((0x35929, 0x359bd, 0x35a44), (0x36099, 0x3612d, 0x361b7), (0x362d9, 0x36371, 0x36409),
             (0x35b66, 0x35bf5, 0x35c6b), (0x35d8b, 0x35e1d, 0x35f7c))
    for shop, (hello, talk, back) in zip_strict(shops, sites):
        if [shop[k] for k in ("greeting", "talk", "returning")] != [fragment(hello), fragment(talk, True), fragment(back)]:
            raise ValueError(f"original shop text differs at {hello:#x}")

    # 从各菜单入口沿实际返回边核对，确认取消、读回和肯定退出交给不同的画面。
    for addr, target in ((0x35df3,0x32570), (0x35e02,0x32570), (0x35e3c,0x32570), (0x35e48,0x241e0),
                         (0x35e5f,0x32570), (0x35e6b,0x24490), (0x35e78,0x31540), (0x35e93,0x32570),
                         (0x35ea2,0x32570), (0x35ed0,0x17990), (0x35ee2,0x32570), (0x35efe,0x32570),
                         (0x35f31,0x3d370), (0x35f50,0x32570), (0x35f61,0x32570), (0x35fb4,0x31780),
                         (0x1ffe9,0x203d0), (0x3142d,0x35cc0), (0x314e8,0x30bf0), (0x31522,0x30cc0)):
        call(addr, target)
    if (raw[0x35e73:0x35e78] != bytes.fromhex("83 f8 01 75 0c") or
            raw[0x1ffe5:0x1ffe9:2] != b"\x6a\x6a" or raw[0x35f2c] != 0x68):
        raise ValueError("original slot result or dialogue delays differ")
    # @0x314f7 退出标志只跳过章序，仍然执行 (stage, 0) 的共用检盘。
    if (raw[0x314f0:0x314f9] != bytes.fromhex("80 3d eb 43 00 00 00 75 12") or
            raw[0x3151a:0x31522] != bytes.fromhex("6a 00 ff 35 f4 9c 00 00")):
        raise ValueError("original tavern quit disc check differs")
    wait = raw[0x1ffe6]
    ask, reply = fragment(0x35ebd), fragment(0x35f19)
    delay = unpack_from("<I", raw, 0x35f2d)[0]
    close, open_panel = ("panel", [0]), ("panel", [1])
    commands, village, quit_game = ("commands", []), ("village", []), ("quit", [])
    flows = {f["id"]: f for f in document["flows"]}
    paths = [("shop.0", [close, open_panel, ("chapter_talk", [wait]), open_panel, commands], ["next","next","ack","next"]),
             ("tavern.1", [close, ("save_slots", []), open_panel, commands], ["next","cancel","next"]),
             ("tavern.2", [close, ("load_slots", []), close, village], ["next","next","next"]),
             ("tavern.2", [close, ("load_slots", []), open_panel, commands], ["next","cancel","next"]),
             ("tavern.3", [close, open_panel, ("question", [ask]), close, open_panel, commands], ["next","next","no","next","next"]),
             ("tavern.3", [close, open_panel, ("question", [ask]), close, open_panel, ("reply", [reply, delay]), close, quit_game],
              ["next","next","yes","next","next","next","next"])]
    # 0x35d4a 的四参数调用在同一栈位保存 EDI。它指向调用者的命令表，必走 0x369c1。
    for site, target in ((0x35d4a,0x31780), (0x35d52,0x36460), (0x369c6,0x36af0), (0x36b44,0x25d20)):
        call(site, target)
    for site, signature in ((0x35cd3,"8d 7d e0"), (0x35cdb,"a5 a5 a5 a5"), (0x35d4f,"83 c4 10"),
                            (0x31780,"53 56 57 55"), (0x36460,"53 56 57 55 89 e5"),
                            (0x3691a,"83 7d f4 00"), (0x36a05,"89 45 f4")):
        if raw[site:site+len(bytes.fromhex(signature))] != bytes.fromhex(signature):
            raise ValueError(f"original tavern prize selection differs at {site:#x}")
    date = ("bonus_date", [unpack_from("<I",raw,0x3649a)[0], raw[0x364a9], raw[0x364b5]])
    page = lambda number, offset: ("bonus_page", [wait,number,offset])
    fade = ("wheel_fade", [raw[0x365af], -unpack_from("<b",raw,0x365c1)[0]])
    accelerate = ("wheel_steps", [raw[0x3668a], raw[0x36691], raw[0x366a9]])
    brake = ("wheel_steps", [raw[0x36825], raw[0x3682c], raw[0x36844]])
    give = ("party_gift", [raw[0x369c2], raw[0x36b2f], raw[0x36b35]])
    greeting = ("greeting", [])
    special = [date, open_panel, page(fragment(0x36505),0), close, fade, accelerate, ("wheel_wait",[]), brake, give,
               open_panel, page(unpack_from("<I",raw,0x36a3c)[0],1), close, open_panel, page(fragment(0x36a83),0),
               close, ("mark_bonus",[]), open_panel, greeting]
    ports = ["yes","next","ack","next","next","next","ack","next","next","next","ack","next","next","ack","next","next","next"]
    paths.extend([("bonus.0", special, ports), ("bonus.0", [date, open_panel, greeting], ["no","next"])])
    # 三个商店的资料命令共用名单、道具页和法术页。转交先等 509 号文字，再选接收人。
    for site, target in ((0x359f2,0x34210), (0x35c19,0x34210), (0x363a9,0x34210), (0x35a00,0x33f80),
                         (0x35c27,0x33f80), (0x363c5,0x33f80), (0x33fa0,0x32570), (0x33fa8,0x336d0),
                         (0x33fba,0x32570), (0x33fe2,0x16aa0), (0x16b9a,0x24ea0), (0x16bf7,0x170c0),
                         (0x16c07,0x27840), (0x16c5b,0x2fe40), (0x16cc6,0x276f0), (0x16d0d,0x2fe40),
                         (0x16d49,0x278e0), (0x16d6c,0x276f0), (0x16dc4,0x30230), (0x16e29,0x278e0),
                         (0x16e39,0x168e0), (0x34345,0x32570), (0x34373,0x336d0)):
        call(site, target)
    if (raw[0x16ac6:0x16ac9] != bytes.fromhex("83 f8 24") or raw[0x16ad6:0x16ad9] != bytes.fromhex("83 f8 27") or
            raw[0x16d51:0x16d55] != bytes.fromhex("83 7d fc 08") or raw[0x16d66:0x16d68] != bytes.fromhex("6a 08")):
        raise ValueError("original inspection bounds differ")
    paths.append(("transfer.0", [open_panel, ("member_message", [fragment(0x34360), wait]), ("transfer_to", [])],
                  ["next", "ack"]))
    # sub_33B80 先判断未折价时的第八格，再按有符号差额区分退款、余额不足和付费。
    for site,target in ((0x33d5d,0x17990), (0x33d93,0x25240), (0x33e21,0x17990), (0x33ecc,0x17990),
                        (0x33e30,0x2a1f0), (0x33edb,0x2a1f0), (0x33e4d,0x32370), (0x33ef8,0x32370),
                        (0x33f25,0x25cc0), (0x33f35,0x25d20), (0x33f5b,0x26070), (0x33f67,0x24d70),
                        (0x34115,0x32570), (0x341a6,0x17990), (0x34036,0x32570), (0x3403e,0x336d0),
                        (0x3405a,0x32570), (0x34079,0x32570), (0x34389,0x25240), (0x343a0,0x32570),
                        (0x343af,0x32570), (0x3428a,0x32570), (0x342a9,0x32570), (0x35c0b,0x345a0),
                        (0x345bd,0x32570), (0x345cc,0x32570), (0x34725,0x32570), (0x35c50,0x32570)):
        call(site, target)
    if (raw[0x33d89:0x33d8f] != bytes.fromhex("80 7d fc 00 75 11") or
            raw[0x33d9b:0x33da2] != bytes.fromhex("83 f8 08 74 02 eb 33") or
            raw[0x33de0:0x33de6] != bytes.fromhex("0f 8e b2 00 00 00") or raw[0x33df1:0x33df3] != b"\x7f\x75" or
            fragment(0x33d4a) != 502 or unpack_from("<i",raw,0x33ce4)[0] != 38):
        raise ValueError("original trade-in prompt, full-bag priority or signed price branch differs")
    sale_delay, cost_delay, refund_delay = [unpack_from("<I",raw,site+1)[0] for site in (0x341ea,0x33e55,0x33f00)]
    if not (sale_delay == cost_delay == refund_delay and fragment(0x340b4) == fragment(0x342c4)):
        raise ValueError("original transaction waits or empty-bag text differ")
    notice = lambda site: ("trade_notice", [fragment(site),wait])
    quote = lambda site: ("trade_question", [fragment(site)])
    stock, members = ("trade_list",[1]), ("trade_list",[0])
    space, refund, funds = ("trade_space",[]), ("trade_refund",[]), ("trade_funds",[])
    paths.append(("purchase.0", [space,notice(0x33dbd),open_panel,stock], ["no","ack","next"]))
    paths.append(("purchase.0", [space,refund,funds,notice(0x33e83),open_panel,stock], ["yes","no","no","ack","next"]))
    for flow, steps, edges, ms, finish in (
            ("purchase.0", [space,refund,quote(0x33eb9)], ["yes","yes"], refund_delay, stock),
            ("purchase.0", [space,refund,funds,quote(0x33e0e)], ["yes","no","yes"], cost_delay, stock),
            ("sale.0", [open_panel,("quote_item",[0]),quote(0x34193)], ["next","next"], sale_delay, members)):
        paths.append((flow, [*steps,open_panel,finish], [*edges,"no","next"]))
        paths.append((flow, [*steps,("trade_payment",[ms]),open_panel,finish], [*edges,"yes","next","next"]))
    for flow, site in (("inventory.0",0x340b4), ("inventory.1",0x343ca)):
        paths.append((flow, [close,open_panel,notice(site),open_panel,members], ["next","next","ack","next"]))
    # sub_345A0 只有确认才进入影片，按键与超时走相同的成长写回顺序。
    for addr in (0x345bd,0x345cc,0x34725,0x3475a,0x34773,0x3481f,0x34937,0x349c2,0x349d1,
                 0x34ad6,0x34ae5,0x34bb8,0x34bc7,0x34bdb,0x34bea):
        call(addr,0x32570)
    for addr,target in ((0x34745,0x352c0),(0x34808,0x17990),(0x34843,0x34c10),(0x34ba6,0x24d70)):
        call(addr,target)
    if (fragment(0x347f5) != 533 or raw[0x3480d:0x34815] != bytes.fromhex("85 c0 0f 85 bc 03 00 00") or
            growth_fragments != [fragment(p) for p in (0x34952,0x34a31,0x34b2c)] or
            [fragment(p) for p in (0x34999,0x34a75,0x34ab9,0x34b7e)] !=
            [growth_fragments[0]+1,growth_fragments[1]+1,growth_fragments[1]+2,growth_fragments[2]+1]):
        raise ValueError("original church growth fragments or refusal branch differ")
    scan, choose, ask_rank = ("rank_candidates",[]), ("choose_rank",[]), ("rank_quote",[])
    rank_page = lambda index: ("rank_page",[index,wait])
    entry = [close,open_panel,scan]
    none = [notice(0x34708),close,open_panel,commands]
    choose_quote = [choose,close,open_panel,ask_rank]
    pages = [close,("rank_film",[]),open_panel,rank_page(0),("rank_movement",[]),close,open_panel,
             rank_page(1),close,open_panel,rank_page(2),("rank_finish",[])]
    paths.append(("promotion.0", [*entry,*none], ["next","next","no","ack","next","next"]))
    paths.append(("promotion.0", [*entry,choose,close,open_panel,commands], ["next","next","yes","cancel","next","next"]))
    paths.append(("promotion.0", [*entry,*choose_quote,*entry,choose,close,open_panel,commands],
                  ["next","next","yes","yes","next","next","no","next","next","yes","cancel","next","next"]))
    paths.append(("promotion.0", [*entry,*choose_quote,*pages,*entry,*none],
                  ["next","next","yes","yes","next","next","yes","next","next","next","ack","next","next","next",
                   "ack","next","next","ack","next","next","next","no","ack","next","next"]))
    call(0x170ef,0x42cf8)
    roster, items, leave = ("choose_member", []), ("inspect_items", [unpack_from("<I", raw, 0x170f7)[0]]), ("status_close", [])
    # sub_34420 从两处图标 6 进入。空包显示队员名，非空包交给战场同一换装函数。
    for site, target in ((0x36173,0x34420), (0x363b7,0x34420), (0x3443d,0x32570), (0x34456,0x32570),
                         (0x3445e,0x336d0), (0x34474,0x25240), (0x34487,0x32570), (0x344e1,0x32570),
                         (0x34503,0x25da0), (0x25ec3,0x25b20), (0x25f2c,0x25fe0), (0x25f4e,0x26070),
                         (0x25f5a,0x24d70), (0x25f9f,0x168e0), (0x3619c,0x32570), (0x363ee,0x32570)):
        call(site, target)
    if (raw[0x3447c:0x34480] != bytes.fromhex("85 c0 75 57") or
            raw[0x344a1:0x344aa] != bytes.fromhex("8a 40 08 25 ff 00 00 00 40")):
        raise ValueError("original empty equipment bag branch or character binding differs")
    bag, choose = ("has_items", []), ("choose_equipment", [])
    start, finish = [close, open_panel, roster], [open_panel, commands]
    paths.append(("equip.0", [*start,*finish], ["next","next","cancel","next"]))
    empty = ("member_message", [fragment(0x344c2), wait])
    paths.append(("equip.0", [*start,bag,open_panel,empty,open_panel,roster,*finish],
                  ["next","next","yes","no","next","ack","next","cancel","next"]))
    paths.append(("equip.0", [*start,bag,close,("equip_open",[]),choose,("wear_item",[]),choose,leave,
                              open_panel,roster,*finish],
                  ["next","next","yes","yes","next","next","yes","next","cancel","next","next","cancel","next"]))
    first, second = 0, raw[0x16d67]
    learned, more = ("has_spell_page", [first]), ("has_spell_page", [second])
    spells, last = ("inspect_spells", [first]), ("inspect_spells", [second])
    dismiss = [open_panel, roster, close, open_panel, commands]
    exit_ports = ["next", "cancel", "next", "next"]
    for pages, inputs in (([], ["no"]), ([learned,leave], ["ack","no","next"]),
                          ([learned,spells,more,leave], ["ack","yes","ack","no","next"]),
                          ([learned,spells,more,last,leave], ["ack","yes","ack","yes","ack","next"])):
        paths.append(("inspect.0", [open_panel,roster,close,items,*pages,*dismiss],
                      ["next","yes","next",*inputs,*exit_ports]))
    for name, steps, edges in paths:
        flow = flows[name]
        nodes = {n["id"]: n for n in flow["nodes"]}
        prefixes = [([], [])]
        if name == "purchase.0":
            has, exchange = ("has_equipment_offer",[]), ("trade_in_question",[fragment(0x33d4a)])
            prefixes = [([has,("quote_item",[0])], ["no","next"]),
                        ([has,exchange,("quote_item",[0])], ["yes","no","next"])]
            if edges[0] != "no":  # 卖旧装备后即有空位。
                prefixes.append(([has,exchange,("quote_item",[1])], ["yes","yes","next"]))
        for prefix, ports in prefixes:
            node = nodes[flow["entry"]]
            for expected, edge in zip_strict([*prefix,*steps], [*ports,*edges,None]):
                if (node["op"], node["args"]) != expected or (edge is None and node["on"]):
                    raise ValueError(f"village service {name} differs at {node['id']}")
                if edge is not None:
                    node = nodes[node["on"][edge]]


def verify(executable, tables):
    data = executable.read_bytes()
    identity = load_json(ROOT / "docs/fdps/reference-identity.json")
    if hashlib.sha256(data).hexdigest() != identity["installation"]["FDPS.EXE"]["sha256"]:
        raise ValueError("FDPS.EXE reference SHA-256 mismatch")
    raw, fixups = read_model(data)[3:5]

    def read(name):
        return load_json(tables / (name + ".json"))

    terrain = read("attack_terrain")["terrain"]
    scene = read("fdps_scene")
    # sub_170C0 先从 0x14818 取位置，再按四组绘制指令转身、回到资料栏。
    ground, x = divmod(unpack_from("<I", raw, 0x17360)[0], 320)
    thresholds = [raw[at] for at in (0x1734a, 0x17385, 0x173e6)]
    rise = unpack_from("<b", raw, 0x17499)[0]
    top = raw[0x17444]
    if x != 161 or not rise < 0 or (ground-top) % -rise or raw[0x172fd] != len(scene["inspect_drop_y"]):
        raise ValueError("original portrait motion bounds differ")
    thresholds.append(thresholds[-1] + (ground-top)//-rise)
    offsets = [0, *(raw[at] // 4 for at in (0x173aa, 0x1740b, 0x17467))]
    for phase, begin, end, pose, mode in zip_strict(scene["inspect_motion"], [0,*thresholds[:-1]], thresholds,
                                                    offsets, (0x1734f,0x173b0,0x17411,0x1746d)):
        expected = dict(ticks=end-begin, y=ground, dy=rise if end==thresholds[-1] else 0,
                        pose=pose, inverted=int(raw[mode+1] == 8))
        if raw[mode] != 0x6a or phase != expected:
            raise ValueError(f"original portrait drawing differs at {mode:#x}")
    immune = [raw[at + 3] for at in (0x12576, 0x1257c, 0x12584, 0x1258c, 0x12594)]
    map_spells = set(range(raw[0x1a51a], raw[0x1a520]+1)) | {raw[p] for p in (0x1a526,0x1a52e,0x1a536,0x1a53e)}
    if immune != read("fdps_battle")["terrain_exempt_classes"] or map_spells != set(read("fdps_battle")["map_spells"]):
        raise ValueError("original terrain immunity or field spell dispatch differs")
    # sub_1A4C0 用阵营前缀选 S 段，三处均先静音叠画，然后以模式 0 推进同一条时间线。
    supported = set(read("fdps_battle")["backdrop_spells"])
    spans = ((0x1a747,0x1a74d), (0x1a753,0x1a759), (0x1a763,0x1a769))
    duels = {i for lo, hi in spans for i in range(raw[lo+3], raw[hi+3]+1)} - set(read("fdps_battle")["map_spells"])
    duels.add(raw[0x1a776])
    name = 0x60000 + unpack_from("<I", raw, 0x1a782)[0]
    pattern = b"%ss%02d.saf\0"
    if supported != duels or raw[name:name+len(pattern)].lower() != pattern:
        raise ValueError("original duel backdrop selection differs")
    for selector, call in ((0x1ae89, 0x1aea5), (0x28e7c, 0x28e90)):
        if raw[selector:selector+4] != bytes.fromhex("837d180d") or call_target(raw, call) != 0x28ee0:
            raise ValueError("original spell 13 status dispatch differs")
    # sub_27C20 高射程分支先调用逐格射线，再播放 Chess.wav。
    ray_cue = 0x60000 + unpack_from("<I", raw, 0x27ebe)[0]
    if (raw[0x27e5f:0x27e68] != bytes.fromhex("6a018b45f483e81050") or
            raw[0x27eb2:0x27eb7] != bytes.fromhex("e8b9b7feff") or
            raw[0x27ec3:0x27ec8] != bytes.fromhex("e828230000") or
            raw[ray_cue:ray_cue+10].lower() != b"chess.wav\0"):
        raise ValueError("original spell ray scan or selection sound differs")
    for draw, advance in ((0x1af88,0x1af9a), (0x1b2f9,0x1b30b), (0x1b57c,0x1b58e)):
        if (raw[draw-10:draw-7] != bytes.fromhex("31c050") or raw[advance-10:advance-7] != bytes.fromhex("31c050") or
                call_target(raw, draw) != 0x14140 or call_target(raw, advance) != 0x14550):
            raise ValueError(f"original silent duel backdrop draw or loop at {draw:#x} differs")
    if raw[0x615F4:0x61600].rstrip(b"\0").decode("ascii").upper() != scene["information_images"]["panel"]:
        raise ValueError("original information panel resource differs")
    for label, address in zip_strict(scene["settings_menu_frames"], (0x183F8, 0x18411, 0x1842A, 0x18443)):
        if unpack_from("<I", raw, address+3)[0] != label or unpack_from("<I", raw, address+12)[0] != label+36:
            raise ValueError(f"original setting icon pair differs at {address:#x}")
    village = read("fdps_village")
    shops = read("fdps_village_scene")["shops"]
    scan_codes = {"RIGHT": 77, "DOWN": 80, "LEFT": 75, "UP": 72, "PERIOD": 52, "MINUS": 12}
    for start, keys in ((2,"1234567890"), (16,"QWERTYUIOP"), (30,"ASDFGHJKL"), (44,"ZXCVBNM")):
        scan_codes.update({key:start+i for i,key in enumerate(keys)})
    keys_by_stage = read("fdps_interface")["secret_keys"]
    village_keys = b"".join(bytes(scan_codes[k] for k in keys_by_stage[str(stage)]).ljust(8,b"\0")
                           for stage in range(1,25))
    # 0x60058 既是攻击列最后一个 DWORD，也是防御列第一个 DWORD。
    fields = [
        (0x14818, "15i", "inspection portrait drop", scene["inspect_drop_y"]),
        (0x2B294, "3I", "field overview marker colors", scene["overview_side_colors"]),
        (0x27674, "120B", "spell flash DAC", sum(read("fdps_interface")["spell_flash_dac"], [])),
        (0x60040, "7i", "terrain attack", [t["attack_percent"] for t in terrain]),
        (0x60058, "7i", "terrain defense", [t["defense_percent"] for t in terrain]),
        (0x1C280, "13i", "turn number x", scene["turn_number_x"]),
        (0x1C2B4, "25B", "field number height", scene["field_number_height"]),
        (0x27668, "12B", "spell 20 boost glyphs", sum(scene["boost_glyphs"], [])),
        (0x146E0, "4I", "field system menu", scene["system_menu_frames"]),
        (0x14700, "4I", "field save menu", scene["save_menu_frames"]),
        (0x1485C, "76i", "field information opening", sum(scene["information_open_y"], [])),
        (0x1498C, "16I", "field information pieces",
         [p[k] for k in ("left", "top", "width", "height") for p in scene["information_pieces"]]),
        (0x149CC, "52i", "field information closing", sum(scene["information_close_y"], [])),
        (0x39DA0, "26I", "revival prices", village["revival_prices"]),
        (0x3107F, "25B", "church glow", village["church_glow_by_class"]),
        (0x310C0, "192B", "village keys for chapters 1–24", list(village_keys)),
        (0x31180, "5I", "item shop commands", shops[0]["command_frames"]),
        (0x311B4, "5I", "weapon shop commands", shops[1]["command_frames"]),
        (0x311C8, "6I", "hidden shop commands", shops[2]["command_frames"]),
        (0x31194, "4I", "church commands", shops[3]["command_frames"]),
        (0x311A4, "4I", "tavern commands", shops[4]["command_frames"]),
        (0x311E0, "10I", "tavern wheel result text", read("fdps_interface")["bonus_message_offsets"]),
    ]
    for address, fmt, label, values in fields:
        original = list(unpack_from("<" + fmt, raw, address))
        if any(type(v) is not int for v in values) or original != values:
            raise ValueError(f"{label} at LE VA {address:#x}: expected {original}, found {values}")
    verify_village_services(raw, shops, load_json(tables.parent / "flows/village_service.json"),
                           read("fdps_village_scene")["growth_fragments"])
    commands = verify_field_commands(raw, fixups, load_json(tables.parent / "flows/field_command.json"))
    verify_ai_revival(raw, load_json(tables.parent / "flows/field_turn.json"),
                      load_json(tables / "fdps_interface.json")["round_clips"]["recovery"])
    verify_field_items(raw, load_json(tables.parent / "flows/field_item.json"), read("fdps_interface")["spell_hit_saf_alias"])
    campaign = load_json(tables.parent / "flows/campaign.json")
    verify_chapter_entries(raw, campaign, scene["save_images"])
    scene_scripts = read("fdps_opening")
    focus_sites = (0x20edb, 0x20f1e, 0x20f5e, 0x20f9e, 0x20fd4, 0x21014, 0x2105e, 0x2109e, 0x210e8, 0x21124,
                   0x2116e, 0x211a4, 0x211e4, 0x21224, 0x21273, 0x212b4, 0x212f4, 0x21334, 0x2137e, 0x213b4,
                   0x213f4, 0x21434, 0x21474, 0x214be, 0x214f4, 0x21534, 0x21574, 0x215b4, 0x215f4, 0x21634)
    for stage, (site, slot) in enumerate(zip_strict(focus_sites, scene_scripts["chapter_focus_slots"])):
        if raw[site:site + 2] != bytes((0x6a, slot)) or call_target(raw, site + 2) != 0x2da50:
            raise ValueError(f"chapter {stage} focus slot differs from FDPS.EXE at {site:#x}")
    routes = scene_scripts["victory_scripts"]
    verify_victory_routes(raw, campaign, routes)
    verify_fallen_and_duels(raw, campaign)
    verify_deployments(raw, load_json(tables.parent / "flows/deployment.json"))
    return len(fields), commands, len(routes)


def verify_layer_flags(layers, attributes):
    """sub_2C330 的两个待覆盖分支分别要求 ATTR 低三位为 1 或最高位置位。"""
    records = cells = 0
    for name, layer in layers.items():
        table = attributes[f"FIELD2.VFS/ATTR{name[-7:-4]}.DAT"]
        count, = unpack_from("<H", table, 7)
        width, height = unpack_from("<HH", layer, 7)
        if not count or len(table) < 17 + 4 * count or len(layer) < 11 + 2 * width * height:
            raise ValueError(f"truncated layer or attributes for {name}")
        # 检查整张表，包含开门、开箱和剧本换格后才有机会读到的图块。
        for tile in range(count):
            flags = table[17 + tile * 4]
            if flags & 0x80 or flags & 7 == 1:
                raise ValueError(f"check sub_2C330 coverage for {name} tile {tile}, flags {flags:#x}")
        if any(i >= count for i in unpack_from(f"<{width * height}H", layer, 11)):
            raise ValueError(f"tile outside attribute table for {name}")
        records += count
        cells += width * height
    print(f"{len(layers)} layers, {cells} cells, {records} attributes: none select 0x2c52e or 0x2c579")


def verify_ray_limits(layers, items):
    # 上下限取自 MPL 标记。只对第一层地图内起点、合法道具和轴向相邻选格作结论。
    if any(bytes(layer[:4]) != b"MPL\0" for layer in layers.values()):
        raise ValueError("unexpected MPL signature")
    rays = {i: items[i*23 + 16] - 16 for i in range(len(items) // 23)
            if items[i*23 + 13] == 30 and items[i*23 + 16] > 16}
    if len(items) != 251 * 23 or rays != {99: 14, 199: 14}:
        raise ValueError("unexpected AI ray ranges")
    grids = [unpack_from("<HH", layer, 7) for name, layer in layers.items() if name.endswith("0.MPL")]
    limits = unpack_from("<hh", b"MPL\0")
    reach = [max(axis) - 1 + max(rays.values()) for axis in zip(*grids)]
    if len(reach) != 2 or any(pos >= bound for pos, bound in zip(reach, limits)):
        raise ValueError("recheck upper AI ray branches")
    print(f"{len(grids)} base layers: AI ray maxima {reach}, MPL bounds {limits}, "
          "in-map origins cannot reach 0x27407 or 0x2742f")


def verify_target_types(items, spells):
    # sub_252B0 @0x25496、sub_27C20 @0x27dda 将表中目标类型传给 sub_11E50。
    # 只约束表内的有效编号，不能据此推断其他调用点的参数。
    if len(items) != 251 * 23 or len(spells) != 40 * 7:
        raise ValueError("unexpected item or spell table size")
    if 2 in items[21::23] or 2 in spells[6::7]:
        raise ValueError("recheck target type 2 in sub_11E50")
    if set(items[13::23]) & {25, 28}:
        raise ValueError("recheck second item selection at 0x25602")
    print("251 items and 40 spells: none target type 2 at 0x1206c, no item effect 25 or 28 at 0x25602")


def verify_field_grids(install, events):
    identity = load_json(ROOT / "docs/fdps/reference-identity.json")["installation"]
    for name in ("FIELD.VFS", "FIELD1.VFS", "FIELD2.VFS", "MISC.VFS"):
        if hashlib.sha256((install / name).read_bytes()).hexdigest() != identity[name]["sha256"]:
            raise ValueError(f"{name} differs from the original installation")
    maps = dict(iter_resources(install / "FIELD.VFS", ".DAT"))
    details = dict(iter_resources(install / "FIELD1.VFS", ".DTL"))
    layers = dict(iter_resources(install / "FIELD1.VFS", ".MPL"))
    attributes = dict(iter_resources(install / "FIELD2.VFS", ".DAT"))
    verify_layer_flags(layers, attributes)
    misc = dict(iter_resources(install / "MISC.VFS", ".DAT"))
    verify_ray_limits(layers, misc["MISC.VFS/ITEM.DAT"])
    verify_target_types(misc["MISC.VFS/ITEM.DAT"], misc["MISC.VFS/MAGICDAT.DAT"])
    expected = set()
    for group in ("arrivals", "arrival_strategies", "arrival_scripts", "arrival_departures", "landing_events"):
        for row in events[group]:
            key = (row["stage"], row["event"], row.get("mode", 0))
            if key in expected:
                raise ValueError(f"duplicate arrival binding {key} in {group}")
            expected.add(key)
    observed = set()
    cells = event_cells = 0
    rewards = [0, 0]
    mode_one = []
    # sub_2E030：分别按 MPL、DTL 行宽取格；开箱和门的属性位优先于事件号。
    for stage in range(30):
        metadata = maps[f"FIELD.VFS/MAP{stage:02}.DAT"]
        detail = details[f"FIELD1.VFS/M{stage:02}.DTL"]
        layer = layers[f"FIELD1.VFS/M{stage:02}0.MPL"]
        attribute = attributes[f"FIELD2.VFS/ATTR{stage:02}0.DAT"]
        width, height = unpack_from("<HH", layer, 7)
        detail_width, detail_height = unpack_from("<HH", detail, 7)
        if width > detail_width or height > detail_height:
            raise ValueError(f"detail grid does not cover stage {stage}")
        cells += width * height
        for y in range(height):
            for x in range(width):
                index = detail[16 + y * detail_width + x]
                tile, = unpack_from("<H", layer, 11 + 2 * (y * width + x))
                terrain = attribute[17 + 4 * tile] & 0x60
                if terrain in (0x20, 0x40):
                    # 0 号箱有效。特殊档才把该三字节记录改为类型 2。
                    if index >= 16 or metadata[83 + 3 * index] not in (0, 1):
                        raise ValueError(f"unexpected reward in MAP{stage:02} at ({x},{y})")
                    rewards[metadata[83 + 3 * index]] += 1
                if not index or terrain:
                    continue
                event, mode = unpack_from("BB", metadata, 49 + 2 * index)
                if event == 255:
                    continue
                observed.add((stage, event, mode))
                event_cells += 1
                if mode == 1:
                    mode_one.append(f"MAP{stage:02}/{event}@({x},{y})")
    if rewards != [130, 28]:
        raise ValueError(f"unexpected item and funds chest counts {rewards}")
    print(f"{sum(rewards)} chest cells: {rewards[0]} item, {rewards[1]} funds, no event rewards")
    if observed != expected:
        raise ValueError(f"field arrival bindings differ: missing {sorted(observed - expected)}, "
                         f"absent from maps {sorted(expected - observed)}")
    print(f"30 field maps, {cells} cells, {event_cells} event cells and {len(observed)} bindings match; "
          f"mode 1: {', '.join(mode_one)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--tables-dir", type=Path, default=ROOT / "data/static/fdps/tables")
    parser.add_argument("--field-grids", action="store_true", help="check arrival bindings against the original installation grids")
    args = parser.parse_args()
    try:
        tables, commands, routes = verify(args.executable, args.tables_dir)
        if args.field_grids:
            verify_field_grids(args.executable.parent, load_json(args.tables_dir / "fdps_turn_events.json"))
    except (OSError, KeyError, ValueError) as error:
        parser.exit(1, f"FDPS reference check failed: {error}\n")
    print(f"FDPS.EXE: {tables} table projections, {commands} field command dialogues, 3 conditional field items, 8 attack effect graphs, earthquake sound and camera loops, spell 11 film, white fade and hit SAF, player duel backdrops and ray selection, spell 33 map overlay and healing order, 30 chapter entries and focus slots, "
          f"30 recruitment and deployment sequences, the title demo, the mode 11 revival, 3 room outcomes, the ICON14 ray, {routes} victory routes, "
          "3 slot images, 5 shop dialogues, 24 village key rows, member inspection, purchases, refunds, sales, full and empty bags, "
          "promotion candidates, cancellation, 3 growth pages, equipment, item transfer and the tavern service branches match")


if __name__ == "__main__":
    main()
