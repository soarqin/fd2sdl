"""分析旧道具记录中的范围变色和人物站姿，保留全部原始失败，不据此推算绘制时钟。"""
import argparse
from functools import lru_cache
import hashlib
from io import BytesIO
import json
from pathlib import Path
import struct
from zipfile import ZipFile

import numpy as np

from analyze_fd2_opening_frames import Field, rgb, number, round_assets, archive_entry, sheet_frame
from fd2_opening_evidence import logical_frame, ORIGINAL, sha
from fd2_save_checks import decode_save
from original_reference import load_json
from run_original_item_list import META, STRIDE, UNITS
from verify_fd2_final_strikes import render_panel


def lut_index(point):
    value = point.get("range_lut")
    return value.get("phase") if isinstance(value, dict) else value


def ground_change(ground, palette, tables, frames, phases):
    """固定两端实窗记录的 LUT 编号。须各自有一整格支持，只统计两端都吻合的原地形色。"""
    empty = np.zeros(ground.shape, dtype=bool)
    if None in phases or phases[0] == phases[1]:
        return empty
    hits = []
    for observed, index in zip(frames, phases):
        if type(index) is not int or not 0 <= index < len(tables):
            raise ValueError("范围变色编号越界")
        colored = palette[tables[index][ground]]
        hit = (observed == colored).all(axis=2)
        h, w = ground.shape
        blocks = (h // 24, 24, w // 24, 24)
        changed = (palette[ground] != colored).any(axis=2)
        if not (hit.reshape(blocks).all(axis=(1, 3)) & changed.reshape(blocks).any(axis=(1, 3))).any():
            return empty
        hits.append(hit)
    return hits[0] & hits[1] & (frames[0] != frames[1]).any(axis=2)


def actors(source):
    for raw in range(source[META + 1]):
        unit = source[UNITS + STRIDE * raw:UNITS + STRIDE * (raw + 1)]
        if unit[5] & 1:
            continue
        yield unit[0], unit[1], unit[7], unit[3], int.from_bytes(unit[64:66], "little")


def command_at(point, x, y):
    # 0x179d5 最后重画的角色会盖住上方命令底部六行。
    for match in point.get("matches", []):
        if isinstance(match, dict) and match.get("position") == [x, y - 14]:
            return match.get("frame")
    return None


class Ranges:
    def __init__(self):
        self.assets = round_assets(ORIGINAL)
        self.field = Field(ORIGINAL, self.assets, 0)
        self.palette = np.asarray(self.assets["palette"], dtype=np.uint8).reshape(256, 3)
        self.palette = self.palette | (self.palette >> 6)
        other = (ORIGINAL / "FDOTHER.DAT").read_bytes()
        self.font = archive_entry(other, 4)
        self.text = archive_entry((ORIGINAL / "FDTXT.DAT").read_bytes(), 0)
        self.panel = sheet_frame(self.field.ui, 22, lmi=True)
        self.panel.putpalette(self.assets["palette"])
        self.cursor = archive_entry(other, 1)
        data = archive_entry(other, 3)
        count = struct.unpack_from("<H", data, 4)[0]
        offsets = [*struct.unpack_from(f"<{count}I", data, 6), len(data)]
        if any(b - a != 256 for a, b in zip(offsets, offsets[1:])):
            raise ValueError("FDOTHER[3] 查色表长度不同")
        self.tables = [np.frombuffer(data[a:b], dtype=np.uint8) for a, b in zip(offsets, offsets[1:])]

    @lru_cache(maxsize=8)
    def ground(self, camera):
        cx, cy = camera
        return np.vstack([np.hstack([np.asarray(self.field.tile(self.field.layout[cx+x, cy+y]))
                                     for x in range(13)]) for y in range(8)])

    @lru_cache(maxsize=1024)
    def options(self, unit, index, command, cursor, preview):
        """整块 24×24 的地形、光标和角色必须匹配，不能只挑变化像素。"""
        x, y, identity, direction, hp = unit
        ground = self.field.ground(x, y)
        overlays = [(None, None)]
        if not preview:
            overlays.append(("focus", self.assets["cursor"]))
            if cursor in (1, 14):
                overlays.append((cursor, sheet_frame(self.cursor, cursor)))
        options = {}
        # 原人物向上偏移六行，脚下格和上一格可能分处范围内外。
        for layer in (range(4) if index is not None and not preview else (0,)):
            if layer and (type(index) is not int or not 0 <= index < len(self.tables)):
                raise ValueError("查色表编号越界")
            for role, overlay in overlays:
                base = ground.copy()
                if layer:
                    colored = ground.point(self.tables[index].tolist())
                    if layer & 1:
                        base.paste(colored.crop((0, 0, 24, 6)), (0, 0))
                    if layer & 2:
                        base.paste(colored.crop((0, 6, 24, 24)), (0, 6))
                if preview:
                    base = self.field.tile(self.field.layout[x, y]).copy()
                elif overlay:
                    base.paste(overlay, (0, 6), overlay.point(lambda v: 255 if v else 0, mode="L"))
                if command is not None:
                    icon = self.assets["commands"][command]
                    base.paste(icon, (0, -14), icon.point(lambda v: 255 if v else 0, mode="L"))
                for pose in range(3):
                    sprite = self.field.icons_by_pose[identity, direction, pose]
                    image = self.field.draw(base, sprite)
                    if preview:
                        number(image, self.field.ui, hp, 3, 16, 31, 3)
                    options.setdefault(rgb(image).tobytes(), []).append((layer, role, pose))
        return options

    def edge_poses(self, images, units, camera):
        # 首战画面下缘的敌人只露出六行。地形板止于 y=194，余下一行保留所有相符站姿。
        if camera != (5, 11) or not any(u[:4] == (5, 19, 96, 0) for u in units):
            return None
        ground = self.field.ground(5, 19)
        variants = [rgb(self.field.draw(ground, self.field.icons_by_pose[96, 0, i])).crop((0, 5, 24, 6))
                    for i in range(3)]
        hits = [[i for i, v in enumerate(variants) if v.tobytes() == f.crop((4, 195, 28, 196)).tobytes()]
                for f in images]
        return hits if all(hits) and not set(hits[0]).intersection(hits[1]) else None

    def analyze(self, images, points, units, leader):
        frames = tuple(np.asarray(v) for v in images)
        diff = (frames[0] != frames[1]).any(axis=2)
        stats = dict(raw=int(diff.sum()))
        camera = self.field.camera(images[0])
        phases = tuple(lut_index(p) for p in points)
        moves = []
        mask = np.zeros_like(diff)
        if camera is not None and camera == self.field.camera(images[1]):
            mask[4:-4, 4:-4] = ground_change(self.ground(camera), self.palette, self.tables,
                                               tuple(v[4:-4, 4:-4] for v in frames), phases)
            stats.update(camera=camera, phases=phases)
            edge = self.edge_poses(images, units, camera)
            if edge:
                stats["edge_phases"] = edge
                diff[195, 4:28] = False
            if points[0]["kind"] == "controller_unit_selected":
                hp = int.from_bytes(leader[64:66], "little")
                panel = render_panel(self.panel, self.field.ui, self.font, self.text, leader, hp)
                observed = [f.crop((160, 9, 309, 51)).tobytes() for f in images]
                bare = self.palette[self.ground(camera)[5:47, 156:305]].tobytes()
                if observed == [panel, bare] and panel != bare:
                    # 界面缺失保持在 remaining 内，不当作人物站姿或范围颜色差异。
                    stats["original_only_panel"] = int(diff[9:51, 160:309].sum())
                    mask[9:51, 160:309] = False
            for unit in sorted(units):
                x, y, identity, direction, hp = unit
                if (identity, direction, 0) not in self.field.icons_by_pose:
                    continue
                left, top = 4 + (x - camera[0]) * 24, (y - camera[1]) * 24 - 2
                if left < 4 or top < 4 or left + 24 > 316 or top + 24 > 196:
                    continue
                regions = [(left, top, False)]
                if identity == 0:
                    regions.append((11, 166, True))
                for px, py, preview in regions:
                    area = np.s_[py:py+24, px:px+24]
                    if not diff[area].any():
                        continue
                    commands = [None if preview else command_at(p, px, py) for p in points]
                    if commands[0] != commands[1]:
                        continue
                    hits = []
                    for frame, point, phase in zip(frames, points, phases):
                        variants = self.options(unit, phase, commands[0], point.get("selection_frame"), preview)
                        hits.append(variants.get(frame[area].tobytes(), ()))
                    if len(hits[0]) != 1 or len(hits[1]) != 1:
                        continue
                    a, b = hits[0][0], hits[1][0]
                    if a[:2] != b[:2] or a[2] == b[2]:
                        continue
                    moves.append(dict(id=identity, direction=direction, world=[x, y], at=[px, py],
                                      phase=[a[2], b[2]], preview=preview, cursor=a[1], range_color=a[0]))
                    diff[area] = False
        remaining = diff & ~mask
        ys, xs = np.nonzero(remaining)
        box = [int(xs.min()), int(ys.min()), int(xs.max()+1), int(ys.max()+1)] if xs.size else None
        stats.update(ground=int(mask.sum()), poses=stats["raw"]-int(mask.sum())-int(remaining.sum()),
                     remaining=int(remaining.sum()), remaining_box=box, moves=moves)
        return stats


def checked_image(raw, expected, name):
    if hashlib.sha256(raw).hexdigest() != expected:
        raise ValueError(f"原图改变 {name}")
    stream = BytesIO(raw)
    stream.name = name
    return logical_frame(stream)[0]


def diagnose(case, engine):
    folder, sdl = Path(case["source"]), Path(case["replay"])
    points = []
    for key, directory in (("original", folder), ("sdl", sdl)):
        path = directory / "comparison.json"
        if sha(path) != case[key]["report"]:
            raise ValueError("端点回执不同")
        index = {}
        for point in load_json(path)["checkpoints"]:
            if "-wgc-retry-" not in point["name"]:
                if point["name"] in index:
                    raise ValueError("检查点同名")
                index[point["name"]] = point
        points.append(index)
    sources = [(folder / "fixture.sav", case["fixture"])]
    if not case["state"]["unchanged"]:
        sources.append((folder / "final.SAV", case["state"]["save_sha256"]))
    units = set()
    for path, digest in sources:
        if sha(path) != digest:
            raise ValueError("存档已变更")
        plain = decode_save(path)
        units.update(actors(plain))
        if path == sources[0][0]:
            leader = plain[UNITS:UNITS+STRIDE]
    rows = []
    with ZipFile(folder / "wgc-original.zip") as archive:
        for frame in case["frames"]:
            if not frame["pixels"]:
                continue
            name = frame["name"]
            file = name + ".bmp"
            if Path(file).name != file:
                raise ValueError("原图名称不合法")
            a = checked_image(archive.read(file), frame["original_sha256"], name)
            b = checked_image((sdl / file).read_bytes(), frame["sdl_sha256"], name)
            result = engine.analyze((a, b), tuple(index[name] for index in points), units, leader)
            if result["raw"] != frame["pixels"]:
                raise ValueError("整帧差异计数改变")
            rows.append(dict(name=name, kind=frame["kind"], **result))
    return dict(name=case["name"], frames=rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--items", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    output = args.output.resolve()
    if (output.parent != args.items.resolve().parent or output.exists() or
            ORIGINAL.resolve() in output.parents or
            (ORIGINAL.parent / "build/test-artifacts/runs").resolve() not in output.parents):
        parser.error("provide a new output file beside the item report under runs")
    archive = load_json(args.items)
    engine = Ranges()
    cases = [diagnose(case, engine) for case in archive["cases"]]
    frames = [f for c in cases for f in c["frames"]]
    if len(frames) != archive["summary"]["different"]:
        raise ValueError("道具画面数不同")
    summary = {k: sum(f[k] for f in frames) for k in ("raw", "ground", "poses", "remaining")}
    summary.update(different=len(frames), fully_matched=sum(f["remaining"] == 0 for f in frames),
                   panel_missing=sum("original_only_panel" in f for f in frames),
                   panel_pixels=sum(f.get("original_only_panel", 0) for f in frames),
                   no_camera=sum("camera" not in f for f in frames), unpaired=archive["summary"]["missing"])
    result = dict(items=sha(args.items), summary=summary, cases=cases, current_candidate=False,
                  clock_alignment=False, scope="original lookup and sprite colors only",
                  resources={n: sha(ORIGINAL / n) for n in (
                      "FDICON.B24", "FDOTHER.DAT", "FDFIELD.DAT", "FDSHAP.DAT", "FDTXT.DAT")})
    output.write_text(json.dumps(result, ensure_ascii=False, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(summary))


if __name__ == "__main__":
    main()
