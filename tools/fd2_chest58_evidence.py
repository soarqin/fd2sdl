"""第 25 关五箱实窗的独立输入和资源。旧档只提供启动字节，不继承历史结论。"""
from hashlib import sha256
from pathlib import Path
import struct

from fd2_loot_oracle import message_match, message_pages
from fd2_opening_evidence import ORIGINAL, logical_frame, sha
from fd2_opening_oracle import portraits
from fd2_save_checks import decode_save
from fd2_settlement_evidence import checked_capture, checked_image, differences
from fd2_wait_evidence import range_tiles, sea_tiles
from run_original_battle_menu import match_indexed
from run_original_comparison import archive_entry, compare, title_templates
from run_original_end_turn import META, UNITS, round_assets
from run_original_player import PlayerOracle, cursor_assets, exact_tile, sheet_frame, visible_actor_at
from run_original_reward import actor_view
from verify_fd2_reinforcements import check_series

BOXES = ((14, 3, 29), (16, 3, 43), (15, 4, 51), (14, 5, 61), (16, 5, 71))
CHOICES = ("take", "full", "cancel", "no")
FIXTURE = "b49e00b3392d1b4c81f718ecd7e085394d166e5c5634fab19a969651574ea35a"


def visible_commands(frame, commands, matches):
    """只核对白框上方的可见图标，避开上方图标被角色遮住的末六行。"""
    if len(matches) != 4:
        raise ValueError("missing command menu evidence")
    hits = []
    for i, entry in enumerate(matches):
        x, y = entry["position"]
        icon = commands[entry["frame"]]
        rows = min(14 if not i else icon.height, 112-y)
        if rows <= 0:
            continue
        patch = icon.crop((0, 0, icon.width, rows))
        if match_indexed(frame, patch, (x, y))["ok"]:
            hits.append(i)
    return hits


def menu_series(frames, first, commands, menu):
    shown, uneven = [], []
    for index in range(first+1, len(frames)):
        path = Path(frames[index]["path"])
        if sha(path) != frames[index]["sha256"]:
            raise ValueError("changed WGC video")
        try:
            frame, _ = logical_frame(path)
        except AssertionError as error:
            if "non-uniform integer scaling" not in str(error):
                raise
            uneven.append(index)
            continue
        if visible_commands(frame, commands, menu):
            shown.append(index)
    return shown, uneven


def prepare_chest(source, box, choice):
    # 原始事件录像缺少介质身份。重新核对旧触发档、当前 FDFIELD 和完整采集环境。
    if sha(source) != FIXTURE or box not in range(5) or choice not in CHOICES:
        raise ValueError("unknown linked chest input")
    raw = source.read_bytes()
    a = decode_save(source)
    if (len(raw) != 0x59cb or a[META:META+10] != bytes((1, 57, 25, 9, 1, 15, 4, 6, 3, 4)) or
            a[UNITS+5:UNITS+9] != bytes((0, 2, 0, 0)) or any(a[0x30a3:META]) or
            sum(a[:-4]) != int.from_bytes(a[-4:], "little")):
        raise ValueError("unexpected stage 25 source")
    x, y, item = BOXES[box]
    if visible_actor_at(a, (x, y)) != (0 if box == 2 else None):
        raise ValueError("occupied chest")
    b = bytearray(a)
    b[META+5:META+9] = bytes((x, y, x-9, y-1))
    b[UNITS:UNITS+2] = bytes((x, y))
    if choice == "full":
        for off in range(UNITS+10, UNITS+26, 2):
            if b[off] & 128:
                b[off:off+2] = bytes((0, 192))
    b[-4:] = sum(b[:-4]).to_bytes(4, "little")
    encoded = bytes(i ^ j ^ k for i, j, k in zip(raw, a, b))
    info = dict(source_sha256=FIXTURE, fixture_sha256=sha256(encoded).hexdigest(), box=box,
                choice=choice, item=item, changes=differences(a, b))
    return encoded, bytes(b), info


class LinkedChests:
    def __init__(self, source, box, choice):
        self.initial, state, self.info = prepare_chest(source, box, choice)
        self.choice, self.box = choice, box
        assets = self.assets = round_assets(ORIGINAL)
        self.titles = title_templates(ORIGINAL/"FDOTHER.DAT")[3]
        field = (ORIGINAL/"FDFIELD.DAT").read_bytes()
        shapes = (ORIGINAL/"FDSHAP.DAT").read_bytes()
        grid, meta = archive_entry(field, 75), archive_entry(field, 76)
        if (struct.unpack_from("<HH", grid) != (31, 47) or state[:len(meta)] != meta or
                meta[0x53:0x62] != bytes((2, 58, 0))*5):
            raise ValueError("unrelated field or action table")
        tiles = archive_entry(shapes, 2*meta[0])
        attrs = archive_entry(shapes, 2*meta[0]+1)
        self.chests = []
        for idx, (x, y, _) in enumerate(BOXES):
            cell, = struct.unpack_from("<I", grid, 4+4*(y*31+x))
            tile = 44 if idx == 2 else 46
            if cell != tile | (idx << 16) or attrs[4*tile] != 32:
                raise ValueError("unexpected linked tile")
            pair = [sheet_frame(tiles, tile+i) for i in range(2)]
            for image in pair:
                image.putpalette(assets["palette"])
            at = self.at(x, y)
            self.chests.append((at, [list(sea_tiles(ORIGINAL, img, at)) for img in pair]))
        x, y, item = BOXES[box]
        self.focus = self.at(x, y)
        self.player = PlayerOracle(state, actor_view(ORIGINAL, state, assets, 0), None, None)
        probe = (14, 4) if box == 2 else (15, y)
        self.probe = self.at(*probe)
        _, self.ranges = range_tiles(ORIGINAL, state, dict(grid=grid, tiles=tiles, attrs=attrs), assets, probe)
        self.cursors = []
        for acted in (0, 128):
            sample = bytearray(state)
            sample[UNITS+5] = acted
            _, cursors = cursor_assets(ORIGINAL/"FDICON.B24", sample, assets, raw_actor=0)
            self.cursors.append([tile for tile, dy in cursors if dy == -6])
        cancel = choice in ("no", "cancel")
        self.question, self.result = message_pages(ORIGINAL, assets, [
            dict(fragment=421, choice=True),
            dict(fragment=412 if cancel else 480 if choice == "full" else 422,
                 item=item, key=not cancel, open=not cancel, y=146 if cancel else 127)])
        if cancel:
            # 412 没有等键。末字写完时可能仍在说话，原版两条拒绝录像均为 DATO 0 第 2 帧。
            phases = (0, 1, 2, 3)
            self.result.update(portrait_frames=phases,
                               portraits=portraits(ORIGINAL, 0, assets["palette"], True, frames=phases))

    @staticmethod
    def at(x, y):
        return 4+24*(x-9), 4+24*(y-1)

    def steps(self):
        yield "title", None
        yield "continue-selected", "UP"
        yield "closed", "ENTER"
        yield "selected", "ENTER"
        yield "command", "ENTER"
        yield "wait", "DOWN"
        yield "question", "ENTER"
        if self.choice == "no":
            yield "refuse", "RIGHT"
        yield "armed", None
        yield "result", "ESC" if self.choice == "cancel" else "ENTER"
        yield "acted", "ENTER" if self.choice in ("take", "full") else None

    def board(self, frame, acted):
        opened = acted and self.choice == "take"
        x, y = self.focus
        actor = next((hit for image in self.cursors[int(acted)]
                      if (hit := match_indexed(frame, image, (x, y-6)))["ok"]), None)
        if not actor:
            return None
        # 角色盖住本格。要求其余四箱与同一相位的水面同时匹配，包括中间的异色箱。
        for phase in range(16):
            others = [exact_tile(frame, pair[int(opened)][phase], at)
                      for i, (at, pair) in enumerate(self.chests) if i != self.box]
            if all(others):
                return dict(kind="linked_chests", acted=acted, opened=opened, actor=actor,
                            wave=phase, other_tiles=others)
        return None

    def match(self, name, frame):
        if name in ("title", "continue-selected"):
            return dict(kind=name) if compare(self.titles[0 if name == "title" else 2], frame)["ok"] else None
        if name in ("closed", "acted"):
            return self.board(frame, name == "acted")
        if name == "selected":
            for index, image in self.ranges:
                hit = exact_tile(frame, image, self.probe)
                if hit:
                    return dict(kind="movement_range", phase=index, tile=hit)
            return None
        if name in ("command", "wait"):
            return self.player.command(frame, self.focus, 3 if name == "wait" else None)
        if name in ("question", "refuse", "armed"):
            return message_match(frame, self.question, self.assets, int(name != "question" and self.choice == "no"))
        if name == "result":
            return message_match(frame, self.result, self.assets)
        raise ValueError(name)

    def verify(self, directory, kind, game):
        report, points, hwnd = checked_capture(directory, kind, game, list(self.steps()),
                                                self.info["fixture_sha256"], None)
        if report["source"] != self.info:
            raise ValueError("unexpected five-chest fixture")
        frames = check_series(directory, "chest", report, report["processes"][0]["pid"], hwnd)
        images = {}
        last = -1
        for point in points:
            name = point["name"]
            raw = directory/(name+".bmp")
            if name in ("armed", "result"):
                row = point["series_frame"]
                frame = frames[row["index"]]
                if row["index"] <= last or any(frame[k] != row[k] for k in (
                        "sha256", "path", "hwnd", "pid", "wgc_timestamp_100ns", "arrival_tick_ms")):
                    raise AssertionError("invalid chest series")
                last = row["index"]
                raw = Path(frame["path"])
            images[name] = checked_image(point, raw)
            match = self.match(name, images[name])
            if not match or any(point[k] != value for k, value in match.items()):
                raise AssertionError("unexpected chest response: " + name)
        menu, = [pt["matches"] for pt in points if pt["name"] == "wait"]
        exposed = visible_commands(images["wait"], self.assets["commands"], menu)
        if exposed[:3] != [0, 1, 2]:
            raise AssertionError("unconfirmed menu before wait")
        for name in ("question", "armed", "result"):
            if visible_commands(images[name], self.assets["commands"], menu):
                raise AssertionError("action menu visible behind chest dialogue: " + name)
        if kind == "sdl":
            start, = [pt["series_frame"]["index"] for pt in points if pt["name"] == "armed"]
            shown, uneven = menu_series(frames, start, self.assets["commands"], menu)
            if shown or uneven:
                raise AssertionError(f"chest transition: menu={shown}, uneven={uneven}")
        return dict(directory=str(directory), report_sha256=sha(directory/"report.json"),
                    program=report["exe_sha256"], checkpoints=len(points), series_frames=len(frames),
                    fragment=self.result["fragment"], opened=points[-1]["opened"],
                    save_sha256=report["measured_save_sha256"]), images


def wave_difference(frames, reference):
    """只定位可由已测水面相位解释的像素，不修改严格整帧比较。"""
    from PIL import ImageChops
    from run_original_comparison import TOLERANCE

    def delta(a, b):
        r, g, b = ImageChops.difference(a, b).split()
        return ImageChops.lighter(r, ImageChops.lighter(g, b))

    changed = delta(*frames).point(lambda d: 255 if d else 0)
    related = ImageChops.multiply(changed, delta(*reference).point(lambda d: 255 if d else 0))
    for frame, expected in zip(frames, reference):
        close = delta(frame, expected).point(lambda d: 255 if d <= TOLERANCE else 0)
        related = ImageChops.multiply(related, close)
    rest = ImageChops.subtract(changed, related)
    return dict(pixels=changed.histogram()[255], consistent=related.histogram()[255],
                residual=rest.histogram()[255], bbox=rest.getbbox())


def wave_report(pairs):
    import json
    from PIL import Image
    from fd2_wait_evidence import sea_layers
    palette = round_assets(ORIGINAL)["palette"]
    waves = []
    for layer in sea_layers(ORIGINAL, palette, (4, 4), (312, 192)):
        image = Image.new("RGB", (320, 200))
        image.paste(layer.convert("RGB"), (4, 4))
        waves.append(image)
    rows, seen = [], set()
    for path in pairs:
        pair = json.loads(path.read_text(encoding="utf-8-sig"))
        source = pair["source"]
        key = source["box"], source["choice"]
        if source["source_sha256"] != FIXTURE or key in seen:
            raise ValueError("duplicate chest branch or unrelated source")
        seen.add(key)
        sides = []
        for kind in ("original", "sdl"):
            side = pair[kind]
            directory = Path(side["directory"])
            receipt = directory/"report.json"
            report = json.loads(receipt.read_text(encoding="utf-8-sig"))
            if (sha(receipt) != side["report_sha256"] or report["source"] != source or
                    report["kind"] != kind or not report["collected"] or not report["original_unchanged"]):
                raise ValueError("invalid chest receipt")
            sides.append((directory, report["checkpoints"]))
        different = {row["name"]: row["pixels"] for row in pair["frames"]["different"]}
        for name in ("closed", "acted"):
            frames, phases = [], []
            for directory, points in sides:
                pt, = [row for row in points if row["name"] == name]
                if pt["wave"] not in range(16):
                    raise ValueError("invalid wave phase")
                frames.append(checked_image(pt, directory/(name+".bmp")))
                phases.append(pt["wave"])
            result = wave_difference(frames, [waves[i] for i in phases])
            if result["pixels"] != different.get(name, 0):
                raise ValueError("inconsistent raw pixel count")
            rows.append(dict(case=path.parent.name, comparison=sha(path), point=name, phases=phases, **result))
    return dict(rows=rows, totals={k: sum(row[k] for row in rows) for k in ("pixels", "consistent", "residual")})


if __name__ == "__main__":
    import argparse
    import json
    parser = argparse.ArgumentParser(description="定位第 25 关五箱画面的水面相位差异")
    parser.add_argument("pairs", type=Path, nargs="+")
    print(json.dumps(wave_report(parser.parse_args().pairs), indent=2))
