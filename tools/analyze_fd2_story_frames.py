"""按原始地图、逐行波纹、水色、站姿和对话框定位剧情等待帧差异。

只重建指定镜头。不能从双方截图中挑最接近的相位，也不以重建替代原始比较或证明时钟一致。
"""

import argparse
from collections import defaultdict
from functools import lru_cache
import json
from pathlib import Path
import struct
import sys

from PIL import Image, ImageChops

from analyze_fd2_opening_frames import Field, rgb, differing
from fd2_opening_evidence import ORIGINAL, sha
from fd2_original_cpu import checked_image
from fd2_stage_settlement import checked_session, StageVictory
from fd2_settlement_evidence import checked_image as checked_frame
from original_reference import load_json
from run_original_comparison import archive_entry, decode_image
from run_original_end_turn import round_assets
from run_original_player import sheet_frame


def water_layers(field, plane):
    if not any(plane.histogram()[224:240]):
        plane.putpalette(field.palette)
        yield rgb(plane)
        return
    for shift in range(16):
        palette = list(field.palette)
        palette[672:720] = [v & 252 for j in range(16) for v in field.colors[(shift+j)%16]]
        plane.putpalette(palette)
        yield rgb(plane)


def terrain_layers(field, camera, image, attrs, phase, background=None, *, render=water_layers):
    """执行原版 sub_10652 的背景选择，读 0x627c8 的行偏移和 sub_4E31C 的水色窗口。"""
    sys.path.insert(0, str(Path(__file__).resolve().parent/"static_data"))
    try:
        from verify_field_background import original_dispatch
    finally:
        sys.path.pop(0)
    kind, entry, width, height = original_dispatch(image, field.stage if background is None else background)[0]
    plane = Image.new("P", (312, 192))
    for y in range(8):
        for x in range(13):
            index = field.layout[camera[0]+x, camera[1]+y]
            # field_view_render_tiles @0x11eee。0x08 和 0x04 共用逐帧相位，0x10 使用站姿相位的一半。
            flags = attrs[4*index]
            if flags & 8:
                index += 2*phase
            elif flags & 20:
                index += phase
            plane.paste(field.tile(index), (24*x, 24*y))
    if kind == 0 and field.stage == 11 and camera == (9, 42):
        # 第 11 关入场对白从 (9,40) 向下卷至 (9,42)。0x11eee 的零色不覆盖
        # 工作页。仅以相邻的 (9,41) 地形补底，仍要求两端可见的所有像素都能重建。
        previous = Image.new("P", plane.size)
        for y in range(8):
            for x in range(13):
                previous.paste(field.tile(field.layout[9+x, 41+y]), (24*x, 24*y))
        previous.paste(plane, (0, 0), plane.point(lambda i: 255 if i else 0, mode="L"))
        plane = previous
    if kind == 2:
        if width < 312 or height < 192 or height % 2:
            raise ValueError("unverified parallax size")
        dims = width, height//2
        full = Image.new("P", (width, height))
        data = (ORIGINAL/"FDOTHER.DAT").read_bytes()
        for i in range(2):
            image_part = decode_image(archive_entry(data, entry+i), max_size=dims)
            if image_part.size != dims:
                raise ValueError("invalid parallax frame")
            full.paste(image_part, (0, i*dims[1]))
        x, y = camera[0]*3, camera[1]*2
        if x+312 > width or y+192 > height:
            raise ValueError("parallax offset out of bounds")
        base = full.crop((x, y, x+312, y+192))
        base.paste(plane, (0, 0), plane.point(lambda i: 255 if i else 0, mode="L"))
        plane = base
        kind = 0
    if kind == 3:
        if (width, height) != (312, 192):
            raise ValueError("unexpected scrolling background")
        if not plane.histogram()[0]:
            yield from render(field, plane)
            return
        # 第 23 关的 0x120b1 将末尾整行轮转到起点，入场后相位未知。
        data = archive_entry((ORIGINAL/"FDOTHER.DAT").read_bytes(), entry)
        ground = decode_image(data, max_size=(width, height))
        if ground.size != plane.size:
            raise ValueError("bad scroll source")
        mask = plane.point(lambda i: 255 if i else 0, mode="L")
        for dy in range(height):
            base = ImageChops.offset(ground, 0, dy)
            base.paste(plane, (0, 0), mask)
            yield from render(field, base)
        return
    if kind:
        if (kind, width, height) != (1, 320, 200):
            raise ValueError("unsupported background")
        data = archive_entry((ORIGINAL/"FDOTHER.DAT").read_bytes(), entry)
        offsets = image[0x627c8:0x627d8]
        if (struct.unpack_from('<HH', data) != (width, height) or len(data) != 4+width*height or
                max(offsets) > width-312):
            raise ValueError("bad wave source")
        if not plane.histogram()[0]:
            yield from render(field, plane)
            return
        opaque = plane.point(lambda i: 255 if i else 0, mode="L")
        raw = data[4:]
        for shift in range(16):
            start = [y*width+offsets[(y+shift)%16] for y in range(192)]
            layer = Image.frombytes("P", plane.size, b"".join(raw[i:i+312] for i in start))
            layer.paste(plane, (0, 0), opaque)
            # 第 29 关可能同时出现透明地形下面的波纹和上面地形的水色，两者分开枚举。
            yield from render(field, layer)
    else:
        yield from render(field, plane)


def blocks(border):
    low, high = {2: (88, 196), 112: (4, 112)}[border]
    for v in range(9):
        top = 24*v-2
        y, last = max(top, low), min(top+24, high)
        if last > y:
            for u in range(13):
                x = 4+24*u
                yield (x, y, x+24, last), (y-top, last-top)


def terrain_index(planes, border):
    """按完整块的 RGB 字节建索引。波纹与水色并存时，同一镜头有 256 种组合。"""
    table = {}
    for box, _ in blocks(border):
        phases = defaultdict(set)
        for i, layer in enumerate(planes):
            phases[layer.crop(box).tobytes()].add(i)
        table[box] = phases
    return table


def ground_phase(frame, index):
    """独立求完整地形块的相位交集，不按误差大小选择。"""
    options = None
    matched = 0
    for box, phases in index.items():
        known = phases.get(frame.crop(box).tobytes())
        if known:
            matched += 1
            options = known.copy() if options is None else options & known
            if not options:
                return None
    if matched < 2 or not options:
        return None
    return sorted(options)


def build_planes(field, camera, image, attrs, phase, background=None):
    for layer in terrain_layers(field, camera, image, attrs, phase, background):
        screen = Image.new("RGB", (320, 200))
        screen.paste(layer, (4, 4))
        yield screen


class Stances:
    """允许同一帧有多个等价编号。两个版本必须存在相同角色及方向的完整像素解。"""

    def __init__(self, data, palette):
        count, = struct.unpack_from("<H", data, 4)
        self.sprites = {}
        for n in range(count):
            icon = sheet_frame(data, n)
            mask = icon.point(lambda i: 255 if i else 0, mode="L")
            if mask.getbbox():
                icon.putpalette(palette)
                self.sprites[n] = rgb(icon), mask

    @lru_cache(maxsize=576)
    def colors(self, x, y):
        by_color = defaultdict(list)
        for n, (icon, mask) in self.sprites.items():
            if mask.getpixel((x, y)):
                by_color[icon.getpixel((x, y))].append(n)
        return by_color

    def match(self, actual, ground, top, cover, left=0, candidates=None):
        delta = ImageChops.difference(actual, ground)
        if cover:
            tile, mask, actor = cover
            # 只认在触发档中有来源的前景遮挡，不把角色未画出的像素当作已验。
            candidates = range(12*actor, 12*(actor+1))
        box = delta.getbbox()
        if not box and candidates is None:
            return {-1: ground}
        if not cover and candidates is None:
            y = box[1]
            x = next(col for col in range(box[0], box[2]) if any(delta.getpixel((col, y))))
            candidates = self.colors(x+left, y+top).get(actual.getpixel((x, y)), ())
        matches = {}
        for n in candidates:
            if n not in self.sprites:
                continue
            icon, opaque = self.sprites[n]
            screen = ground.copy()
            screen.paste(icon, (-left, -top), opaque)
            if cover:
                screen.paste(tile, (0, 6-top), mask)
            if screen.tobytes() == actual.tobytes():
                matches[n] = screen
        return matches


def overlay_pair(left, right, pos, variants):
    if not variants:
        return None
    x, y = pos
    w, h = variants[0].size
    area = (x, y, x+w, y+h)
    images = [rgb(image) for image in variants]
    result = []
    for frame in (left, right):
        patch = frame.crop(area)
        hits = [i for i, im in enumerate(images) if patch.tobytes() == im.tobytes()]
        if not hits:
            return None
        result.append(hits)
    return images[result[1][0]], result


# 25 的 view_set(9,5) 在移动 77–80 间可上下卷一格。其余按入场档、pan 和 view_set 列候选。
CAMERAS = {25: ((9, 4), (9, 5), (9, 6)), 26: ((9, 8),), 27: ((22, 16), (27, 16)),
           28: ((9, 54), (9, 55), (9, 56), (9, 9)), 29: ((16, 18), (16, 17)), 30: ((11, 5), (11, 12))}

# 两端静态地格不足时，只考虑本关胜利脚本的 view_set 和第 2 关村民退场档的镜头。
# 后续仍须逐块核实两端的地形和角色，不能据此假定镜头相同。
SCRIPT_CAMERAS = {2: ((2, 0), (3, 18)), 17: ((18, 4),), 22: ((14, 14),)}

# 入场 pan 和随发言人滚动的可见区域。第 17 关还可用 FDOTHER 16/17 的 (3x, 2y)
# 偏移定位。第 23 关空白处只能验证脚本给出的视图，不能按重复的背景反推唯一坐标。
ENTRY_CAMERAS = {17: ((16, 4), (11, 4), (23, 8)), 23: ((26, 2), (11, 11)),
                 25: ((9, 39), (9, 38), (9, 27), (9, 9)), 29: ((16, 22), (16, 3), (16, 17))}


def water_split(frame, pixels, colors):
    """仅分析第 29 关两组全为 DAC 232 的可见水面。保留可能的行区间，不断言实际时刻。"""
    rows = {}
    for x, y, number in pixels:
        if number != 8:
            return None
        value = frame.getpixel((x, y))
        if rows.setdefault(y, value) != value:
            return None
    if len(set(rows.values())) != 2:
        return None
    first = rows[min(rows)]
    last = rows[max(rows)]
    if first == last:
        return None
    upper = max(y for y in rows if rows[y] == first)
    lower = min(y for y in rows if rows[y] == last)
    # 只允许 sub_4E31C 的一次正向变化，不接受任意两种蓝色组合或上下交错。
    phases = [p for p in range(16) if colors[(p+8)%16] == first and colors[(p+9)%16] == last]
    if upper < lower and len(phases) == 1:
        return phases[0], upper+1, lower
    return None


def split_layers(planes, before, low, high):
    # 已验证中间没有可见水色。每一个候选仍须用整张地形、站姿和边缘复原。
    for wave in range(16):
        start = 16*wave+before
        end = 16*wave+(before+1)%16
        layer = planes[start].copy()
        layer.paste(planes[end].crop((0, high, 320, 200)), (0, high))
        yield (start, end, low, high), layer


def upper_split_layers(frame, planes):
    """对白在下方时，FDOTHER 55 的波纹和地形水色都可能跨扫描行变化。"""
    def sample(screen, y):
        # 左右地形只用来排除不可能的相位。返回后仍按全部可见区域复核，包括中间的角色。
        spans = ((4, 100), (220, 316)) if y < 112 else ((4, 5), (315, 316))
        return tuple(screen.crop((x, y, end, y+1)).tobytes() for x, end in spans)

    rows = {y: sample(frame, y) for y in range(4, 196)}
    for wave in range(16):
        start = wave*16
        support = {}
        for y, line in rows.items():
            known = {p for p in range(16) if sample(planes[start+p], y) == line}
            if not known:
                break
            if len(known) < 16:
                support[y] = known
        else:
            for p in range(16):
                following = (p+1)%16
                top = [y for y, possible in support.items() if following not in possible]
                bottom = [y for y, possible in support.items() if p not in possible]
                if not top or not bottom or max(top) >= min(bottom):
                    continue
                low, high = max(top)+1, min(bottom)
                a, b = planes[start+p], planes[start+following]
                # 只有整个不确定区间的可见画面相同，才用一个边界代表这组等像帧。
                if any(a.crop(box).tobytes() != b.crop(box).tobytes() for box in (
                        (4, low, 316, max(low, min(high, 112))), (4, low, 5, high), (315, low, 316, high))):
                    continue
                layer = a.copy()
                layer.paste(b.crop((0, high, 320, 200)), (0, high))
                yield (start+p, start+following, low, high), layer


def lower_split_layers(frame, planes, phases):
    """第 29 关上方对白仅露两侧，下面是完整波纹。只能向前追一格水色，波纹不换。"""
    if len(planes) != 256:
        return
    for end in phases:
        start = end//16*16+(end-1)%16
        a, b = planes[start], planes[end]
        early, late = [], []
        for y in range(4, 196):
            # 卷至 (16,3) 后，下方没有角色。所有可见行都须逐像素匹配。
            boxes = ((4, y, 5, y+1), (315, y, 316, y+1)) if y < 88 else ((4, y, 316, y+1),)
            fits = [all(screen.crop(box).tobytes() == frame.crop(box).tobytes() for box in boxes)
                    for screen in (a, b)]
            if not any(fits):
                break
            if not fits[0]:
                late.append(y)
            if not fits[1]:
                early.append(y)
        else:
            if early and late and max(early) < min(late):
                low, high = max(early)+1, min(late)
                layer = a.copy()
                layer.paste(b.crop((0, high, 320, 200)), (0, high))
                yield (start, end, low, high), layer


def defeat_panels(field, source):
    """第 12 关槽 59 战败仍保留右下角全血面板，按 FDOTHER[5] 重建每一像素。"""
    from run_original_end_turn import UNITS
    head = source[UNITS:UNITS+80]
    if (head[:2] != bytes((3, 15)) or head[7] != 50 or field.layout[3, 15] != 99 or
            struct.unpack_from("<HH", head, 64) != (892, 892)):
        raise ValueError("unrecognized stage 12 info source")

    def part(i):
        begin, end = struct.unpack_from("<II", field.ui, 6+4*i)
        return decode_image(field.ui[begin:end])

    for n in range(600, 612):
        panel = part(130)
        panel.putpalette(field.palette)

        def paste(icon, x, y):
            panel.paste(icon, (x, y), icon.point(lambda k: 255 if k else 0, mode="L"))

        paste(field.tile(99), 6, 5)
        paste(sheet_frame(field.icons, n), 6, 5)
        for y, digits in ((8, "05"), (19, "00"), (21, "892")):
            if y != 21:
                paste(part(131), 43, y)
            for j, c in enumerate(digits):
                paste(part(31+int(c)), (9 if y == 21 else 51)+6*j, y)
        yield n, rgb(panel)


def edge_split(frame, field, planes, border, camera):
    """第 2、14 关水色存在跨行切换。逐列定相位，保留顺序，不认定为时钟一致。"""
    if len(planes) != 16:
        return
    rows = {}
    for x, y, index in field.water_pixels(camera, border):
        if x in (4, 315):
            color = frame.getpixel((x, y))
            rows.setdefault(y, set(range(16))).intersection_update(
                p for p in range(16) if field.colors[(index+p)%16] == color)
    if not rows or set.intersection(*rows.values()):
        return
    for p in range(16):
        for q in ((p+1)%16, (p-1)%16):
            if any(p not in phases and q not in phases for phases in rows.values()):
                continue
            low = max(y for y, phases in rows.items() if q not in phases)+1
            high = min(y for y, phases in rows.items() if p not in phases)
            for cut in range(low, high+1):
                layer = planes[p].copy()
                layer.paste(planes[q].crop((0, cut, 320, 200)), (0, cut))
                yield (p, q, cut), layer


class Scene:
    water = None

    def __init__(self, assets, image, stage, source, *, field=None, cameras=None, panel=False, cursor=False,
                 entry=False):
        from run_original_end_turn import STRIDE, UNITS
        if field is None:
            field = Field(ORIGINAL, assets, stage)
        meta = archive_entry((ORIGINAL/"FDFIELD.DAT").read_bytes(), 3*field.stage+1)
        attrs = archive_entry((ORIGINAL/"FDSHAP.DAT").read_bytes(), 2*meta[0]+1)
        self.planes = {}
        self.index = {}
        self.covers = {}
        self.stacks = {}
        self.field, self.attrs = field, attrs
        self.panels = list(defeat_panels(field, source)) if panel else []
        self.cursor = assets["cursor"] if cursor else None
        if stage == 22 and not entry:
            # stage.source.victory.022 首段将四名角色安排到仍有单位的格子。
            # 0x127a9 按活动槽序叠图，上层透明区仍能看到下层。
            graph = load_json(ORIGINAL.parent/"data/static/fd2/flows/stage.json")
            flow, = [f for f in graph["flows"] if f["id"] == "stage.source.victory.022"]
            coordinates = {}
            for n in flow["nodes"]:
                if n["op"] == "text":
                    break
                if n["op"] == "unit_field_write":
                    first, last, offset, _, value = n["args"]
                    if first == last and offset in (0, 1):
                        coordinates[first, offset] = value
            for lower, upper in ((2, 28), (6, 29), (16, 22), (17, 23)):
                units = [source[UNITS+j*STRIDE:UNITS+(j+1)*STRIDE] for j in (lower, upper)]
                pos = tuple(coordinates[lower, k] for k in (0, 1))
                if tuple(units[1][:2]) == pos and not any(u[5] & 1 for u in units):
                    self.stacks[pos] = (units[0][7], units[1][7])
        if stage == 29 and not entry:
            self.water = list(field.water_pixels((16, 18), 2)), field.colors
        for camera in CAMERAS[stage] if cameras is None else cameras:
            flags = {attrs[4*field.layout[camera[0]+x, camera[1]+y]] & 0x1c for x in range(13) for y in range(8)}
            if any(v & 16 for v in flags) and any(v & 12 for v in flags):
                raise ValueError("mixed terrain phases not covered")
            for phase in range(2 if any(flags) else 1):
                self.planes[camera, phase] = list(build_planes(field, camera, image, attrs, phase, field.stage))
        if stage == 27 and not entry:
            # field_actor_terrain_overlays_draw @0x129ec，槽 7 被 244 的前景挡住下缘。
            actor = source[UNITS+7*STRIDE:UNITS+8*STRIDE]
            if (actor[:2] != bytes((35, 20)) or actor[5] & 1 or actor[7] != 51 or
                    field.layout[35, 20] != 244 or attrs[244*4] != 128):
                raise ValueError("unconfirmed overlay at (35,20)")
            tile = field.tile(245)
            self.covers[(27, 16), (196, 94)] = rgb(tile), tile.point(lambda i: 255 if i else 0, mode="L"), actor[7]

    def covered(self, camera, phase, box, top, actual, ground, sprites):
        # 0x129ec 按当前格和上方一格的 0x80 标记恢复前景。保留原始透明像素。
        x, y = camera[0]+(box[0]-4)//24, camera[1]+(box[1]-top+2)//24
        layers = []
        for row, delta in ((y-1, -18), (y, 6)):
            index = self.field.layout.get((x, row))
            if index is None or not self.attrs[index*4] & 128:
                continue
            tile = self.field.tile(index+1+(2*phase if self.attrs[index*4] & 8 else 0))
            layers.append((rgb(tile), tile.point(lambda i: 255 if i else 0, mode="L"), (0, delta-top)))
        if not layers:
            return {}
        plane = ground.copy()
        for tile, mask, pos in layers:
            plane.paste(tile, pos, mask)
        delta = ImageChops.difference(actual, plane)
        bounds = delta.getbbox()
        if not bounds:
            return {-1: plane}
        y = bounds[1]
        x = next(k for k in range(bounds[0], bounds[2]) if any(delta.getpixel((k, y))))
        hits = {}
        for n in sprites.colors(x, y+top).get(actual.getpixel((x, y)), ()):
            icon, opaque = sprites.sprites[n]
            screen = ground.copy()
            screen.paste(icon, (0, -top), opaque)
            for tile, mask, pos in layers:
                screen.paste(tile, pos, mask)
            if screen.tobytes() == actual.tobytes():
                hits[n] = screen
        return hits

    def stacked(self, camera, box, top, actual, ground, sprites):
        pos = camera[0]+(box[0]-4)//24, camera[1]+(box[1]-top+2)//24
        if pos not in self.stacks:
            return {}
        first, last = self.stacks[pos]
        hits = {}
        for n in range(12*first, 12*first+12):
            if n not in sprites.sprites:
                continue
            icon, mask = sprites.sprites[n]
            behind = ground.copy()
            behind.paste(icon, (0, -top), mask)
            for m, layer in sprites.match(actual, behind, top, None,
                                           candidates=range(12*last, 12*last+12)).items():
                hits[n, m] = layer
        return hits

    def fit(self, sprites, frame, border, *, split=None):
        solutions = {}
        for (camera, terrain), planes in self.planes.items():
            key = camera, terrain, border
            if split:
                if camera != (16, 18) or len(planes) != 256:
                    continue
                variants = upper_split_layers(frame, planes) if border == 112 else split_layers(planes, *split)
            else:
                if key not in self.index:
                    self.index[key] = terrain_index(planes, border)
                phases = ground_phase(frame, self.index[key]) or ()
                variants = [(p, planes[p]) for p in phases]
                if (self.field.stage, camera) in ((2, (2, 0)), (14, (31, 40))):
                    variants.extend(edge_split(frame, self.field, planes, border, camera))
                if self.field.stage == 29 and camera == (16, 3) and border == 2:
                    variants.extend(lower_split_layers(frame, planes, phases))
            for phase, plane in variants:
                if self.panels:
                    matches = [(n, tile) for n, tile in self.panels
                               if tile.tobytes() == frame.crop((246, 161, 315, 195)).tobytes()]
                    if not matches:
                        continue
                    plane = plane.copy()
                    plane.paste(matches[0][1], (246, 161))
                    if self.cursor is not None:
                        x, y = 4+24*(3-camera[0]), 4+24*(15-camera[1])
                        plane.paste(rgb(self.cursor), (x, y), self.cursor.point(lambda k: 255 if k else 0, mode="L"))
                    phase = (phase, tuple(n for n, _ in matches))
                screen = plane.copy()
                actors = {}
                for box, (top, _) in blocks(border):
                    pos = box[:2]
                    cover = self.covers.get((camera, pos))
                    observed, base = frame.crop(box), plane.crop(box)
                    hits = sprites.match(observed, base, top, cover)
                    if not hits and cover is None:
                        hits = self.covered(camera, terrain, box, top, observed, base, sprites)
                    if not hits and self.stacks:
                        hits = self.stacked(camera, box, top, observed, base, sprites)
                    if not hits:
                        break
                    if -1 not in hits:
                        actors[pos] = sorted(hits)
                    screen.paste(hits[min(hits)], pos)
                else:
                    solutions[camera, terrain, phase] = actors, screen
        return solutions


def shared_stances(a, b):
    def poses(values):
        return {tuple(i//3 for i in n) if isinstance(n, tuple) else (n//3,) for n in values}
    return a.keys() == b.keys() and all(poses(a[pos]) & poses(b[pos]) for pos in a)


def side_columns(border, sprites, frames, screens):
    # 对话框两侧各露出一列。即便只有一端可见角色，另一端也必须能用同角色同方向完整复原。
    low, high = (4, 88) if border == 2 else (112, 196)
    columns = []
    for col, left in ((4, 0), (315, 23)):
        for row in range(-2, 196, 24):
            y, stop = max(low, row), min(high, row+24)
            if y >= stop:
                continue
            box = (col, y, col+1, stop)
            observed = [f.crop(box) for f in frames]
            ground = [f.crop(box) for f in screens]
            changed = [i for i in range(2) if observed[i].tobytes() != ground[i].tobytes()]
            if not changed:
                continue
            i = changed[0]
            a = sprites.match(observed[i], ground[i], y-row, None, left)
            options = {3*(n//3)+j for n in a for j in range(3)}
            b = sprites.match(observed[1-i], ground[1-i], y-row, None, left, options)
            if not b:
                return None
            columns.append((box, (a if i else b)[min(a if i else b)], sorted({n//3 for n in b})))
    return columns


def rebuild(scene, sprites, page, left, right):
    border = page["border_position"][1]
    first, second = [scene.fit(sprites, frame, border) for frame in (left, right)]

    def match_pair(options):
        cameras = [{key[0] for key in fits} for fits in (options, second)]
        if len(cameras[0]) != 1 or cameras[0] != cameras[1]:
            return None
        # 同一端有多个完全等像的解时保留全部编号。仅用两端均可证的同角色、同方向组合。
        return next(((a, b, columns) for a in options for b in second
                     if shared_stances(options[a][0], second[b][0]) and
                     (columns := side_columns(border, sprites, (left, right), (options[a][1], second[b][1]))) is not None), None)

    pair = match_pair(first)
    # 第 29 关镜头 (16,18) 可能仅在对白两侧露出切换后的水色。完整地形块匹配仍须核对边列。
    if (not pair and scene.water and {key[0] for key in second} == {(16, 18)}
            and all(key[0] == (16, 18) for key in first)):
        split = True if border == 112 else water_split(left, *scene.water)
        if split:
            candidates = scene.fit(sprites, left, border, split=split)
            pair = match_pair(candidates)
            if pair:
                first = candidates
    predicted = left.copy()
    evidence = dict(original=list(first), sdl=list(second), overlays={})
    if pair:
        a, b, columns = pair
        screen = second[b][1]
        for box, _ in blocks(border):
            predicted.paste(screen.crop(box), box[:2])
        y, end = (4, 88) if border == 2 else (112, 196)
        for x in (4, 315):
            predicted.paste(screen.crop((x, y, x+1, end)), (x, y))
        for box, strip, _ in columns:
            predicted.paste(strip, box[:2])
        evidence["side_columns"] = [dict(box=box, poses=poses) for box, _, poses in columns]
        evidence.update(camera=a[0], actors=[dict(at=pos, original=ids, sdl=second[b][0][pos])
                                            for pos, ids in first[a][0].items()])
    for key in ("arrow", "portrait"):
        pos = page[key+"_position"]
        if pos:
            result = overlay_pair(left, right, pos, page[key+"s"])
            if result:
                resource, hits = result
                predicted.paste(resource, pos)
                evidence["overlays"][key] = hits
    return dict(raw=differing(left, right), remaining=differing(predicted, right),
                bbox=ImageChops.difference(predicted, right).getbbox(), **evidence)


def credit_rows(pair, sessions, ending):
    """分别按名册重建两端首尾人物卡。姿态可不同，至少须有一组相同的传记文字。"""
    names = ("credits-first", "credits-last")
    screens, cards = {}, {}
    for side in ("original", "sdl"):
        points = [p for p in sessions[side]["checkpoints"]
                  if p["name"].startswith("credits-") and "-wgc-retry-" not in p["name"]]
        if tuple(p["name"] for p in points) != names:
            raise ValueError("missing or out-of-order credit card")
        folder = Path(pair[side]["directory"])
        screens[side] = {p["name"]: checked_frame(p, folder/(p["name"]+".bmp")) for p in points}
        cards[side] = ending.check_cards(screens[side])
        for card in cards[side].values():
            card["matches"] = [list(match) for match in card["matches"]]
        # 早期报告未归档整卡解析。凡有解析的报告均须与重新解码的结果一致。
        if "cards" in pair[side] and pair[side]["cards"] != cards[side]:
            raise ValueError("credit card evidence changed")
    rows = []
    for name in names:
        left, right = (cards[side][name] for side in ("original", "sdl"))
        shared = {m[2] for m in left["matches"]} & {m[2] for m in right["matches"]}
        if not shared or any(left[k] != right[k] for k in ("raw", "unit", "text")):
            raise ValueError("different credit subject or biography")
        frames = [screens[side][name] for side in ("original", "sdl")]
        count = differing(*frames)
        bbox = ImageChops.difference(*frames).getbbox()
        recorded = [r for r in pair["frames"]["different"] if r["name"] == name]
        if [(r["pixels"], r["bbox"]) for r in recorded] != ([(count, list(bbox))] if count else []):
            raise ValueError("credit image difference changed")
        rows.append(dict(name=name, raw=count, remaining=0, original=left, sdl=right, fragments=sorted(shared)))
    return rows


def explain_pair(path, image, assets, sprites, game_hash, prior=None):
    pair = load_json(path)
    name = pair["source"]["case"]
    sessions = {k: checked_session(pair[k], k) for k in ("original", "sdl")}
    if (sessions["sdl"]["exe_sha256"] != game_hash or not pair["same_result"] or
            pair["frames"]["original_only"] or pair["frames"]["sdl_only"]):
        raise ValueError("wrong candidate or unpaired evidence")
    argv = sessions["original"]["argv"]
    source = ORIGINAL.parent/argv[argv.index("--source")+1]
    extra = ORIGINAL.parent/argv[argv.index("--reinforcement")+1] if "--reinforcement" in argv else None
    defeat = argv[argv.index("--defeat-slot")+1] if "--defeat-slot" in argv else None
    if defeat is not None and defeat != "15+59":
        defeat = int(defeat)
    oracle = StageVictory(source, name, defeat_slot=defeat, reinforcement=extra)
    if pair["source"] != oracle.identity:
        raise ValueError("unconfirmed source or route")
    entry = "--hotel" in argv
    if entry:
        from fd2_settlement_evidence import prepare_reload
        if "--entry" in argv or defeat is not None:
            raise ValueError("expected a deployment, not a restart or defeat")
        oracle.image = image
        _, receipt, prepared = prepare_reload(ORIGINAL.parent/argv[argv.index("--hotel")+1], oracle)
        pages = prepared["pages"]
        prefix = "entry-wait-"
        story = [f"{prefix}{i:02d}-fragment{page['fragment']}" for i, page in enumerate(pages)]
    else:
        receipt, pages, prefix = oracle.identity, oracle.pages, "story-"
        story = [f"{prefix}{i:02d}" for i in range(len(pages))]
    checkpoints = {}
    for side, session in sessions.items():
        points = [pt for pt in session["checkpoints"] if pt["name"].startswith(prefix)
                  and "-wgc-retry-" not in pt["name"]]
        if session["source"] != receipt or [p["name"] for p in points] != story:
            raise ValueError("missing or out-of-order page")
        checkpoints[side] = points
    raw = {d["name"]: d for d in pair["frames"]["different"]}
    skipped = set()
    if prior is not None:
        for old in prior:
            previous, = old["cases"]
            if (previous["pair"] != sha(path) or old["game"] != game_hash or
                    previous["case"] != name or previous["pages"] != len(story)):
                raise ValueError("prior result from a different run")
            for row in previous["rows"]:
                if row["name"] not in story or raw[row["name"]]["pixels"] != row["raw"]:
                    raise ValueError("prior page has different raw comparison")
                if not row["remaining"]:
                    skipped.add(row["name"])
    fields, scenes, results = {}, {}, []
    for i, page in enumerate(pages):
        key = story[i]
        if key not in raw or key in skipped:
            continue
        frames = []
        for side, points in checkpoints.items():
            point = points[i]
            if any(point[k] != page[k] for k in ("stage", "fragment", "token_offset", "portrait_id")):
                raise ValueError("wrong page identity")
            folder = Path(pair[side]["directory"])
            file = Path(point["series_frame"]["path"]) if "series_frame" in point else folder/(key+".bmp")
            frames.append(checked_frame(point, file))
        stage = page["stage"]
        # 片段 14 前 next_stage(23)，片段 17 前 map_replace(69,23) 并重建背景。
        layout = 23 if not entry and stage == 22 and page["fragment"] == 17 else stage
        if layout not in fields:
            fields[layout] = Field(ORIGINAL, assets, layout)
        field = fields[layout]
        cameras = None if entry else CAMERAS.get(stage)
        if cameras is None:
            left, right = (field.camera(f) for f in frames)
            fallback = (ENTRY_CAMERAS if entry else SCRIPT_CAMERAS).get(stage, ())
            cameras = (left,) if left and left == right else fallback
        panel = stage == 12 and defeat in (59, "15+59") and page["fragment"] == 2
        identity = stage, layout, cameras, panel
        if identity not in scenes:
            scenes[identity] = Scene(assets, image, stage, oracle.before, field=field, cameras=cameras,
                                     panel=panel, cursor=panel and defeat == 59, entry=entry)
        result = rebuild(scenes[identity], sprites, page, *frames)
        if (result["raw"] != raw[key]["pixels"] or
                list(ImageChops.difference(*frames).getbbox() or ()) != raw[key]["bbox"]):
            raise AssertionError("raw difference changed")
        results.append(dict(name=key, stage=stage, fragment=page["fragment"], **result))
    credits = credit_rows(pair, sessions, oracle.ending) if pair["source"].get("terminal") else []
    return dict(case=name, entry=entry, defeat_slot=defeat, pair=sha(path), pages=len(story), credits=credits,
                previously_reconstructed=len(skipped),
                different=len(results),
                reconstructed=sum(r["remaining"] == 0 for r in results),
                raw=sum(r["raw"] for r in results), remaining=sum(r["remaining"] for r in results), rows=results)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", required=True, type=Path)
    parser.add_argument("--image", required=True, type=Path)
    parser.add_argument("--prior", type=Path, action="append", default=[],
                        help="同一配对的早期复核结果，跳过已能重建的页")
    parser.add_argument("pairs", type=Path, nargs="+")
    args = parser.parse_args()
    game = sha(args.game)
    image, fixups = checked_image(ORIGINAL/"FD2.EXE", args.image)
    assets = round_assets(ORIGINAL)
    sprites = Stances((ORIGINAL/"FDICON.B24").read_bytes(), assets["palette"])
    prior = [load_json(path) for path in args.prior]
    if prior and (len(args.pairs) != 1 or any(p["image"] != sha(args.image) for p in prior)):
        raise ValueError("prior results require one pair and the same image")
    cases = [explain_pair(path, image, assets, sprites, game, prior) for path in args.pairs]
    if len({(r["case"], r["defeat_slot"], r["entry"]) for r in cases}) != len(cases):
        raise ValueError("duplicate route")
    print(json.dumps(dict(scope="Different story pages and both ending cards. Exact matches do not verify clocks.",
                          game=game, image=sha(args.image), fixups=fixups,
                          prior=[sha(p) for p in args.prior], cases=cases), indent=2))
    return int(any(r["remaining"] for r in cases))


if __name__ == "__main__":
    raise SystemExit(main())
