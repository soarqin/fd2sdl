"""定位开场 WGC 相位差异。只作诊断，不替代绘制时钟，不修改原始比较结果。"""
import argparse
from collections import defaultdict
from functools import lru_cache
from pathlib import Path
import json
import struct

from PIL import Image, ImageChops

from audit_fd2_water import water_table
from fd2_item_list_oracle import number
from fd2_opening_evidence import ORIGINAL, logical_frame, sha, verify_run
from fd2_opening_oracle import build_pages, geometry
from run_original_comparison import archive_entry
from run_original_end_turn import round_assets
from run_original_player import sheet_frame


def rgb(image):
    tile = image.copy()
    tile.putpalette([v | v >> 6 for v in image.getpalette()])
    return tile.convert("RGB")


def differing(a, b):
    if a.size != (320, 200) or b.size != a.size:
        raise ValueError("full logical frames required")
    diff = ImageChops.difference(a, b)
    return sum(n for n, pixel in diff.getcolors(64000) if pixel != (0, 0, 0))


class Field:
    """用完整地形格推断镜头。两端须独立定位到同一镜头，才尝试解释局部的动态资源。"""

    def __init__(self, original, assets, stage):
        self.stage = stage
        self.assets = assets
        self.palette = assets["palette"]
        field = (original / "FDFIELD.DAT").read_bytes()
        grid, meta, placement = (archive_entry(field, stage*3+i) for i in range(3))
        self.width, self.height = struct.unpack_from("<HH", grid)
        self.sheet = archive_entry((original / "FDSHAP.DAT").read_bytes(), 2*meta[0])
        self.icons = (original / "FDICON.B24").read_bytes()
        self.ui = archive_entry((original / "FDOTHER.DAT").read_bytes(), 5)
        self.layout = {}
        self.locations = defaultdict(list)
        self.water = {}
        for y in range(self.height):
            for x in range(self.width):
                index = struct.unpack_from("<I", grid, 4+4*(y*self.width+x))[0] & 1023
                self.layout[x, y] = index
                self.locations[rgb(self.tile(index)).tobytes()].append((x, y))
                if index not in self.water:
                    self.water[index] = [(i%24, i//24, c-224) for i, c in enumerate(self.tile(index).getdata())
                                         if 224 <= c <= 239]
        ids = {identity for _, _, identity in struct.iter_unpack("<HHH", placement[2:])}
        if stage == 0:
            ids.update(u["unit_id"] for u in geometry(original)["actors"])
        self.icons_by_pose = {}
        for identity in sorted(ids):
            for direction in range(4):
                for phase in range(3):
                    sprite = sheet_frame(self.icons, identity*12 + direction*3 + phase)
                    sprite.putpalette(self.palette)
                    self.icons_by_pose[identity, direction, phase] = sprite
        period, _ = water_table(original / "FD2.EXE")
        self.colors = [tuple((v << 2) | (v >> 4) for v in period[i:i+3]) for i in range(0, 48, 3)]

    @lru_cache(maxsize=1024)
    def tile(self, index):
        frame = sheet_frame(self.sheet, index)
        frame.putpalette(self.palette)
        return frame

    def camera(self, frame):
        positions = None
        count = 0
        for x in range(13):
            for y in range(8):
                sx, sy = x*24+4, y*24+4
                locations = self.locations.get(frame.crop((sx, sy, sx+24, sy+24)).tobytes())
                if not locations:
                    continue
                count += 1
                possible = {(a-x, b-y) for a, b in locations
                            if 0 <= a-x <= self.width-13 and 0 <= b-y <= self.height-8}
                positions = possible if positions is None else positions & possible
        if count >= 2 and positions and len(positions) == 1:
            return next(iter(positions))

    @staticmethod
    def draw(ground, sprite):
        result = ground.copy()
        result.paste(sprite, (0, 0), sprite.point(lambda v: 255 if v else 0, mode="L"))
        return result

    def ground(self, x, y, height=24):
        ground = Image.new("P", (24, height))
        ground.putpalette(self.palette)
        for row, offset in ((y-1, -18), (y, 6)):
            if (x, row) in self.layout:
                ground.paste(self.tile(self.layout[x, row]), (0, offset))
        return ground

    @lru_cache(maxsize=256)
    def poses(self, x, y, top, bottom):
        # 透明处须与原地图相等。不同 ID 或朝向共用同一图块时不作归因。
        base = self.ground(x, y)
        box = (0, top, 24, bottom)
        blank = base.crop(box).tobytes()
        poses = defaultdict(list)
        for key, sprite in self.icons_by_pose.items():
            patch = self.draw(base, sprite).crop(box)
            if patch.tobytes() != blank:
                poses[rgb(patch).tobytes()].append(key)
        return poses

    def leader(self):
        # 首战 (7,14)，原版 11cac 先画光标再画单位。1acf3 小窗中另叠满血的 042。
        variants = {}
        for phase in range(3):
            composite = self.draw(self.ground(7, 14, 30), self.assets["leader_cursors"][phase])
            preview = self.draw(self.tile(self.layout[7, 14]), self.icons_by_pose[0, 0, phase])
            number(preview, self.ui, 42, 3, 16, 31, 3)
            variants[phase] = [((172, 22), rgb(composite)), ((11, 166), rgb(preview))]
        return variants

    def actors(self, camera, left, name, border):
        cx, cy = camera
        low, high = {2: (88, 196), 112: (4, 112), None: (4, 196)}[border]
        for u in range(13):
            for v in range(9):
                x, y = 4 + 24*u, 24*v - 2
                top, bottom = max(y, low), min(y+24, high)
                if name == "first-operable-before-input" and (cx+u, cy+v) == (7, 14):
                    yield "FDICON.B24 leader, cursor and HP", self.leader()
                    continue
                # 主菜单和子菜单的右图块都从 (172,30) 开始。只重建上方可见的
                # 8 行主角精灵，遮挡区仍按原帧逐像素比较。
                if name in ("measurement-parent", "measurement-parent-upper", "measurement-secondary",
                            "measurement-save-selected") and (x, y) == (172, 22):
                    bottom = 30
                if top >= bottom:
                    continue
                area = left.crop((x, top, x+24, bottom))
                base = self.ground(cx+u, cy+v)
                box = (0, top-y, 24, bottom-y)
                if rgb(base.crop(box)).tobytes() == area.tobytes():
                    continue
                poses = self.poses(cx+u, cy+v, top-y, bottom-y)
                match = poses.get(area.tobytes(), [])
                if not match and name == "measurement-left-empty" and (cx+u, cy+v) == (8, 16):
                    # 原版首存前 ID 4 有一帧上下两段不同。枚举整行分界，必须唯一精确匹配。
                    patches = [rgb(self.draw(base, self.icons_by_pose[4, 0, n])) for n in range(3)]
                    yield "FDICON.B24 4/0 (8,16) scanlines", scanline_variants(patches, (x, y))
                    continue
                if len({key[:2] for key in match}) != 1:
                    continue
                identity, direction, _ = match[0]
                variants = {}
                for phase in range(3):
                    sprite = self.icons_by_pose[identity, direction, phase]
                    patch = rgb(self.draw(base, sprite).crop(box))
                    # 菜单遮住身体时，头部可能无法区分相位 0 和 2。保留全部等价编号。
                    possible = poses.get(patch.tobytes(), [])
                    if {key[:2] for key in possible} == {(identity, direction)}:
                        key = phase if len(possible) == 1 else "/".join(str(p[2]) for p in possible)
                        variants[key] = [((x, top), patch)]
                yield f"FDICON.B24 {identity}/{direction} ({cx+u},{cy+v})", variants

    def water_pixels(self, camera, border):
        cx, cy = camera
        for u in range(13):
            for v in range(8):
                for dx, dy, index in self.water[self.layout[cx+u, cy+v]]:
                    x, y = 4+24*u+dx, 4+24*v+dy
                    # 对话框 310×86，左下地形面板 68×34。边缘的水色仍然可见。
                    if border and 5 <= x < 315 and border <= y < border+86:
                        continue
                    if not border and 5 <= x < 73 and 161 <= y < 195:
                        continue
                    yield x, y, index

    def apply_water(self, camera, border, left, right, predicted):
        pixels = list(self.water_pixels(camera, border))
        if not pixels:
            return None

        def identify(frame):
            phases = [n for n in range(16) if all(
                frame.getpixel((x, y)) == self.colors[(n+k)%16] for x, y, k in pixels)]
            return phases[0] if len(phases) == 1 else None

        a, b = identify(left), identify(right)
        if a is None or b is None or a == b:
            return None
        for x, y, k in pixels:
            predicted.putpixel((x, y), self.colors[(b+k)%16])
        return dict(resource="DAC 224..239", original=a, sdl=b, pixels=len(pixels))


def scanline_variants(patches, point):
    variants = {i: [(point, patch)] for i, patch in enumerate(patches)}
    for a, upper in enumerate(patches):
        for b, lower in enumerate(patches):
            if a == b:
                continue
            for row in range(1, upper.height):
                mixed = lower.copy()
                mixed.paste(upper.crop((0, 0, upper.width, row)), (0, 0))
                if mixed.tobytes() not in (upper.tobytes(), lower.tobytes()):
                    variants[f"{a} to {b} at row {row}"] = [(point, mixed)]
    return variants


def explain(left, right, variants, field=None, name=None, border=None):
    # 两端独立识别，所有资源像素均须精确匹配。不能根据候选挑选最小差模板。
    predicted = left.copy()
    changes = []
    camera = field.camera(left) if field else None
    if camera is not None and camera == field.camera(right):
        variants = [*variants, *field.actors(camera, left, name, border)]
        water = field.apply_water(camera, border, left, right, predicted)
        if water:
            changes.append(water)
    else:
        camera = None
    for label, options in variants:
        def match(frame):
            keys = [key for key, parts in options.items() if all(
                frame.crop((x, y, x+tile.width, y+tile.height)).tobytes() == tile.tobytes()
                for (x, y), tile in parts)]
            return keys[0] if len(keys) == 1 else None
        a, b = match(left), match(right)
        if a is None or b is None or a == b:
            continue
        for point, image in options[b]:
            predicted.paste(image, point)
        changes.append(dict(resource=label, original=a, sdl=b))
    return dict(raw_pixels=differing(left, right), remaining_pixels=differing(predicted, right),
                remaining_bbox=ImageChops.difference(predicted, right).getbbox(), camera=camera, changes=changes)


def explain_opening(reference, candidate, original, sdl, pages, assets):
    """仅用于两端已经逐页验过资源、输入、画面摘要与存档的记录。"""
    fields = {stage: Field(ORIGINAL, assets, stage) for stage in (32, 31, 0)}
    rows = []
    for i, (a, b) in enumerate(zip(original, sdl, strict=True)):
        if a["name"] != b["name"]:
            raise AssertionError("unaligned opening")
        if a["rgb_sha256"] == b["rgb_sha256"]:
            continue
        options = []
        stage, border = 0, 112 if a["name"] == "measurement-save-default-yes" else None
        if 1 <= i <= len(pages):
            page = pages[i-1]
            stage, border = page["stage"], page["border_position"][1]
            if page["arrow_position"]:
                options.append(("FDOTHER[5] arrow", {18+j: [(page["arrow_position"], rgb(item))]
                                                     for j, item in enumerate(page["arrows"])}))
            options.append(("DATO portrait", {j*3: [(page["portrait_position"], rgb(item))]
                                              for j, item in enumerate(page["portraits"])}))
        left, right = (logical_frame(folder / (a["name"]+".bmp"))[0] for folder in (reference, candidate))
        rows.append(dict(name=a["name"], **explain(left, right, options, fields[stage], a["name"], border)))
    return rows


def check_opening(result, rows):
    """原始整帧结果单列。每处相位差都要精确还原，其他差异一律失败。"""
    if ([(r["name"], r["raw_pixels"]) for r in rows] !=
            [(r["name"], r["pixels"]) for r in result["frame_differences"]]):
        raise AssertionError("opening frame evidence does not match the comparison")
    return not result["save_differences"] and all(r["remaining_pixels"] == 0 for r in rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("game", "reference", "candidate"):
        parser.add_argument("--" + name, required=True, type=Path)
    args = parser.parse_args()
    assets = round_assets(ORIGINAL)
    pages, expected = build_pages(ORIGINAL, assets), geometry(ORIGINAL)
    original = verify_run(args.reference, pages, expected, "original", None)[0]
    sdl = verify_run(args.candidate, pages, expected, "sdl", args.game)[0]
    rows = explain_opening(args.reference, args.candidate, original, sdl, pages, assets)
    print(json.dumps(dict(original=sha(args.reference / "report.json"), candidate=sha(args.candidate / "report.json"),
                          scope="resource diagnosis only, no clock or visual approval", differences=len(rows),
                          reproduced=sum(r["remaining_pixels"] == 0 for r in rows), rows=rows), indent=2))


if __name__ == "__main__":
    main()
