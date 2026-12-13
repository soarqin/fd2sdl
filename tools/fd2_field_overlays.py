"""独立重建入场地形信息板与战场存档询问框，不改动原始帧和计时结论。"""

from pathlib import Path
import struct

import numpy as np
from PIL import Image

from analyze_fd2_opening_frames import number, rgb
from analyze_fd2_story_frames import checked_frame, water_layers
from fd2_opening_evidence import ORIGINAL
from fd2_opening_oracle import portraits, raw_ui
from fd2_transition_oracle import _text, common_tokens
from run_original_comparison import archive_entry, decode_image
from run_original_end_turn import META, STRIDE, UNITS
from run_original_player import sheet_frame


def adjacent_frames(pair, sessions, name):
    """只取同一条实窗操作中的相邻证据，不借用其他路线的截图。"""
    extra = {}
    for kind, session in sessions.items():
        points = session["checkpoints"]
        index, = [i for i, pt in enumerate(points) if pt["name"] == name]
        if name == "entry-first-browse":
            if index+1 >= len(points):
                return {}
            selected = [points[index+1]]
            if not selected[0]["name"].startswith("entry-measure-"):
                return {}
        elif name == "measurement-saved-browse":
            prior = [p for p in points[:index] if p["name"] == "measurement-up-empty"]
            if len(prior) != 1:
                return {}
            selected = [points[index-1], prior[0]]
            if selected[0]["name"] != "measurement-save-default-yes":
                raise ValueError("missing save question")
        else:
            return {}
        for point in selected:
            file = Path(pair[kind]["directory"])/(point["name"]+".bmp")
            extra[kind, point["name"]] = (checked_frame(point, file), point)
    return extra


def info_panel(field, image, state, focus):
    """field_cell_info_panel_draw @0x1acf3，含 0x1aeb1 的两项地形修正。"""
    def part(index):
        a, b = struct.unpack_from("<II", field.ui, 6+4*index)
        return decode_image(field.ui[a:b])

    position = tuple(state[META+3+i]+(focus[i]-4)//24 for i in range(2))
    tile = field.layout[position]
    meta = archive_entry((ORIGINAL/"FDFIELD.DAT").read_bytes(), field.stage*3+1)
    attr = archive_entry((ORIGINAL/"FDSHAP.DAT").read_bytes(), 2*meta[0]+1)
    modifier = attr[4*tile+1]
    if modifier >= 6:
        raise ValueError("unknown terrain modifier")
    records = (state[UNITS+i*STRIDE:UNITS+(i+1)*STRIDE] for i in range(state[META+1]))
    actor = next((u for u in records if not u[5] & 1 and tuple(u[:2]) == position), None)
    if actor and (actor[7] == 121 or (actor[31] == 10 and actor[6] == 1)):
        actor = None
    for pose in range(3) if actor else (None,):
        panel = part(130)
        panel.putpalette(field.palette)

        def paste(icon, x, y):
            panel.paste(icon, (x, y), icon.point(lambda v: 255 if v else 0, mode="L"))

        paste(field.tile(tile), 6, 5)
        if actor:
            paste(sheet_frame(field.icons, actor[7]*12+pose), 6, 5)
            hp, maximum = struct.unpack_from("<HH", actor, 64)
            number(panel, field.ui, hp, 9, 21, 31 if hp == maximum else 42, 3)
        for i, y in enumerate((8, 19)):
            value, = struct.unpack_from("<i", image, 0x51a12+24*i+4*modifier)
            paste(part(132 if value < 0 else 131), 43, y)
            number(panel, field.ui, abs(value), 51, y, 31, 2)
        for water, candidate in enumerate(water_layers(field, panel)):
            yield (pose, water), np.asarray(candidate)


def save_question(field):
    """0x168b6 拼 19×5 底框。0x19df7 显示 410 后，0x19953 将询问页写回 53C63。"""
    box = Image.new("P", (310, 86))
    box.putpalette(field.palette)
    for row, indices in enumerate(((1, 5, *([9]*17), 6, 2), (3, 7, *([12]*17), 8, 4))):
        for x, tile in zip((0, *range(3, 307, 16), 307), indices):
            box.paste(raw_ui(field.ui, tile), (x, row*83))
    fill = raw_ui(field.ui, 13)
    for y, a, b in zip((3, 19, 35, 51, 67), (14, 10, 10, 10, 16), (15, 11, 11, 11, 17)):
        box.paste(raw_ui(field.ui, a), (0, y))
        box.paste(raw_ui(field.ui, b), (307, y))
        for x in range(3, 307, 16):
            box.paste(fill, (x, y))
    font = archive_entry((ORIGINAL/"FDOTHER.DAT").read_bytes(), 4)
    words = archive_entry((ORIGINAL/"FDTXT.DAT").read_bytes(), 0)
    _text(box, font, common_tokens(words, 410), 94, 15, 205, background=74)
    for phase, portrait in zip((0, 3), portraits(ORIGINAL, 75, field.palette, True)):
        box.paste(portrait, (3, 3))
        yield phase, np.asarray(rgb(box))


def slide_rows(frame, board):
    """0x196cb→0x1974c。每一行须完整命中 310 列，滑出顺序不可逆。"""
    phases = []
    for top in range(125, 178, 13):
        exact = (frame[top:, 5:315] == board[:200-top]).all(axis=(1, 2))
        rows = np.flatnonzero(exact)
        if not len(rows):
            continue
        if len(rows) != rows[-1]-rows[0]+1:
            return []
        start, end = int(top+rows[0]), int(top+rows[-1]+1)
        if phases and (phases[-1][0]+13 != top or phases[-1][2] > start):
            return []
        phases.append((top, start, end))
    # 首段须包含框顶，后一段可在帧内任意行切到下一相位。
    return phases if phases and phases[0][0] == phases[0][1] else []


def panel_hit(frame, variants, hidden):
    for x in (5, 246):
        crop = np.s_[161:195, x:x+69]
        if hidden[crop].all():
            continue
        for phase, panel in variants:
            same = (frame[crop] == panel).all(axis=2)
            if (same | hidden[crop]).all():
                return dict(at=x, pose=phase, pixels=int((~hidden[crop]).sum()))
    return None


def pose_changes(rows):
    """原版站姿循环为 0、1、2、1。只认共同的单次相邻切换，行号从零开始。"""
    if not rows.any(axis=0).all() or rows.all(axis=1).any():
        return []
    candidates = []
    for a, b in ((0, 1), (1, 2), (2, 1), (1, 0)):
        high = int(np.flatnonzero(~rows[a])[0])
        low = int(np.flatnonzero(~rows[b])[-1])+1
        if low <= high:
            candidates.append((a, b, low, high))
    return candidates


def stance_change(frame, base, x, y, actors):
    """用全部可见单位共同约束原版画面，不能为各个角色分别挑选切换位置。"""
    supported = np.ones((3, 192), bool)
    regions = np.zeros(len(x), bool)
    for (left, top), sprites in actors:
        area = (x >= left) & (x < left+24) & (y >= top) & (y < top+24)
        if not area.any():
            continue
        dx, dy = x[area]-left, y[area]-top
        for phase, (_, image, ink) in enumerate(sprites):
            exact = (np.where(ink[dy, dx, None], image[dy, dx], base[area]) == frame[area]).all(axis=1)
            supported[phase, y[area][~exact]] = False
        regions |= area
    changes = pose_changes(supported)
    if len(changes) == 1:
        return changes[0], regions
    return None


def entry_cursor(frame, ground, focus, cursor, actors):
    """检验先前相邻格和当前格是否各留下光标。整块须能按同一行切开，角色盖在光标上。"""
    fx, fy = focus[0]-4, focus[1]-4
    if not (0 <= fx <= 288 and 6 <= fy <= 168):
        return None
    leader = [sprites for pos, sprites in actors if pos == (fx, fy-6)]
    if len(leader) != 1:
        return None
    candidates = []
    pattern, ink = np.asarray(rgb(cursor)), np.asarray(cursor) != 0
    for u, v in ((fx-24, fy), (fx+24, fy), (fx, fy-24), (fx, fy+24)):
        x, y = min(fx, u), min(fy, v)
        stop_x, stop_y = max(fx, u)+24, max(fy, v)+24
        if x < 0 or y < 0 or stop_x > 312 or stop_y > 192:
            continue
        crop = np.s_[y:stop_y, x:stop_x]
        for idx, sprite, opaque in leader[0]:
            failures = []
            for px, py in ((u, v), (fx, fy)):
                proposed = ground.copy()
                proposed[py:py+24, px:px+24][ink] = pattern[ink]
                proposed[fy-6:fy+18, fx:fx+24][opaque] = sprite[opaque]
                failures.append(np.flatnonzero((proposed[crop] != frame[crop]).any(axis=(1, 2))))
            before, after = failures
            if len(before) and len(after) and after[-1] < before[0]:
                candidates.append(dict(previous=(u+4, v+4), pose=idx,
                                       cut=(int(y+after[-1]+1), int(y+before[0])),
                                       region=(x, y, stop_x, stop_y)))
    if len(candidates) == 1:
        return candidates[0]
    return None


def split_panel(frame, variants, x):
    # 只在地形和水色不变的面板上判断站姿切换。每条扫描线核对完整的 69 列。
    if [p for p, _ in variants] != [(0, 0), (1, 0), (2, 0)]:
        return None
    crop = frame[161:195, x:x+69]
    rows = np.stack([(image == crop).all(axis=(1, 2)) for _, image in variants])
    changes = pose_changes(rows)
    if changes:
        return dict(at=x, changes=[(a, b, low+157, high+157) for a, b, low, high in changes],
                    pixels=69*34)
    return None


def status_hit(field, state, screens):
    # 0x18c6d 顶部状态板。整板同时吻合后才允许将其从地形定位中排除。
    from verify_fd2_final_strikes import render_panel
    unit = state[UNITS:UNITS+STRIDE]
    base = sheet_frame(field.ui, 22, lmi=True)
    base.putpalette(field.palette)
    font = archive_entry((ORIGINAL/"FDOTHER.DAT").read_bytes(), 4)
    text = archive_entry((ORIGINAL/"FDTXT.DAT").read_bytes(), 0)
    hp, = struct.unpack_from("<H", unit, 64)
    panel = render_panel(base, field.ui, font, text, unit, hp)
    for x in (11, 160):
        if all(f[9:51, x:x+149].tobytes() == panel for f in screens):
            return x
    return None


def overlays(field, image, state, focus, frames, points, extra):
    """只为完整还原的前景提供逐端遮挡信息。另一端露出的地图和单位仍须单独匹配。"""
    name = points[0]["name"]
    covered = np.zeros((2, 200, 320), bool)
    masks = covered[:, 4:196, 4:316]
    report = {}
    selected = points[0]["kind"] == "controller_unit_selected"
    if not extra and not selected:
        return masks, 0, report
    screens = [np.asarray(f) for f in frames]
    if selected and points[0]["actor"]["raw_actor"] == points[1]["actor"]["raw_actor"] == 0:
        x = status_hit(field, state, screens)
        if x is not None:
            report["status"] = x
            covered[:, 9:51, x:x+149] = True
    border = 0
    if name == "measurement-saved-browse":
        before = np.asarray(extra["original", "measurement-save-default-yes"][0])
        for phase, board in save_question(field):
            if not np.array_equal(before[112:155, 5:315], board[:43]):
                continue
            rows = slide_rows(screens[0], board)
            if not rows:
                continue
            for _, y, end in rows:
                covered[0, y:end, 5:315] = True
            # SDL 下沿按同一窗口在本次开菜单前的图像核实，不依赖地图外的假定底色。
            initial = np.asarray(extra["sdl", "measurement-up-empty"][0])
            outside = covered[0, 196:]
            if np.array_equal(screens[1][196:][outside], initial[196:][outside]):
                border = int((screens[0][196:][outside] != screens[1][196:][outside]).any(axis=1).sum())
            report.update(slide=rows, portrait=phase, bottom_border=border, timing_verified=False)
            break
    variants = list(info_panel(field, image, state, focus))
    hits = [panel_hit(f, variants, masked) for f, masked in zip(screens, covered)]
    if selected and hits[1] and not hits[0]:
        hits[0] = split_panel(screens[0], variants, hits[1]["at"])
        if hits[0]:
            report["timing_verified"] = False
    if name == "entry-first-browse" and hits[0] is None and hits[1]:
        (left, lp), (right, rp) = extra.values()
        if lp["name"] != rp["name"] or lp.get("focus_screen") != rp.get("focus_screen"):
            return masks, border, report
        other = list(info_panel(field, image, state, lp["focus_screen"]))
        later = [panel_hit(np.asarray(f), other, np.zeros((200, 320), bool)) for f in (left, right)]
        if not all(later) or later[0]["at"] != later[1]["at"]:
            return masks, border, report
        report.update(next_checkpoint=lp["name"], next_panels=later, timing_verified=False)
    if report:
        report["panels"] = hits
        for visible, match in zip(covered, hits):
            if match:
                visible[161:195, match["at"]:match["at"]+69] = True
    return masks, border, report
