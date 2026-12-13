"""按关卡、存档镜头和实际单位定位战场像素差异。结果不覆盖原始整帧或帧间计时。"""

import argparse
from collections import Counter, defaultdict
from functools import lru_cache
from hashlib import sha256
import json
from pathlib import Path
import struct

import numpy as np
from PIL import ImageChops

from analyze_fd2_opening_frames import Field, number, rgb
from analyze_fd2_story_frames import checked_frame, terrain_layers, water_layers
from fd2_chest58_evidence import BOXES, prepare_chest
from fd2_field_overlays import adjacent_frames, entry_cursor, overlays, stance_change
from fd2_opening_evidence import ORIGINAL, sha
from fd2_opening_oracle import portraits
from fd2_original_cpu import checked_image
from fd2_save_checks import decode_save
from fd2_stage_settlement import StageVictory, checked_session
from original_reference import load_json
from run_original_comparison import archive_entry, decode_image
from run_original_end_turn import META, STRIDE, UNITS, round_assets
from run_original_player import acted_sprite, sheet_frame


def fixture(pair, sessions):
    source = pair["source"]
    left = pair["original"]
    argv = sessions["original"]["argv"]
    if sessions["sdl"]["source"] != sessions["original"]["source"]:
        raise ValueError("different playthrough sources")
    if "measurement" in left or "comparison" in left:
        stage = source["stage"]+1
        filename = f"stage{stage}-entry-measured.SAV" if "measurement" in left else "measured.SAV"
        file = Path(left["directory"])/filename
        if sha(file) != left["save_sha256"] or not pair["same_result"]:
            raise ValueError("changed field measurement")
        plain = decode_save(file)
        campaign = left.get("measurement", left.get("comparison"))
        if plain[META+2] != stage or campaign["stage"] != stage:
            raise ValueError("wrong stage after deployment")
        return plain
    # 归档参数相对于仓库根目录。CTest 从单独的生成目录启动。
    path = ORIGINAL.parent/argv[argv.index("--source")+1]
    if "box" in source:
        _, plain, identity = prepare_chest(path, source["box"], source["choice"])
    else:
        extra = ORIGINAL.parent/argv[argv.index("--reinforcement")+1] if "--reinforcement" in argv else None
        route = StageVictory(path, source["case"], source.get("defeat_slot"), extra)
        plain, identity = route.before, route.identity
    if identity != source or any(s["pre_start_save"] != identity["fixture_sha256"] for s in sessions.values()):
        raise ValueError("changed battle fixture")
    return plain


def dac(field, plane):
    """地形先合成，范围查表和水色查表分别保留。"""
    indices = np.array(plane)
    base = np.array(field.palette, dtype=np.uint8).reshape(256, 3)
    base |= base >> 6
    for phase in range(16 if any(plane.histogram()[224:240]) else 1):
        palette = base.copy()
        palette[224:240] = np.roll(np.array(field.colors), -phase, axis=0)
        yield indices, palette


class View:
    def __init__(self, image, field, camera, opened):
        self.field = field
        if opened:
            for i, (x, y, _) in enumerate(BOXES):
                if field.layout[x, y] != (44 if i == 2 else 46):
                    raise ValueError("unexpected closed chest")
                field.layout[x, y] += 1
        meta = archive_entry((ORIGINAL/"FDFIELD.DAT").read_bytes(), 3*field.stage+1)
        attrs = archive_entry((ORIGINAL/"FDSHAP.DAT").read_bytes(), 2*meta[0]+1)
        flags = {attrs[4*field.layout[camera[0]+x, camera[1]+y]] & 0x1c for x in range(13) for y in range(8)}
        if any(v & 16 for v in flags) and any(v & 12 for v in flags):
            raise ValueError("mixed terrain phases")
        self.layers, self.gaps = {}, {}
        self.wave_colors = np.asarray(field.colors, dtype=np.uint8)
        self.sequence = image[0x51a97:0x51a97+20]

        @lru_cache(maxsize=None)
        def gaps(index):
            skipped = bytearray()
            sheet_frame(field.sheet, index, alternating_gaps=skipped)
            return np.frombuffer(skipped, np.uint8).reshape(24, 24)

        for phase in range(2 if any(flags) else 1):
            pixels = np.zeros((192, 312), dtype=bool)
            for y in range(8):
                for x in range(13):
                    index = field.layout[camera[0]+x, camera[1]+y]
                    mode = attrs[4*index]
                    index += 2*phase if mode & 8 else phase if mode & 20 else 0
                    pixels[24*y:24*y+24, 24*x:24*x+24] = gaps(index)
            self.gaps[phase] = pixels
            for i, layer in enumerate(terrain_layers(field, camera, image, attrs, phase, render=dac)):
                self.layers[phase, i] = layer
        self.indices = {}

    def tint(self, key, table, y, x):
        colors = self.layers[key][0][y, x]
        return np.where(self.gaps[key[0]][y, x], colors, table[colors])

    def anchors(self, frame, table):
        # 以同位置整格的全部像素独立确认底图，拒绝互相冲突的地形相位。
        hits, known = 0, None
        for x in range(0, 312, 24):
            for y in range(0, 192, 24):
                tile = frame[y:y+24, x:x+24].tobytes()
                if (x, y) not in self.indices:
                    lookup = defaultdict(set)
                    for key, (indices, palette) in self.layers.items():
                        lookup[palette[indices[y:y+24, x:x+24]].tobytes()].add(key)
                    self.indices[x, y] = lookup
                matches = self.indices[x, y].get(tile)
                if not matches and table is not None:
                    matches = {k for k, (_, p) in self.layers.items()
                               if p[self.tint(k, table, slice(y, y+24), slice(x, x+24))].tobytes() == tile}
                if matches:
                    hits += 1
                    known = set(matches) if known is None else known & matches
                    if not known:
                        break
        return sorted(known) if hits >= 2 and known else []

    def adjacent(self, start, end):
        """只允许正向的下一相位。地形、水色、卷轴的周期来自各自的原版资源。"""
        if start == end:
            return False
        terrain, a = start
        other, b = end
        if other not in (terrain, (terrain+1) % 2):
            return False
        if self.field.stage == 23:
            return b == (a+1) % 192
        if self.field.stage == 29:
            return (b//16 in (a//16, (a//16+1) % 16) and b%16 in (a%16, (a+1) % 16))
        return b in (a, (a+1) % 16)

    def scanline_anchors(self, frame, table, covered=None, edges=False):
        # 跨扫描行时以同一水平位置的完整 24 像素条求交。仅在没有全帧单一解时
        # 允许一次相邻切换。未知遮挡不提供相位证据，变化仍须在完整画面上逐像素核对。
        if self.field.stage not in (14, 16, 23, 25, 27, 28, 29):
            return []
        strips = frame.reshape(192, 13, 24, 3)
        support = []
        for key, (a, palette) in self.layers.items():
            known = (palette[a].reshape(strips.shape) == strips).all(axis=(2, 3))
            if table is not None:
                tinted = self.tint(key, table, slice(None), slice(None))
                known |= (palette[tinted].reshape(strips.shape) == strips).all(axis=(2, 3))
            if covered is not None:
                known &= ~covered.reshape(192, 13, 24).any(axis=2)
            if edges:
                # 421 框内只看两侧各一列，须同时命中两侧所有可见的背景像素。
                exposed = (palette[a[108:, (0, -1)]] == frame[108:, (0, -1)]).all(axis=(1, 2))
                known[108:] = exposed[:, None]
            support.append(known)
        masks = np.stack(support)
        fits = (masks | ~masks.any(axis=0)).all(axis=2)
        if fits.all(axis=1).any() or not fits.any(axis=0).all():
            return []
        # high 和 low 是新相位的首行，以地图左上为原点。
        before, after = {}, {}
        for key, rows in zip(self.layers, fits):
            failed = np.flatnonzero(~rows)
            if rows[0]:
                before[key] = int(failed[0])
            if rows[-1]:
                after[key] = int(failed[-1])+1
        return [(a, b, cut) for a, high in before.items() for b, low in after.items()
                if low <= high and self.adjacent(a, b) for cut in range(low, high+1)]

    def range_transition(self, keys, frame, tables, index):
        """原版整条颜色证据冲突时，只允许 0x51a97 中相邻的两张表在一行交接。"""
        if index is None or len(keys) != 1 or len(keys[0]) != 2:
            return None
        key, = keys
        indices, palette = self.layers[key]
        observed = frame.reshape(192, 13, 24, 3)
        plain = (palette[indices].reshape(observed.shape) == observed).all(axis=(2, 3))
        strip = []
        for table in tables[:max(self.sequence)+1]:
            mapped = self.tint(key, table, slice(None), slice(None))
            strip.append((palette[mapped].reshape(observed.shape) == observed).all(axis=(2, 3)) & ~plain)
        hits = np.stack(strip)
        valid = (hits | ~hits.any(axis=0)).all(axis=2)
        if valid.all(axis=1).any() or not valid.any(axis=0).all():
            return None
        options = []
        for a, b in set(zip(self.sequence, self.sequence[1:]+self.sequence[:1])):
            if index not in (a, b):
                continue
            high = int(np.flatnonzero(~valid[a])[0])
            low = int(np.flatnonzero(~valid[b])[-1])+1
            if low <= high:
                options.append((a, b, low, high))
        return options[0] if len(options) == 1 else None

    def range_evidence(self, frame, point, tables):
        # 第 28 关焦点上方的探测格可同时匹配多张表。取所有完整格的交集。
        # 还要排除地形本色，并核实原回执的表与新表在该格未被角色遮住的 18 行等价。
        x, y, width, height = point["range_roi"]
        if width != 24 or height != 24 or x not in range(4, 316, 24) or y not in range(4, 196, 24):
            raise ValueError("bad range probe")
        probe = np.s_[y-4:y+14, x-4:x+20]
        source = frame.reshape(8, 24, 13, 24, 3)
        ground = np.zeros((8, 13), bool)
        support = np.zeros((max(self.sequence)+1, 8, 13), bool)
        aliases = set()
        for key, (a, palette) in self.layers.items():
            ground |= (palette[a].reshape(source.shape) == source).all(axis=(1, 3, 4))
            for index in range(len(support)):
                colored = palette[self.tint(key, tables[index], slice(None), slice(None))]
                support[index] |= (colored.reshape(source.shape) == source).all(axis=(1, 3, 4))
                if np.array_equal(colored[probe], frame[probe]):
                    aliases.add(index)
        known = ~ground & support.any(axis=0)
        options = [i for i in aliases if support[i][known].all()]
        if lut(point) not in aliases or len(options) != 1 or known.sum() < 2:
            return None
        return dict(probe=sorted(aliases), tiles=int(known.sum()), index=options[0])

    def chest_water(self, frame, table, key, focus):
        """联动箱颜色查表后在水色区。用未被角色盖住的箱子独立确定同帧是否有一次切换。"""
        if self.field.stage != 25 or table is None or len(key) != 2:
            return None
        mapped = self.tint(key, table, slice(None), slice(None))
        water = (mapped >= 224) & (mapped < 240)
        fx, fy = focus[0]-4, focus[1]-4
        water[max(fy-6, 0):fy+24, fx:fx+24] = False
        rows, columns = np.nonzero(water)
        allowed = np.ones((16, 192), bool)
        for shift in range(16):
            colors = self.wave_colors[(mapped[rows, columns]-224+shift) % 16]
            allowed[shift, rows[(colors != frame[rows, columns]).any(axis=1)]] = False
        if allowed.all(axis=1).any():
            return None
        changes = []
        for shift in range(16):
            high = int(np.flatnonzero(~allowed[shift])[0])
            low = int(np.flatnonzero(~allowed[(shift+1) % 16])[-1])+1
            if low <= high:
                changes.append((shift, low, high))
        return changes[0] if len(changes) == 1 else None

    def variants(self, keys, x, y, table, transition=None, water_change=None):
        candidates = {}
        for key in keys:
            first = key if len(key) == 2 else key[0]
            a, p = self.layers[first]
            colors = a[y, x]
            base = p[colors]
            tint = self.tint(first, table, y, x) if table is not None else colors
            colored = base if table is None else p[tint]
            if len(key) == 3:
                _, other, cut = key
                lower = y >= cut
                b, q = self.layers[other]
                next_colors = b[y[lower], x[lower]]
                base[lower] = q[next_colors]
                if table is not None:
                    tint[lower] = self.tint(other, table, y[lower], x[lower])
                    colored[lower] = q[tint[lower]]

            def add(label, image, indices):
                # 第 5、25 关等的底图不含水色，范围表却能把普通颜色映入 224..239。
                # 查色后的整帧只允许一个原版水色相位，保留与波纹相位分开的证据。
                water = (indices >= 224) & (indices < 240)
                changes = table is not None and water.any() and not ((a >= 224) & (a < 240)).any()
                if changes and water_change:
                    shift, low, high = water_change
                    shifts = [(shift, cut) for cut in range(low, high+1)]
                else:
                    shifts = [(shift, None) for shift in range(16 if changes else 1)]
                for shift, cut in shifts:
                    variant, layers = image, label
                    if changes:
                        variant = image.copy()
                        later = (y[water] >= cut) if cut is not None else 0
                        variant[water] = self.wave_colors[(indices[water]-224+shift+later) % 16]
                        layers = dict(source=label, water=shift)
                        if cut is not None:
                            layers["change"] = cut
                    fingerprint = base.tobytes(), variant.tobytes()
                    if fingerprint not in candidates:
                        candidates[fingerprint] = ([], base, variant)
                    candidates[fingerprint][0].append(layers)

            if transition:
                (i, j, low, high), tables = transition
                upper, lower = [self.tint(first, tables[k], y, x) for k in (i, j)]
                for cut in range(low, high+1):
                    mapped = np.where(y < cut, upper, lower)
                    add(dict(terrain=key, lut=[i, j, cut]), p[mapped], mapped)
            else:
                add(key, colored, tint)
        return list(candidates.values())


def compare_layers(screens, sides, x, y, actors, covered=None):
    """同一格在两端必须同属范围内或范围外。只核实际改变的像素。"""
    if covered is None:
        covered = np.zeros((2, len(x)), bool)
    ground = np.logical_and.reduce([covered[i] | (sides[i][1] == screens[i]).all(axis=1) for i in range(2)])
    color = np.logical_and.reduce([covered[i] | (sides[i][2] == screens[i]).all(axis=1) for i in range(2)])
    bad = ~(ground | color)
    positions = {}
    for box, variants in actors:
        left, top = box
        inside = (x >= left) & (x < left+24) & (y >= top) & (y < top+24)
        if not np.any(inside & bad):
            continue
        dx, dy = x[inside]-left, y[inside]-top
        options = []
        fits = []
        for side, frame, front in zip(sides, screens, covered):
            matches = []
            for pose, sprite, mask in variants:
                active = mask[dy, dx]
                ink = sprite[dy, dx]
                visible = (ink == frame[inside]).all(axis=1)
                matches.append((pose, *[front[inside] | np.where(active, visible, (layer[inside] == frame[inside]).all(axis=1))
                                         for layer in side[1:]]))
            fits.append(matches)
        for a, ga, ca in fits[0]:
            for b, gb, cb in fits[1]:
                g, c = ga & gb, ca & cb
                if (g | c).all():
                    options.append((a, b, g, c))
        if options:
            # 仅取可完整解释该块的解。显示所有相容站姿，绝不按像素误差选近似图。
            a, b, ground[inside], color[inside] = options[0]
            positions[str(box)] = [[a, b] for a, b, _, _ in options]
    cells = (y//24)*13+x//24
    conflict = np.intersect1d(np.unique(cells[ground & ~color]), np.unique(cells[color & ~ground]))
    unresolved = ~(ground | color) | np.isin(cells, conflict)
    return unresolved, positions, sorted(set(int(i) for i in cells[color & ~ground]))


def lut(point):
    if point["kind"] == "movement_range":
        return point["phase"][0]
    value = point.get("range_lut")
    if isinstance(value, dict):
        value = value.get("phase")
    return value[0] if isinstance(value, list) else value


def chest_face(stage, points, frames, palette):
    """只认第 25 关联动宝箱 421 询问框两端完整匹配的 DATO 头像。"""
    if stage != 25 or not all(p["kind"] == "loot_choice" for p in points):
        return None
    phases = tuple(p["portrait"]["frame"] for p in points)
    if phases[0] == phases[1]:
        return None
    faces = portraits(ORIGINAL, 0, palette, True, frames=phases)
    if all(f.crop((8, 115, 88, 195)).tobytes() == rgb(face).tobytes() for f, face in zip(frames, faces)):
        return phases
    return None


class FieldFrames:
    def __init__(self, image):
        self.assets = round_assets(ORIGINAL)
        self.icons = (ORIGINAL/"FDICON.B24").read_bytes()
        self.image = image
        sheet = archive_entry((ORIGINAL/"FDOTHER.DAT").read_bytes(), 5)
        start, end = struct.unpack_from("<II", sheet, 6+4*130)
        self.preview = decode_image(sheet[start:end]).crop((6, 5, 30, 29))
        self.preview.putpalette(self.assets["palette"])
        data = archive_entry((ORIGINAL/"FDOTHER.DAT").read_bytes(), 3)
        count, = struct.unpack_from("<H", data, 4)
        positions = [*struct.unpack_from(f"<{count}I", data, 6), len(data)]
        if any(b-a != 256 for a, b in zip(positions, positions[1:])):
            raise ValueError("invalid range tables")
        self.tables = [np.frombuffer(data[a:b], np.uint8) for a, b in zip(positions, positions[1:])]

    @lru_cache(maxsize=2)
    def view(self, stage, camera, opened):
        field = Field(ORIGINAL, self.assets, stage)
        return View(self.image, field, camera, opened)

    @lru_cache(maxsize=2048)
    def sprite(self, frame, acted):
        icon = sheet_frame(self.icons, frame)
        if acted:
            icon = acted_sprite(icon)
        icon.putpalette(self.assets["palette"])
        return np.asarray(rgb(icon)), np.asarray(icon) != 0

    def actors(self, state, camera, waited):
        positions = defaultdict(list)
        for raw in range(state[META+1]):
            unit = state[UNITS+raw*STRIDE:UNITS+(raw+1)*STRIDE]
            x, y = unit[0]-camera[0], unit[1]-camera[1]
            if unit[5] & 1 or not (0 <= x < 13 and 0 <= y <= 8):
                continue
            offset = unit[7]*12+unit[3]*3
            positions[x*24, y*24-6].append((offset, bool(unit[5] & 128) or (waited and raw == 0)))
        for pos, ids in positions.items():
            if len(ids) == 1:
                first, acted = ids[0]
                yield pos, [(n, *self.sprite(n, acted)) for n in range(first, first+3)]

    def focus(self, points, state):
        focus = []
        for point in points:
            actor = point.get("actor")
            pos = point.get("focus_screen") or (actor.get("focus_screen") if isinstance(actor, dict) else None)
            if not pos:
                pos = [4+24*i for i in state[META+7:META+9]]
            focus.append(tuple(pos))
        if focus[0] != focus[1]:
            raise ValueError("different focus")
        return focus[0]

    def panel(self, view, state, focus, frames):
        # field_cell_info_panel_draw @0x1acf3。小图固定朝向，透明地形露出面板。
        col, row = ((v-4)//24 for v in focus)
        pos = state[META+3]+col, state[META+4]+row
        field = view.field
        ground = field.draw(self.preview, field.tile(field.layout[pos]))
        variants = {}
        actor = None
        for raw in range(state[META+1]):
            unit = state[UNITS+raw*STRIDE:UNITS+(raw+1)*STRIDE]
            if unit[5] & 1 or tuple(unit[:2]) != pos:
                continue
            actor = raw
            for phase in range(3):
                icon = sheet_frame(self.icons, unit[7]*12+phase)
                base = field.draw(ground, icon)
                first = 31 if unit[64:66] == unit[66:68] else 42
                number(base, field.ui, int.from_bytes(unit[64:66], "little"), 3, 16, first, 3)
                for water, image in enumerate(water_layers(field, base)):
                    variants[phase, water] = image.tobytes()
            break
        if actor is None:
            for water, image in enumerate(water_layers(field, ground)):
                variants[None, water] = image.tobytes()
        for px in (11, 252):
            box = px, 166, px+24, 190
            hits = [[n for n, variant in variants.items() if f.crop(box).tobytes() == variant] for f in frames]
            if all(hits) and not set(hits[0]).intersection(hits[1]):
                return dict(at=px, poses=hits, actor=actor)
        return None

    def analyze(self, frames, points, state, opened, extra=None):
        stage = state[META+2]
        camera = tuple(state[META+3:META+5])
        indices = [lut(p) for p in points]
        if any(i is None for i in indices) != all(i is None for i in indices):
            raise ValueError("range on only one side")
        view = self.view(stage, camera, opened)
        images = [np.asarray(f)[4:196, 4:316] for f in frames]
        evidence = [view.range_evidence(f, p, self.tables) if stage == 28 and "range_roi" in p else None
                    for f, p in zip(images, points)]
        resolved = [e["index"] if e else i for e, i in zip(evidence, indices)]
        tables = [self.tables[i] if i is not None else None for i in resolved]
        y, x = np.nonzero((images[0] != images[1]).any(axis=2))
        raw = int(np.count_nonzero((np.asarray(frames[0]) != np.asarray(frames[1])).any(axis=2)))
        outside = raw-len(x)
        focus = self.focus(points, state)
        masks, border, foreground = overlays(view.field, self.image, state, focus, frames, points, extra)
        panel = self.panel(view, state, focus, frames)
        if panel:
            keep = ~((x >= panel["at"]-4) & (x < panel["at"]+20) & (y >= 162) & (y < 186))
            x, y = x[keep], y[keep]
        face = chest_face(stage, points, frames, self.assets["palette"])
        if face:
            keep = ~((x >= 4) & (x < 84) & (y >= 111) & (y < 191))
            x, y = x[keep], y[keep]
        observed = [f[y, x] for f in images]
        covered = masks[:, y, x]
        anchors = [view.anchors(f, t) for f, t in zip(images, tables)]
        # DOSBox-X 的 WGC 原始帧可能跨两次画面更新。SDL 保持全帧单相位要求。
        split = view.scanline_anchors(images[0], tables[0], masks[0],
                                      edges=stage == 25 and points[0]["kind"] == "loot_choice")
        if split:
            anchors[0] = split
        change = view.range_transition(anchors[0], images[0], self.tables, resolved[0])
        water = None
        if len(anchors[0]) == 1 and points[0]["kind"] == "movement_range":
            water = view.chest_water(images[0], tables[0], anchors[0][0], focus)
        variants = [view.variants(k, x, y, t, (change, self.tables) if change and i == 0 else None,
                                  water if i == 0 else None)
                    for i, (k, t) in enumerate(zip(anchors, tables))]
        highlight = None
        if points[0]["kind"] == "player_command_resource_overlay":
            # 0x179d5 的同一命令可在普通与高亮间切换。记录两侧资源编号，不推断默认选择。
            l, r = [point["matches"] for point in points]
            changed = [i for i in range(4) if l[i]["frame"] != r[i]["frame"]]
            if len(changed) == 1 and all(a["position"] == b["position"] for a, b in zip(l, r)):
                i, = changed
                if {l[i]["frame"], r[i]["frame"]} == {3*i, 3*i+1}:
                    highlight = dict(slot=i, frames=[l[i]["frame"], r[i]["frame"]])
            for side, point in zip(variants, points):
                # 上方图标的最后六行可能被当前角色覆盖。
                for i in {0, highlight["slot"]} if highlight else (0,):
                    command = point["matches"][i]
                    icon = self.assets["commands"][command["frame"]]
                    dx, dy = x+4-command["position"][0], y+4-command["position"][1]
                    mask = (dx >= 0) & (dy >= 0) & (dx < icon.width) & (dy < icon.height)
                    mask[mask] = np.asarray(icon)[dy[mask], dx[mask]] != 0
                    for _, a, b in side:
                        a[mask] = b[mask] = np.asarray(rgb(icon))[dy[mask], dx[mask]]
        report = dict(stage=stage, camera=camera, raw=raw, lut=indices, anchors=anchors, foreground=foreground,
                      range_transition=change, range_evidence=evidence, command_highlight=highlight, water=water,
                      outside=outside, focus=focus, panel=panel, face=face, remaining=len(x)+outside-border)
        outside -= border
        if not all(variants):
            report["issue"] = "terrain anchors"
            return report
        actors = list(self.actors(state, camera, points[0]["name"] == "acted"))
        cursor = self.assets["cursor"]
        if len(anchors[0]) == 1 and len(anchors[0][0]) == 2 and tables[0] is None:
            if points[0]["name"] == "measurement-parent-upper":
                shift = stance_change(observed[0], variants[0][0][1], x, y, actors)
                if shift:
                    foreground.update(stance=shift[0], timing_verified=False)
                    covered[0] |= shift[1]
            if "next_panels" in foreground and focus[1] >= 10:
                indices_map, palette = view.layers[anchors[0][0]]
                handoff = entry_cursor(images[0], palette[indices_map], focus, cursor, actors)
                if handoff:
                    foreground["cursor_transition"] = handoff
                    a, b, c, d = handoff["region"]
                    covered[0] |= (x >= a) & (x < c) & (y >= b) & (y < d)
        dx, dy = x+4-focus[0], y+4-focus[1]
        inside = (dx >= 0) & (dx < 24) & (dy >= 0) & (dy < 24)
        mark = inside.copy()
        mark[inside] = np.asarray(cursor)[dy[inside], dx[inside]] != 0
        for left in variants[0]:
            for right in variants[1]:
                bad, poses, cells = compare_layers(observed, (left, right), x, y, actors, covered)
                if (mark & bad).any():
                    stamped = []
                    for keys, base, tinted in (left, right):
                        a, b = base.copy(), tinted.copy()
                        a[mark] = b[mark] = np.asarray(rgb(cursor))[dy[mark], dx[mark]]
                        stamped.append((keys, a, b))
                    cursor_bad, cursor_poses, colored = compare_layers(observed, stamped, x, y, actors, covered)
                    if not cursor_bad.any():
                        bad, poses, cells = cursor_bad, cursor_poses, colored
                        report["cursor"] = True
                if not np.any(bad):
                    report.update(remaining=outside, layers=[left[0], right[0]], poses=poses, range_cells=cells)
                    if outside:
                        report["issue"] = "outside field"
                    return report
                if all(len(v) == 1 for v in variants):
                    xx, yy = x[bad]+4, y[bad]+4
                    report.update(remaining=len(xx)+outside, poses=poses, range_cells=cells,
                                  bbox=list(map(int, (min(xx), min(yy), max(xx)+1, max(yy)+1))))
        report["issue"] = "unresolved changes"
        return report


def scope(digest, pair, skipped):
    return [r for r in pair["frames"]["different"] if not r["name"].startswith(("entry-wait-", "story-", "credits-"))
            and (digest, r["name"]) not in skipped]


def process(path, digest, selected, engine):
    if sha(path) != digest:
        raise ValueError("changed pair")
    pair = load_json(path)
    sessions = {kind: checked_session(pair[kind], kind) for kind in ("original", "sdl")}
    state = fixture(pair, sessions)
    rows = []
    for item in selected:
        name = item["name"]
        images, points = [], []
        for kind, session in sessions.items():
            point, = [p for p in session["checkpoints"] if p["name"] == name]
            directory = Path(pair[kind]["directory"])
            file = Path(point["series_frame"]["path"]) if "series_frame" in point else directory/(name+".bmp")
            images.append(checked_frame(point, file))
            points.append(point)
        if (points[0]["kind"] != points[1]["kind"] or
                list(ImageChops.difference(*images).getbbox()) != item["bbox"]):
            raise ValueError("wrong checkpoint or different bounding box")
        opened = name == "acted" and pair["source"].get("choice") == "take"
        result = engine.analyze(images, points, state, opened, adjacent_frames(pair, sessions, name))
        if item["pixels"] != result["raw"]:
            raise ValueError("raw pixel count changed")
        rows.append(dict(name=name, **result))
    return dict(pair=digest, path=str(path), source=sha256(state).hexdigest(),
                game=sessions["sdl"]["exe_sha256"], rows=rows)


def menu_results(image, filename, digest):
    """只重新定位修复后实际补采的结果页，不拼接为一套新候选。"""
    check = load_json(filename)
    pending = {r["after"]: r["current"]["report"] for r in check["cases"] if "current" in r}
    cases = []
    engine = FieldFrames(image)
    for path in sorted(filename.parent.glob("chest-*/pair.json")):
        key, pair = sha(path), load_json(path)
        if pending.pop(key) != pair["sdl"]["report_sha256"]:
            raise ValueError("chest candidate not in menu report")
        selected = [r for r in pair["frames"]["different"] if r["name"] == "result"]
        cases.append(process(path, key, selected, engine))
    if pending or len(cases) != check["retries"] or not cases:
        raise ValueError("missing new result captures")
    print(json.dumps(dict(inputs=sha(filename), image=digest, cases=cases), indent=2))
    return int(any(r["remaining"] for c in cases for r in c["rows"]))


def repaired_captures(reports, image):
    """保留旧版本差异。仅当新配对既无菜单残留又能解释结果帧时才跳过后续重算。"""
    latest, earlier = {}, None
    for menu, frames in reports:
        audit, pixels = load_json(menu), load_json(frames)
        if audit.get("prior") != earlier or pixels["inputs"] != sha(menu) or pixels["image"] != image:
            raise ValueError("inconsistent menu repair reports")
        earlier = sha(menu)
        cases = {c["pair"]: c for c in pixels["cases"]}
        for r in audit["cases"]:
            if "current" not in r:
                continue
            current = r["current"]
            rec = cases.pop(r["after"])
            file = Path(rec["path"])
            pair = load_json(file)
            if (sha(file) != r["after"] or rec["game"] != current["program"] or
                    pair["sdl"]["report_sha256"] != current["report"] or
                    [pair["source"]["box"], pair["source"]["choice"]] != r["case"] or
                    {v["name"]: v["raw"] for v in rec["rows"]} !=
                    {v["name"]: v["pixels"] for v in pair["frames"]["different"] if v["name"] == "result"}):
                raise ValueError("different menu result")
            key = tuple(r["case"])
            if key in latest and latest[key]["after"] != r["before"]:
                raise ValueError("menu retry not linked to previous candidate")
            original = latest[key]["original"] if key in latest else r["before"]
            cleared = not (current["menu_frames"] or current["uneven"] or current["visible"]["result"] or
                           any(v["remaining"] for v in rec["rows"]))
            latest[key] = dict(original=original, after=r["after"], game=rec["game"], cleared=cleared)
        if cases:
            raise ValueError("extra menu results")
    return {v["original"]: v for v in latest.values() if v["cleared"]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", type=Path, required=True)
    parser.add_argument("--story", type=Path)
    parser.add_argument("--prepare", type=Path)
    mode = parser.add_mutually_exclusive_group(required=True)
    mode.add_argument("--output", type=Path)
    mode.add_argument("--summary-only", action="store_true")
    mode.add_argument("--menu", type=Path)
    parser.add_argument("--prior", type=Path, action="append", default=[])
    parser.add_argument("--menu-repair", nargs=2, type=Path, action="append", default=[],
                        metavar=("MENU", "FRAMES"))
    args = parser.parse_args()
    image, fixups = checked_image(ORIGINAL/"FD2.EXE", args.image)
    if args.menu:
        if args.story or args.prepare or args.prior or args.menu_repair:
            parser.error("--menu needs only the menu report and --image")
        return menu_results(image, args.menu, sha(args.image))
    if not args.story or not args.prepare:
        parser.error("--story and --prepare are required for the stage inventory")
    story, prep = load_json(args.story), load_json(args.prepare)
    if prep["story"] != sha(args.story) or story["image"] != sha(args.image) or fixups != 7959:
        raise ValueError("wrong preparation or relocation identity")
    skipped = {(c["pair"], r["name"]) for c in prep["cases"] for r in c["rows"]}
    expected = {}
    for key, record in story["pairs"].items():
        path = Path(record["path"])
        if sha(path) != key:
            raise ValueError("changed pair")
        for item in scope(key, load_json(path), skipped):
            expected[key, item["name"]] = item["pixels"]
    observed = {}
    summary = dict(story=sha(args.story), prepare=sha(args.prepare), image=sha(args.image),
                   scope="Changed pixels only. No timing, visibility or rule sign-off.", prior=[], cases={})
    for old in args.prior:
        report = load_json(old/"summary.json")
        if any(report[k] != summary[k] for k in ("story", "prepare", "image", "prior")):
            raise ValueError("inconsistent prior reports")
        summary["prior"].append(sha(old/"summary.json"))
        for key, checksum in report["cases"].items():
            file = old/(key+".json")
            result = load_json(file)
            if (sha(file) != checksum or result["pair"] != key or result["game"] != story["pairs"][key]["game"]):
                raise ValueError("changed prior frame diagnosis")
            for row in result["rows"]:
                identity = key, row["name"]
                if (identity in skipped or expected[identity] != row["raw"] or
                        not 0 <= row["remaining"] <= row["raw"]):
                    raise ValueError("duplicate or changed diagnosis")
                observed[identity] = row
                if not row["remaining"]:
                    skipped.add(identity)
    repairs = repaired_captures(args.menu_repair, summary["image"])
    for key in repairs:
        if not observed[key, "result"]["remaining"]:
            raise ValueError("menu repair has no original residual")
        skipped.add((key, "result"))
    summary["menu_repairs"] = repairs
    if args.summary_only:
        if not observed or observed.keys() != expected.keys():
            raise ValueError("incomplete map inventory")
        remaining = [dict(pair=k, path=story["pairs"][k]["path"], **r)
                     for (k, _), r in observed.items() if r["remaining"]]
        summary.update(frames=len(observed), raw=sum(expected.values()), unresolved=len(remaining),
                       residual=sum(r["remaining"] for r in remaining), pending=remaining)
        summary["pending"] = [r for r in remaining if (r["pair"], r["name"]) not in skipped]
        print(json.dumps(summary, indent=2))
        return int(bool(summary["pending"]))
    root = (ORIGINAL.parent/"build/test-artifacts/runs").resolve(strict=True)
    out = args.output.resolve()
    if root not in out.parents or ORIGINAL.resolve() in out.parents:
        raise ValueError("new evidence directory required")
    engine = FieldFrames(image)
    totals = Counter()
    out.mkdir(parents=True, exist_ok=False)
    for key, record in story["pairs"].items():
        path = Path(record["path"])
        rows = scope(key, load_json(path), skipped)
        if not rows:
            continue
        result = process(path, key, rows, engine)
        target = out/(key+".json")
        target.write_text(json.dumps(result, indent=2), encoding="utf8")
        summary["cases"][key] = sha(target)
        totals.update(frames=len(rows), raw=sum(r["raw"] for r in result["rows"]),
                      unresolved=sum(bool(r["remaining"]) for r in result["rows"]),
                      remaining=sum(r["remaining"] for r in result["rows"]))
    summary["total"] = totals
    (out/"summary.json").write_text(json.dumps(summary, indent=2), encoding="utf8")
    print(dict(totals))
    return int(bool(totals["unresolved"]))


if __name__ == "__main__":
    raise SystemExit(main())
