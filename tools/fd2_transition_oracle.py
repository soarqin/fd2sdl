"""B5准备页／酒店的原版资源及整容器模型，不运行窗口或SDL代码。

依据field_town_prepare_execute @0x26152（原sub_26152）、field_town_view_render
@0x265ec（原sub_265EC）、field_hotel_menu_execute @0x29300（原field_manual_slot_dispatch）、
field_manual_slot_rows_draw @0x29ab2（原sub_29AB2）及field_manual_slot_picker @0x29bcb（原登记同名）。
受控五人夹具直接拼接原档完整记录，不能当自然首关／literal unit1证据。
"""
import hashlib
import struct
from typing import NamedTuple

from PIL import Image

from audit_fdicon_opaque_zero import audit_fdicon
from fd2_item_list_oracle import START_SHA256, raw_icon
from original_reference import stage0_executable_sha256
from fd2_magic_list_oracle import glyphs
from fd2_reward_oracle import common_tokens
from fd2_opening_oracle import build_pages
from rebuild_fd2_analysis import parse_le, parse_objects, build_relbase_image
from dump_fd2_fixup_table import collect_internal_offset_fixups
from run_original_comparison import archive_entry, decode_image
from run_original_end_turn import META, STRIDE, decode_lmi
from run_original_player import sheet_frame, exact_tile
from run_original_battle_menu import match_indexed
from fd2_save_checks import decode_save

FILE_SIZE = 0x59cb
SLOT_BASE, SLOT_STRIDE, ROSTER_SIZE = 0x312b, 0xa28, 0xa00
NO_TOWN = frozenset((22, 23, 24, 27, 28, 29))
TOWN_CITIES = {1: 0, 2: 2, 3: 0, 4: 0, 5: 2, 6: 2, 7: 0, 8: 0, 9: 2, 10: 2,
               11: 1, 12: 1, 13: 1, 14: 1, 15: 1, 16: 1, 17: 1, 18: 2, 19: 1, 20: 1, 21: 1, 25: 0, 26: 0}


class EntrySpec(NamedTuple):
    capacity: tuple
    groups: tuple
    npcs: int
    size: tuple
    fragments: int
    pages: int
    scripts: str


# FDFIELD 的玩家席位数与实际人数分开。按原脚本顺序列出追加组，预期对话页数来自 FDTXT。
ENTRY_SPECS = {
    1: EntrySpec((5, 40), (1, 2), 16, (27, 21), 4, 25, "9..12"),
    2: EntrySpec((6, 40), (1,), 9, (18, 26), 4, 15, "17..19"),
    3: EntrySpec((7, 40), (1,), 17, (20, 20), 2, 9, "20"),
    4: EntrySpec((7, 50), (0, 1), 35, (39, 23), 3, 15, "22,21"),
    5: EntrySpec((8, 40), (0,), 25, (20, 26), 1, 21, "none"),
    6: EntrySpec((9, 40), (1,), 25, (30, 33), 2, 9, "28,29"),
    7: EntrySpec((10, 60), (0,), 19, (29, 45), 2, 20, "31,32"),
    8: EntrySpec((11, 60), (0,), 23, (25, 36), 2, 11, "35"),
    9: EntrySpec((11, 60), (0,), 42, (31, 45), 1, 20, "none"),
    10: EntrySpec((13, 40), (0, 1), 26, (35, 45), 3, 29, "38,39"),
    11: EntrySpec((14, 60), (1,), 11, (28, 50), 1, 13, "40,41"),
    12: EntrySpec((15, 70), (0,), 44, (40, 25), 1, 7, "none"),
    13: EntrySpec((16, 70), (0,), 51, (40, 40), 1, 4, "none"),
    14: EntrySpec((16, 80), (0,), 58, (50, 50), 6, 16, "48"),
    15: EntrySpec((16, 60), (0,), 60, (40, 40), 1, 21, "none"),
    16: EntrySpec((16, 60), (0,), 36, (46, 45), 1, 16, "none"),
    17: EntrySpec((16, 70), (0,), 37, (50, 25), 3, 30, "54,55"),
    18: EntrySpec((16, 70), (0,), 48, (25, 40), 1, 10, "none"),
    19: EntrySpec((16, 70), (0,), 67, (40, 40), 1, 19, "none"),
    20: EntrySpec((16, 80), (0,), 59, (41, 40), 1, 21, "none"),
    21: EntrySpec((16, 70), (0,), 50, (45, 50), 1, 15, "67"),
    22: EntrySpec((16, 70), (0, 1), 26, (41, 40), 5, 41, "68..70"),
    23: EntrySpec((16, 70), (1,), 4, (41, 37), 2, 18, "none"),
    24: EntrySpec((16, 70), (0,), 46, (25, 53), 3, 25, "none"),
    25: EntrySpec((16, 70), (0,), 41, (31, 47), 1, 11, "76"),
    26: EntrySpec((16, 80), (0,), 47, (31, 57), 8, 19, "76,81"),
    27: EntrySpec((20, 60), (6, 7), 14, (48, 26), 1, 9, "85 x 3"),
    28: EntrySpec((20, 76), (8,), 56, (31, 64), 9, 22, "86"),
    29: EntrySpec((20, 70), (0,), 7, (45, 40), 3, 29, "87"),
}
DEPLOYMENT_COUNTS = {15: (17,), 16: (17, 18), 17: (18, 19), 18: (20, 21), 19: (22,), 20: (23, 24),
                     21: (24, 25), 22: (25, 26), 23: (25, 27), 24: (25, 27), 25: (27, 29),
                     26: (27, 30), 27: (30,), 28: (30,), 29: (30,)}


def entry_spec(stage, roster_ids):
    spec = ENTRY_SPECS[stage]
    if stage == 16 and 18 not in roster_ids:
        return spec._replace(groups=(0, 1), npcs=37)
    return spec


def initial_spec(state):
    return entry_spec(state["stage"], state["roster"][8:state["count"]*STRIDE:STRIDE])


LATE_SAVE_SHA256 = "2efc678871b8b019023f7a22758f6afd78a2aab2ad352a6a4a22a4c7ab15d2eb"


def _checksum(data):
    if len(data) != FILE_SIZE:
        raise ValueError("B5完整存档长度非法")
    result = bytearray(data)
    result[-4:] = sum(result[:-4]).to_bytes(4, "little")
    return bytes(result)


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
    return _checksum(changed)


def derive_prepare_fixture(original):
    """START四人＋原FD2 roster raw5的晋升角色1(unit51)，全部80B保留。"""
    start_path, late_path = original / "START.SAV", original / "FD2.SAV"
    encrypted, late_encrypted = start_path.read_bytes(), late_path.read_bytes()
    if (hashlib.sha256(encrypted).hexdigest() != START_SHA256 or
            hashlib.sha256(late_encrypted).hexdigest() != LATE_SAVE_SHA256):
        raise ValueError("受控五人准备需已确认的完整START及原FD2存档，不能用ctor补记录")
    source, late = decode_save(start_path), decode_save(late_path)
    if source[META + 9] != 4 or late[META + 9] != 31:
        raise ValueError("原版独立roster条数与受控来源不符")
    roster = bytearray(source[0x8a3:0x12a3])
    if [(roster[i * STRIDE + 7], roster[i * STRIDE + 8]) for i in range(4)] != [(0, 0), (9, 9), (4, 4), (30, 30)]:
        raise ValueError("START四人完整身份与来源不符")
    extra_start = 0x8a3 + 5 * STRIDE
    extra = late[extra_start:extra_start + STRIDE]
    if (extra[7], extra[8], extra[0x21], extra[5]) != (51, 1, 27, 0):
        raise ValueError("补充记录不是原档角色1的已确认晋升形态")
    roster[4 * STRIDE:5 * STRIDE] = extra
    state = {"stage": 1, "count": 5, "roster": bytes(roster),
             "resource": struct.unpack_from("<I", source, META + 10)[0],
             "options": bytes(source[META + i] for i in (15, 14, 16, 17))}
    changed = write_manual_slot(source, state, 0)
    encoded = bytes(a ^ b ^ c for a, b, c in zip(encrypted, source, changed))
    patches = lambda a, b: [{"offset": i, "before": x, "after": y}
                            for i, (x, y) in enumerate(zip(a, b)) if x != y]
    manifest = {"scenario": "prepare-controlled", "controlled_fixture": True,
        "natural_stage0_completion": False, "literal_unit1_created": False,
        "source_sha256": START_SHA256, "supplement_sha256": LATE_SAVE_SHA256,
        "supplement_span": [extra_start, extra_start + STRIDE],
        "supplement_identity": {"unit_id": 51, "text_id": 1, "level": 27},
        "source_records": "START roster0..3 and FD2 roster5, each complete80B; no SDL ctor",
        "source_plain_sha256": hashlib.sha256(source).hexdigest(),
        "derived_sha256": hashlib.sha256(encoded).hexdigest(),
        "derived_plain_sha256": hashlib.sha256(changed).hexdigest(),
        "plaintext_patches": patches(source, changed), "encrypted_patches": patches(encrypted, encoded),
        "scope": "manual slot0 full roster/meta0..9 and checksum only; active/other slots untouched"}
    return encoded, changed, state, manifest


def _sheet_member(sheet, index):
    if len(sheet) < 6 or sheet[:4] != b"LMI1":
        raise ValueError("酒店LMI目录非法")
    count = struct.unpack_from("<H", sheet, 4)[0]
    if not 0 <= index < count or 6 + 4 * count > len(sheet):
        raise ValueError("酒店资源帧越界")
    start = struct.unpack_from("<I", sheet, 6 + 4 * index)[0]
    end = struct.unpack_from("<I", sheet, 6 + 4 * (index + 1))[0] if index + 1 < count else len(sheet)
    if not 6 + 4 * count <= start < end <= len(sheet):
        raise ValueError("酒店资源span非法")
    return sheet[start:end]


def _text(canvas, font, tokens, x, y, foreground, *, value=None, background=None):
    for token in tokens:
        if token == -1:
            return
        expanded = [int(digit) for digit in str(value)] if token == -6 and value is not None else [token]
        if any(g < 0 or (g + 1) * 32 > len(font) for g in expanded):
            raise ValueError("准备页字段含未确认control或坏字模")
        for identity in expanded:
            if x < 1 or y < 0 or x + 16 > canvas.width or y + 17 > canvas.height:
                raise ValueError("准备页文字越界")
            if background is not None:
                canvas.paste(background, (x, y, x + 16, y + 16))
            glyphs(canvas, font, [identity], x, y, foreground)
            x += 16
    raise ValueError("准备页字段缺结束token")


def resources(original, stage=1):
    executable = (original / "FD2.EXE").read_bytes()
    stage0_executable_sha256(executable)
    le = parse_le(executable)
    raw = build_relbase_image(executable, le, parse_objects(executable, le))
    if bytes(raw[0x4e809:0x4e821]) != bytes.fromhex("558bec8b450848ba1f000000f7e28d158d23000003c25dc3"):
        raise ValueError("stage-1 getter原码不符")
    other = (original / "FDOTHER.DAT").read_bytes()
    palette6 = archive_entry(other, 0)
    if len(palette6) != 768 or max(palette6) > 63:
        raise ValueError("FDOTHER0调色板非法")
    palette = [v << 2 for v in palette6]
    hotel = archive_entry(other, 13)
    if stage in NO_TOWN:
        # 26152 走独立提示 410 和四槽选择，不读取城镇背景或酒店菜单。
        picker = decode_lmi(_sheet_member(hotel, 16))
        if picker.size != (310, 86) or any(224 <= v <= 239 for v in picker.getdata()):
            raise ValueError("unexpected direct save picker")
        picker.putpalette(palette)
        return dict(stage=stage, palette=palette, picker=picker, font=archive_entry(other, 4),
                    text=archive_entry((original / "FDTXT.DAT").read_bytes(), 0))
    if stage not in TOWN_CITIES:
        raise ValueError("未核对该关城镇")
    row = 0x6238d + 31*(stage-1)
    city = raw[row]
    if city != TOWN_CITIES[stage] or raw[0x52405+city] != (11, 61, 62)[city]:
        raise ValueError("未知的城镇类型或背景")
    background = decode_image(archive_entry(other, raw[0x52405+city]))
    panel = decode_lmi(archive_entry(other, 10))
    hotel_background = decode_image(_sheet_member(hotel, 0))
    picker = decode_lmi(_sheet_member(hotel, 16))
    if (background.size, panel.size, hotel_background.size, picker.size) != ((320, 200), (62, 26), (320, 200), (310, 86)):
        raise ValueError("准备页原资源尺寸改变")
    for image in (background, panel, hotel_background, picker):
        image.putpalette(palette)
        if any(224 <= v <= 239 for v in image.getdata()):
            raise ValueError("静态准备页资源新增水DAC索引，必须重核而非忽略")
    commands = [raw_icon(hotel, i, (24, 20), palette) for i in range(3, 11)]
    offset = 6*city
    return {"stage": stage, "palette": palette, "background": background, "panel": panel,
        "hotel_background": hotel_background, "picker": picker, "commands": commands,
        "text": archive_entry((original / "FDTXT.DAT").read_bytes(), 0),
        "font": archive_entry(other, 4), "town_xy": list(zip(raw[0x52363+offset:0x52368+offset],
                                                           raw[0x52375+offset:0x5237a+offset])),
        "stage_row": bytes(raw[row:row+31])}


def picker_image(assets, plain, selected):
    if len(plain) != FILE_SIZE or not 0 <= selected < 4:
        raise ValueError("四槽绘制参数非法")
    canvas = assets["picker"].copy()
    for index in range(4):
        foreground = 201 if selected == index else 205
        y = 7 + index * 19
        _text(canvas, assets["font"], common_tokens(assets["text"], 549), 5, y, foreground, value=index + 1)
        stage = plain[SLOT_BASE + index * SLOT_STRIDE + ROSTER_SIZE]
        if stage == 255:
            _text(canvas, assets["font"], common_tokens(assets["text"], 514), 83, y, foreground)
        elif 0 <= stage <= 29:
            # START原档其它两槽是stage6，不能为了校准slot0把它们清空。
            # 29ab2按stage直接索引公共标签；这里预检每个实际字模/终止符。
            _text(canvas, assets["font"], common_tokens(assets["text"], 514 + stage), 35, y, foreground)
            _text(canvas, assets["font"], common_tokens(assets["text"], 550 + stage), 125, y, foreground)
        else:
            raise ValueError("四槽stage不在已确认0..29标签或空槽范围")
    return canvas


def town_images(original, assets, state, selected):
    if state["stage"] not in TOWN_CITIES or state["stage"] != assets["stage"] or not 0 <= selected < 5:
        raise ValueError("城镇资源与关卡或选项不符")
    icons = (original / "FDICON.B24").read_bytes()
    if audit_fdicon(icons)["opaque_zero_pixels"]:
        raise ValueError("FDICON出现opaque0，不能用非零mask")
    identity = state["roster"][7]
    views = []
    for phase in (0, 1, 2):
        view = assets["background"].crop((0, 0, 312, 192))
        view.putpalette(assets["palette"])
        view.paste(assets["panel"], (244, 162))
        _text(view, assets["font"], common_tokens(assets["text"], 495 + selected), 252, 168, 205, background=74)
        marker = sheet_frame(icons, identity * 12 + phase)
        view.paste(marker, assets["town_xy"][selected], marker.point(lambda v: 255 if v else 0, mode="L"))
        views.append(view)
    return views


def picker_match(frame, expected):
    found = exact_tile(frame, expected, (5, 112))
    return {"kind": "manual_slot_picker", "position": [5, 112], "size": [310, 86],
            "checked_pixels": 26660, "opaque_black_included": True, **found} if found else None


def hotel_menu_match(frame, assets, selected):
    if not 0 <= selected < 4:
        raise ValueError("酒店菜单索引非法")
    matches = [match_indexed(frame, assets["commands"][2 * i + (i == selected)], (201 + 26 * i, 169)) for i in range(4)]
    background = exact_tile(frame, assets["hotel_background"].crop((220, 8, 316, 88)), (220, 8))
    return {"kind": "hotel_menu", "selected": selected, "matches": matches,
            "background_roi": [220, 8, 96, 80]} if background and all(row["ok"] for row in matches) else None


def direct_save_notice(original, assets):
    # 26152 的 410 从 VGA 693540 开始，比 513、658 的 693535 靠右五个像素。
    return notice_resources(original, assets, 410, portrait=75, origin=(100, 119))


def notice_resources(original, assets, fragment, *, portrait=129, origin=(12, 119)):
    canvas = Image.new("P", (320, 200), 0)
    canvas.putpalette(assets["palette"])
    _text(canvas, assets["font"], common_tokens(assets["text"], fragment), *origin, 205, background=74)
    entry = archive_entry((original / "DATO.DAT").read_bytes(), portrait)
    images = []
    for index in (0, 3):
        start = struct.unpack_from("<I", entry, 4 * index)[0]
        end = struct.unpack_from("<I", entry, 4 * (index + 1))[0] if index < 3 else len(entry)
        image = decode_lmi(entry[start:end])
        if image.size != (80, 80): raise ValueError("B5 notice portrait尺寸改变")
        if portrait == 75:
            from PIL import ImageOps
            image = ImageOps.mirror(image)
        image.putpalette(assets["palette"])
        images.append(image)
    return {"fragment": fragment, "text": canvas, "portraits": images,
            "portrait_position": (107, 5) if portrait == 129 else (8, 115),
            "portrait_id": portrait, "text_origin": list(origin)}


def notice_match(frame, notice, assets):
    text = match_indexed(frame, notice["text"], (0, 0))
    border = match_indexed(frame, assets["dialog_top"], (5, 112))
    portrait = next(({"frame": index * 3, **found} for index, image in enumerate(notice["portraits"])
        if (found := exact_tile(frame, image, notice["portrait_position"]))), None)
    return {"kind": "prepare_notice", "fragment": notice["fragment"], "text": text,
            "portrait": portrait, "border": border, "text_origin": notice["text_origin"]} if text["ok"] and border["ok"] and portrait else None


def measurement_step(stage, origin, distance=1):
    # 第 6 关开在底行，第 7 关向左后没有可供重启测量的相邻空格。
    x, y = origin
    if stage == 12:
        return "DOWN", (x, y+distance)
    if stage == 21:
        return "UP", (x, y-2*distance)
    if stage in (17, 18, 24):
        return "RIGHT", (x+distance, y)
    return ("UP", (x, y-distance)) if stage in (6, 7, 14, 16, 23, 25, 26, 28, 29) else ("LEFT", (x-distance, y))


def entry_overlays(icons, assets, geometry, *, crossing=False):
    """11cac 先绘光标再绘角色。下格头部占到上格末六行，逐相位合成后整块匹配。"""
    from run_original_player import sheet_frame, sprite_cursor
    x, y = geometry["first_focus_world"]
    visible = {tuple(actor["position"]): actor for actor in geometry["actors"] if not actor["hidden"]}
    _, target = measurement_step(geometry["stage"], (x, y))
    if not crossing and target in visible:
        raise ValueError("occupied measurement cell")

    def lower(column, row):
        actor = visible.get((column, row+1))
        if actor:
            offset = actor["unit_id"]*12+actor["direction"]*3
            for phase in range(3):
                yield sheet_frame(icons, offset+phase)

    initial_frames = assets["leader_cursors"]
    leader = visible.get((x, y))
    if leader and leader["unit_id"]:
        initial_frames = [sprite_cursor(assets, sheet_frame(icons, leader["unit_id"]*12+i), below=False)
                          for i in range(12)]
    leaders = []
    for sprite in lower(x, y):
        for initial in initial_frames[:3]:
            combined = initial.copy()
            combined.paste(sprite, (0, 24), sprite.point(lambda v: 255 if v else 0, mode="L"))
            leaders.append(combined)
    cursor = [(i, sprite_cursor(assets, sprite, below=True)) for i, sprite in enumerate(lower(*target))]
    if geometry["stage"] == 18 and target == (11, 36):
        # 原版初次右移后地形板从 y=161 盖住下邻末 5 行，保留 y=124..160 全部可见部分。
        cursor = [(phase, sprite.crop((0, 0, 24, 37))) for phase, sprite in cursor]
    result = dict(assets, leader_cursors=leaders or initial_frames, entry_cursor=cursor)
    if geometry["stage"] == 21 and not crossing:
        if visible.get((x, y-1), {}).get("raw_actor") != 5:
            raise ValueError("missing intermediate companion")
        through = dict(geometry, first_focus_world=[x, y-1])
        result["crossing"] = (entry_overlays(icons, assets, through, crossing=True), through)
    return result


def entry_browse(frame, assets, expected):
    from run_original_end_turn import browse_anywhere
    found = browse_anywhere(frame, assets, leader=True)
    if not found or any(match_indexed(frame, assets["dialog_top"], at)["ok"] for at in ((5, 2), (5, 112))):
        return None
    screen = found["focus_screen"]
    world = expected["first_focus_world"]
    camera = [world[i] - (screen[i] - 4) // 24 for i in range(2)]
    stage = expected["stage"]
    width, height = ENTRY_SPECS[stage].size
    if not 0 <= camera[0] <= width-13 or not 0 <= camera[1] <= height-8:
        return None
    if stage >= 2 and camera != expected["camera"]:
        return None
    scripts = ENTRY_SPECS[stage].scripts
    return dict(found, kind=f"stage{stage}_first_browse", inferred_camera=camera, leader_world=world,
                geometry_source=f"strict LE script{scripts} + original stage{stage} placement")


def deployment_keys(state):
    """2af28/2b439：为指定同伴留最后一席。Enter 自动向右，跳过未选者时只按右。"""
    if state["count"] <= ENTRY_SPECS[state["stage"]].capacity[0]:
        return []
    stage = state["stage"]
    if state["count"] not in DEPLOYMENT_COUNTS.get(stage, ()):
        raise ValueError("unsupported deployment choice")
    # FDICON 按编号去重，而 2b4fb 按槽取图。重复角色不能用正常名单的图标模板作判据。
    if stage >= 21 and len(set(state["roster"][7:state["count"]*STRIDE:STRIDE])) != state["count"]:
        raise ValueError("duplicate deployment icon")
    ids = state["roster"][STRIDE+8:state["count"]*STRIDE:STRIDE]
    required = 9 if stage > 25 else {16: 18, 17: 9, 18: 16, 19: 9, 20: 21, 21: 24, 22: 24, 25: 29}.get(stage)
    if stage == 25 and 9 not in ids[:14]:
        raise ValueError("missing second mandatory companion")
    if required is not None and required not in ids and stage != 16:
        raise ValueError("required companion missing")
    before_last = ENTRY_SPECS[stage].capacity[0]-2
    skip = max(0, ids.index(required)-before_last) if required is not None and required in ids else 0
    return ["ENTER"]*before_last + ["RIGHT"]*skip + ["ENTER"]


def deployed_state(state, keys):
    """2b777 先按选择稳定分组，2b843 将指定同伴前移。保留未用尾和旅馆原档。"""
    stage, roster, count = state["stage"], state["roster"], state["count"]
    if keys != deployment_keys(state) or len(roster) != ROSTER_SIZE:
        raise ValueError("inconsistent deployment")
    rows = [roster[i*STRIDE:(i+1)*STRIDE] for i in range(count)]
    chosen = {i+1 for i, key in enumerate(keys) if key == "ENTER"}
    order = sorted(range(1, count), key=lambda i: i not in chosen)
    mandatory = {17: [9], 19: [9], 20: [21], 21: [24], 22: [24], 25: [9, 29]}
    for front in ([9] if stage > 25 else mandatory.get(stage, ())):
        index = next(i for i in order if rows[i][8] == front)
        order.remove(index)
        order.insert(0, index)
    return dict(state, roster=rows[0]+b"".join(rows[i] for i in order)+roster[count*STRIDE:])


def selection_templates(original, assets, state):
    keys = deployment_keys(state)
    if not keys:
        return []
    from run_original_player import sheet_frame
    other = (original/"FDOTHER.DAT").read_bytes()
    sheet = archive_entry(other, 5)
    label = decode_image(_sheet_member(sheet, 137))
    cursor = sheet_frame(archive_entry(other, 1), 0)
    icons = (original/"FDICON.B24").read_bytes()
    ids = state["roster"][STRIDE+7:state["count"]*STRIDE:STRIDE]
    if label.size != (86, 86) or cursor.size != (24, 24) or len(ids) != state["count"]-1:
        raise ValueError("unexpected deployment resources")

    def blit(canvas, part, x, y):
        canvas.paste(part, (x, y), part.point(lambda v: 255 if v else 0, "L"))

    templates = []
    selected = set()
    capacity = ENTRY_SPECS[state["stage"]].capacity[0]-1
    for position, key in enumerate(keys):
        chosen = len(selected)
        page = Image.new("P", (320, 200))
        page.putpalette(assets["palette"])
        blit(page, label, 5, 7)
        for y, base, value in ((35, 31, capacity), (73, 42, capacity-chosen)):
            for i, digit in enumerate(f"{value:02d}"):
                blit(page, decode_image(_sheet_member(sheet, base+int(digit))), 61+i*6, y)
        blit(page, cursor, 23+28*(position % 10), 104+30*(position//10))
        phases = []
        for phase in range(3):
            frame = page.copy()
            for i, unit_id in enumerate(ids):
                sprite = sheet_frame(icons, unit_id*12+phase)
                if i not in selected:
                    sprite = sprite.point([0]+[24+(v & 7) for v in range(1, 256)])
                blit(frame, sprite, 23+28*(i % 10), 100+30*(i//10)+(3 if i in selected else 0))
            phases.append(frame)
        templates.append(dict(key=key, chosen=chosen, phases=phases, remaining=capacity-chosen))
        if key == "ENTER":
            selected.add(position)
    return templates


def selection_match(frame, templates, position):
    chosen = templates[position]["chosen"]
    for phase, template in enumerate(templates[position]["phases"]):
        match = match_indexed(frame, template, (0, 0))
        if match["ok"]:
            return dict(kind="deployment_selection", chosen=chosen, remaining=templates[position]["remaining"],
                        phase=phase, match=match)
    return None


def deployment_slots(state):
    """1088d 先查出阵上限。第 13 关前，槽 6 仅给成员 2，跳过时不消耗名册和落点。"""
    stage, count, roster = state["stage"], state["count"], state["roster"]
    slots = ENTRY_SPECS[stage].capacity[0]
    if (not 0 < count <= ROSTER_SIZE//STRIDE or len(roster) < count*STRIDE or
            count != slots and (stage, count) not in ((3, 6), (7, 9), (14, 15)) and
            count not in DEPLOYMENT_COUNTS.get(stage, ())):
        raise ValueError("缺少完整的入场队员记录")
    result = []
    actor = 0
    for raw in range(slots):
        if actor >= count or (stage < 13 and raw == 6 and roster[actor*STRIDE+8] != 2):
            result.append(None)
        else:
            result.append(actor)
            actor += 1
    return result


def entry_cache_classes(state, actors):
    """1088d 只为实际出阵者追加图像，保留空槽的零值。10010 读活动档另行重建全部槽。"""
    slots = deployment_slots(state)
    seen = {}
    return tuple(0 if i < len(slots) and slots[i] is None else
                 seen.setdefault(actor["unit_id"], len(seen)) for i, actor in enumerate(actors))


def entry_initialized_records(original, state, geometry, *, image=None):
    """1088d/10c50确切写集；新NPC malloc洞不伪造为0或源档值。"""
    from fd2_item_list_oracle import item_table
    from run_original_item_list import drop_derived
    data = (original / "FD2.EXE").read_bytes()
    stage0_executable_sha256(data)
    le = parse_le(data); raw = build_relbase_image(data, le, parse_objects(data, le))
    table, _ = item_table(original / "FD2.EXE")
    field = (original/"FDFIELD.DAT").read_bytes()
    stage, party = state["stage"], state["count"]
    metadata = archive_entry(field, 3*stage+1)
    templates = [metadata[131 + 26 * i:131 + 26 * (i + 1)] for i in range(40)
                 if metadata[131 + 26 * i + 21] in (1, 2)]
    if stage >= 2:
        from verify_fd2_opening_records import checked_templates
        spec = initial_spec(state)
        indices = [i for group in spec.groups for i in range(metadata[2]) if metadata[131+26*i+21] == group]
        if len(indices) != spec.npcs or image is None:
            raise ValueError("缺少原版模板或已验证的重定位镜像")
        actors = checked_templates(image, metadata, archive_entry(field, 3*stage+2), indices)
    result = []
    deployed = deployment_slots(state)
    for index, actor in enumerate(geometry["actors"]):
        member = deployed[index] if index < len(deployed) else None
        unit = (bytearray(state["roster"][member*STRIDE:(member+1)*STRIDE])
                if member is not None else bytearray(STRIDE))
        known = bytearray([1] * 80)
        known[2] = 0  # SDL按unit_id索引；native为本轮FDICON cache class。
        unit[:2] = bytes(actor["position"]); unit[3:5] = b"\0\0"
        if member is None and index < metadata[1]:
            # 1088d 未出阵的槽只置退场位，1366a 仍按脚本改坐标，不做装备派生。
            unit[5] = 1
            result.append((bytes(unit), bytes([1])*STRIDE))
            continue
        if member is not None:
            unit[6] = 2; unit[0x31] = 255; unit[0x22:0x28] = bytes(6)
        elif stage >= 2:
            trial, omitted = actors[index-metadata[1]]
            unit[5:] = trial["record"][5:]
            for offset in omitted:
                known[offset] = 0
        else:
            row = templates[index - 5]; identity, level = row[1], row[4]
            if not 68 <= identity <= 135: raise ValueError("本entry只已核敌军基础表构造NPC")
            base = raw[0x61af9 + 10 * (identity - 68):0x61af9 + 10 * (identity - 67)]
            unit[5:10] = bytes((0, row[0], identity, identity, 0))
            if row[5] == 255:
                unit[0x0a:0x0d] = bytes((0x40, row[6], 0x80)); known[0x0d] = 0
            else: unit[0x0a:0x0e] = bytes((0x40, row[5], 0x40, row[6]))
            for slot in range(6): unit[0x0e + 2 * slot:0x10 + 2 * slot] = bytes((0x80 if row[7 + slot] == 255 else 0, row[7 + slot]))
            unit[0x1a:0x1f] = row[13:17] + bytes(1)
            unit[0x1f:0x22] = bytes((base[0], base[1], level))
            known[0x28:0x31] = bytes(9)
            unit[0x31:0x34] = row[22:25]; unit[0x34:0x37] = row[17:20]
            struct.pack_into("<H", unit, 0x37, base[5] * level)
            struct.pack_into("<H", unit, 0x39, base[6] * level)
            unit[0x3b:0x3e] = bytes((base[8], 0 if row[0] == 2 else 255, row[2]))
            struct.pack_into("<H", unit, 0x3e, base[7] * level)
            hp, mp = struct.unpack_from("<H", base, 2)[0] * level, base[4] * level
            struct.pack_into("<4H", unit, 0x40, hp, hp, mp, mp)
        if stage == 9 and index in (50, 51):
            unit[38] = 100
        struct.pack_into("<4H", unit, 0x48, *drop_derived(unit, table))
        result.append((bytes(unit), bytes(known)))
    return result


def check_entry_measurement(measured, before, state, expected, first, metadata_prefix, initialized):
    from run_original_end_turn import UNITS
    stage = state["stage"]
    party = state["count"]
    count = ENTRY_SPECS[stage].capacity[0] + initial_spec(state).npcs
    if (measured[META:META+3] != bytes((1, count, stage)) or measured[META+9] != party or
            measured[0] != stage or measured[0x30a3:0x30c3] != bytes(32) or len(initialized) != count or
            [a["raw_actor"] for a in expected["actors"]] != list(range(count))):
        raise AssertionError("入场回合、单位数、地图或特殊格初态不同")
    if measured[0x8a3:0x12a3] != state["roster"]:
        raise AssertionError("entry改写了完整persistent表或未用尾")
    if measured[SLOT_BASE:-4] != before[SLOT_BASE:-4]:
        raise AssertionError("活动Save改写了四槽或未知metadata")
    end = 131 + 26*ENTRY_SPECS[stage].capacity[1]
    if len(metadata_prefix) != end or measured[:end] != metadata_prefix:
        raise AssertionError("入场元数据与原版 FDFIELD 不同")
    if measured[UNITS+count*STRIDE:0x30a3] != before[UNITS+count*STRIDE:0x30a3]:
        raise AssertionError("活动档改写未用单位记录")
    if measured[META + 18:SLOT_BASE] != before[META + 18:SLOT_BASE]:
        raise AssertionError("活动Save改写未知meta尾")
    actors = []
    for expected_actor in expected["actors"]:
        offset = UNITS + expected_actor["raw_actor"] * STRIDE
        record = measured[offset:offset + STRIDE]
        actual = {"raw_actor": expected_actor["raw_actor"], "unit_id": record[7], "text_id": record[8],
            "side": record[6], "position": list(record[:2]), "direction": record[3],
            "hidden": bool(record[5] & 1), "acted": bool(record[5] & 128)}
        if actual != expected_actor:
            raise AssertionError(f"stage{stage} actor{actual['raw_actor']}身份/几何/方向不同")
        wanted, mask = initialized[actual["raw_actor"]]
        if any(flag and a != b for a, b, flag in zip(record, wanted, mask)):
            raise AssertionError(f"stage{stage} actor{actual['raw_actor']}已初始化byte不同")
        actors.append(actual)
    camera = first["inferred_camera"]
    key, cell = measurement_step(stage, expected["first_focus_world"])
    focus = list(cell)
    if (list(measured[META + 3:META + 5]) != camera or list(measured[META + 5:META + 7]) != focus or
            list(measured[META + 7:META + 9]) != [focus[i] - camera[i] for i in range(2)]):
        raise AssertionError(f"Save与WGC推导镜头或{key}测量焦点不一致")
    if (struct.unpack_from("<I", measured, META + 10)[0] != state["resource"] or
            bytes(measured[META + i] for i in (15, 14, 16, 17)) != state["options"]):
        raise AssertionError("entry改变资源/手工配置")
    return {"stage": stage, "turn": 1, "active_count": count, "actors": actors,
            "camera": camera, "first_focus": expected["first_focus_world"], "measuring_focus": focus,
            "complete_persistent_roster_equal": True, "manual_slots_and_unused_active_meta_tails_preserved": True,
            "initialized_actor_bytes_checked": [sum(mask) for _, mask in initialized],
            "metadata_prefix_sha256": hashlib.sha256(metadata_prefix).hexdigest(),
            "native_metadata_heap_tail": {"span": [end, 2211], "compared": False,
                "changed_from_previous_file": sum(a != b for a, b in zip(measured[end:2211], before[end:2211])),
                "reason": f"19df7 copies all2211B; new{end}B resource has no confirmed bytes beyond its allocation"},
            "excluded": f"metadata heap tail{end}..2210; native cache_index; newly allocated NPC constructor holes; full FIGANI/audio/RNG timing"}


def entry_fragments(state):
    if state["stage"] == 26:
        # 原版只统计出战槽 0..15 中有效的物品 100。仓库和候补不会开启片段 3。
        roster = state["roster"]
        has_item = any(not roster[pos] & 128 and roster[pos+1] == 100
                       for raw in range(16) for pos in range(STRIDE*raw+10, STRIDE*raw+26, 2))
        return [0]+([3] if has_item else [])+[4, 5, 6, 7]
    if state["stage"] == 28:
        return [7, 8]
    if state["stage"] == 24:
        return [1, 2]
    if state["stage"] != 14:
        return list(range(ENTRY_SPECS[state["stage"]].fragments))
    return [0, 1, 2] if 12 in state["roster"][8:state["count"]*STRIDE:STRIDE] else [3, 4, 5]


def entry_pages(original, assets, state):
    """32d18 的各关入场片段，-18 按 text_id 而非单位图号解析。"""
    stage = state["stage"]
    spec = initial_spec(state)
    groups, count = spec.groups, spec.capacity[0]+spec.npcs
    metadata = archive_entry((original / "FDFIELD.DAT").read_bytes(), 3*stage+1)
    if metadata[:3] != bytes((stage, *spec.capacity)) or len(metadata) != 131+26*metadata[2]:
        raise ValueError("入场模板与队伍槽数不符")
    records = [state["roster"][i * STRIDE:(i + 1) * STRIDE] for i in range(state["count"])]
    from fd2_opening_oracle import portrait_identities
    hidden = bytes(5)+bytes([1])+bytes(STRIDE-6)
    players = [records[i] if i is not None else hidden for i in deployment_slots(state)]
    templates = [metadata[0x83 + 26 * i:0x83 + 26 * (i + 1)] for i in range(metadata[2])]
    added = [row[1] for group in groups for row in templates if row[21] == group]
    identities = [row[7] for row in players]+added
    if len(identities) != count:
        raise ValueError("入场单位数量不符")
    mapping = portrait_identities(players+[bytes(7)+bytes((unit, unit)) for unit in added], records)
    return build_pages(original, assets, stage_plan=((stage, spec.fragments),),
        fragment_indices_by_stage={stage: entry_fragments(state)},
        identities_by_stage={stage: identities}, text_identities_by_stage={stage: mapping})


def nearest(origin, size, occupied):
    """145cd 按行扫描空格，曼哈顿距离相同取最后一格。"""
    x, y = origin
    w, h = size
    cells = ((i, j) for j in range(h) for i in range(w) if (i, j) not in occupied)
    return min(cells, key=lambda p: (abs(p[0]-x)+abs(p[1]-y), -p[1], -p[0]))


def entry_geometry(original, state):
    """按原版落点、追加顺序和入场脚本复核站位，非强制追加按 145cd 避让。"""
    executable = original / "FD2.EXE"
    data = executable.read_bytes()
    stage0_executable_sha256(data)
    le = parse_le(data)
    raw = build_relbase_image(data, le, parse_objects(data, le))
    fixups = collect_internal_offset_fixups(executable)
    field = (original / "FDFIELD.DAT").read_bytes()
    stage, party = state["stage"], state["count"]
    metadata, placement = archive_entry(field, 3*stage+1), archive_entry(field, 3*stage+2)
    if (stage not in ENTRY_SPECS or metadata[:3] != bytes((stage, *ENTRY_SPECS[stage].capacity)) or
            struct.unpack_from("<H", placement)[0] != sum(metadata[1:3]) or len(placement) != 2+6*sum(metadata[1:3])):
        raise ValueError("入场元数据或落点数量不符")
    points = [list(struct.unpack_from("<HH", placement, 2 + 6 * i)) for i in range(sum(metadata[1:3]))]
    actors = []
    for i, member in enumerate(deployment_slots(state)):
        if member is None:
            actors.append(dict(raw_actor=i, unit_id=0, text_id=0, side=0, position=[0, 0],
                               direction=0, hidden=True, acted=False))
        else:
            pos = member*STRIDE
            actors.append(dict(raw_actor=i, unit_id=state["roster"][pos+7], text_id=state["roster"][pos+8],
                               side=2, position=points[metadata[2]+member].copy(), direction=0,
                               hidden=bool(state["roster"][pos+5] & 1), acted=False))
    scripts = []
    def append(group, *, force=False):
        for index in range(metadata[2]):
            row = metadata[0x83 + 26 * index:0x83 + 26 * (index + 1)]
            if row[21] != group:
                continue
            point = points[index].copy()
            # 非强制组逐个落位。第 19 关槽 19 与 35 指向同一格，后者必须避让。
            if not force:
                occupied = {tuple(a["position"]) for a in actors if not a["hidden"]}
                if tuple(point) in occupied:
                    point = list(nearest(point, ENTRY_SPECS[stage].size, occupied))
            actors.append({"raw_actor": len(actors), "unit_id": row[1], "text_id": row[1],
                "side": row[0], "position": point, "direction": 0, "hidden": False, "acted": False})
    def movement(identity):
        obj, offset, address = fixups[0x627d8 + identity * 4]
        if obj != 3:
            raise ValueError("入场脚本指针不在 object3")
        cursor = address + 1
        for _ in range(raw[address]):
            mode, count = raw[cursor:cursor + 2]
            cursor += 2
            pairs = raw[cursor:cursor + 2 * count]
            if len(pairs) != 2 * count:
                raise ValueError("入场移动脚本截断")
            cursor += len(pairs)
            for actor, direction in zip(pairs[::2], pairs[1::2]):
                if actor >= len(actors) or direction > 3:
                    raise ValueError("入场脚本引用尚未存在的单位或非法方向")
                actors[actor]["direction"] = direction
                if mode < 128:
                    dx, dy = ((0, 1), (-1, 0), (0, -1), (1, 0))[direction]
                    actors[actor]["position"][0] = (actors[actor]["position"][0]+mode*dx) & 255
                    actors[actor]["position"][1] = (actors[actor]["position"][1]+mode*dy) & 255
        scripts.append({"id": identity, "canonical_va": address, "object_offset": offset,
                        "size": cursor - address, "sha256": hashlib.sha256(raw[address:cursor]).hexdigest()})
    if stage >= 2:
        from fd2_opening_oracle import fragments
        from run_original_focus import native_focus_reference
        dimensions = struct.unpack_from("<HH", archive_entry(field, stage*3))
        if dimensions != ENTRY_SPECS[stage].size:
            raise ValueError("unexpected stage dimensions")
        text = dict(fragments((original/"FDTXT.DAT").read_bytes(), stage, ENTRY_SPECS[stage].fragments))
        camera, focus = [0, 0], [0, 0]

        def pan(x, y):
            # 135dd 平移镜头时保持光标相对位置。
            nonlocal camera, focus
            focus = [focus[0]+x-camera[0], focus[1]+y-camera[1]]
            camera = [x, y]

        def follow(index):
            nonlocal camera, focus
            target = actors[index]["position"]
            camera = native_focus_reference(camera, focus, target, dimensions)["camera"]
            focus = target.copy()

        def dialogue(fragment):
            tokens = iter(text[fragment])
            for token in tokens:
                if token not in (-17, -18, -19, -20):
                    continue
                arg = next(tokens)
                index = arg
                if token in (-17, -18):
                    index = next((a["raw_actor"] for a in actors if a["text_id"] == arg and not a["hidden"]), None)
                    if index is None:
                        continue
                if not 0 <= index < len(actors):
                    raise ValueError("invalid actor index")
                follow(index)

        if stage == 2:
            pan(3, 17)
            dialogue(0)
            movement(18)
            append(1)
            pan(3, 6)
            movement(17)
            dialogue(1)
            movement(19)
            dialogue(2)
            pan(3, 17)
            dialogue(3)
        elif stage == 3:
            pan(4, 11)
            movement(20)
            dialogue(0)
            append(1)
            pan(4, 0)
            dialogue(1)
        elif stage == 4:
            append(0)
            dialogue(0)
            pan(3, 3)
            append(1)
            movement(22)
            dialogue(1)
            pan(8, 14)
            movement(21)
            dialogue(2)
        elif stage == 5:
            append(0)
            dialogue(0)
        elif stage == 6:
            dialogue(0)
            append(1, force=True)
            pan(8, 1)
            movement(28)
            pan(8, 0)
            movement(29)
            dialogue(1)
        elif stage == 7:
            append(0)
            pan(7, 32)
            movement(31)
            dialogue(0)
            pan(7, 23)
            movement(32)
            dialogue(1)
        elif stage == 8:
            append(0)
            pan(6, 0)
            dialogue(0)
            movement(35)
            dialogue(1)
        elif stage == 9:
            append(0)
            pan(10, 0)
            dialogue(0)
        elif stage == 10:
            append(0)
            dialogue(0)
            pan(10, 7)
            append(1)
            movement(38)
            dialogue(1)
            movement(39)
            dialogue(2)
        elif stage == 11:
            pan(4, 4)
            append(1, force=True)
            movement(40)
            pan(11, 40)
            movement(41)
            dialogue(0)
        elif stage == 17:
            append(0)
            dialogue(0)
            for script, fragment in ((54, 1), (55, 2)):
                pan(16, 4)
                movement(script)
                dialogue(fragment)
        elif stage == 21:
            append(0)
            pan(16, 28)
            movement(67)
            dialogue(0)
        elif stage == 22:
            append(0)
            pan(14, 32)
            dialogue(0)
            pan(14, 29)
            for i in range(1, 4):
                movement(67+i)
                dialogue(i)
            pan(14, 13)
            append(1)
            dialogue(4)
        elif stage == 23:
            dialogue(0)
            append(1)
            for x, y in ((0, 4), (0, 22), (26, 24), (26, 2)):
                pan(x, y)
            dialogue(1)
        elif stage == 24:
            append(0)
            pan(5, 0)
            dialogue(1)
            dialogue(2)
        elif stage == 25:
            append(0)
            pan(9, 39)
            movement(76)
            dialogue(0)
        elif stage == 26:
            append(0)
            pan(9, 49)
            movement(76)
            for fragment in entry_fragments(state):
                if fragment == 5:
                    pan(9, 49)
                if fragment == 6:
                    movement(81)
                dialogue(fragment)
        elif stage == 27:
            # 本批的前 20 人全部存活，逐一显现后连续执行三次 85。
            if any(actor["hidden"] for actor in actors):
                raise ValueError("stage 27 requires the complete live deployment")
            pan(29, 15)
            for _ in range(3):
                movement(85)
            dialogue(0)
            pan(0, 16)
            append(6)
            pan(7, 16)
            append(7)
        elif stage == 28:
            pan(9, 56)
            movement(86)
            dialogue(7)
            pan(9, 19)
            append(8)
            dialogue(8)
        elif stage == 29:
            append(0)
            movement(87)
            pan(16, 19)
            dialogue(0)
            pan(16, 1)
            for raw_actor, point in enumerate(((21, 5), (23, 5), (20, 5), (24, 5)), 21):
                actors[raw_actor]["position"] = list(point)
                follow(raw_actor)
            dialogue(1)
            dialogue(2)
            pan(16, 14)
            for raw_actor, point in enumerate(((22, 18), (21, 18), (23, 18)), 24):
                actors[raw_actor]["position"] = list(point)
                follow(raw_actor)
        elif stage in (12, 13, 15, 16, 18, 19, 20):
            append(0)
            if stage == 16 and 1 in initial_spec(state).groups:
                append(1)
            if stage == 13:
                pan(20, 20)
            dialogue(0)
        elif stage == 14:
            append(0)
            first, second, third = entry_fragments(state)
            dialogue(first)
            pan(24, 17)
            dialogue(second)
            movement(48)
            dialogue(third)
        for actor in actors:
            actor["direction"] = 0
        follow(0)
        if len(actors) != metadata[1]+initial_spec(state).npcs:
            raise ValueError("unexpected initial roster")
        return dict(actors=actors, active_count=len(actors), stage=stage, turn=1, roster_count=party,
                    first_focus_world=focus, scripts=scripts, camera=camera)
    movement(9)
    movement(10)
    append(1)
    movement(11)
    for actor in actors: actor["direction"] = 0
    append(2, force=True)
    movement(12)
    for actor in actors: actor["direction"] = 0
    return {"actors": actors, "active_count": len(actors), "stage": 1, "turn": 1,
            "roster_count": state["count"], "first_focus_world": actors[0]["position"].copy(),
            "scripts": scripts, "camera_source": "infer from actual native leader cursor; no SDL/captured default"}
