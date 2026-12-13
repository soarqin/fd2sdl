"""首战的移动取消、重新移动与待机。独立核对每次卷屏和最终存档。"""
import struct

from PIL import Image

from fd2_movement_oracle import movement_profile
from fd2_reinforcement_evidence import check_turn
from run_original_battle_menu import match_indexed
from run_original_comparison import archive_entry
from run_original_end_turn import META, STRIDE, UNITS, RoundOracle
from run_original_focus import native_focus_reference
from run_original_player import PlayerOracle, cursor_assets, exact_tile, sheet_frame, visible_actor_at
from run_original_reward import actor_view


def route(*, east=False):
    yield "leader", "RIGHT"
    yield "selection", "ENTER"
    yield "armed", None
    if east:
        yield "east-one", "RIGHT"
        yield "east-two", "RIGHT"
        yield "east-command", "ENTER"
        yield "wait-selected", "DOWN"
        yield "acted", "ENTER"
        yield "left-empty", "LEFT"
        return
    for prefix in ("trial", "move"):
        yield prefix+"-north", "UP"
        yield prefix+"-destination", "UP"
        yield prefix+"-command", "ENTER"
        if prefix == "trial":
            yield "cancelled", "ESC"
    yield "wait-selected", "DOWN"
    yield "acted", "ENTER"
    yield "left-empty", "LEFT"
    yield "parent", "ENTER"
    yield "save-disabled", "ENTER"
    yield "save-refused", "LEFT"
    yield "parent-restored", "ESC"
    yield "empty-restored", "ESC"


def wait_save(measured, *, east=False):
    """待机当回合禁止保存。下一回合应保留新位置，行动位已清。"""
    if (measured[META] != (4 if east else 3) or measured[UNITS:UNITS+2] != bytes((9 if east else 7, 12)) or
            measured[UNITS+5] & 0x81 or measured[UNITS+6:UNITS+8] != bytes((2, 0))):
        raise AssertionError("WAIT destination or next-turn availability changed")


def sea_layers(original, palette, screen, size):
    # 4eee0 从 FDOTHER 15 按扫描行选相位。显示区从 (4,4) 开始，透明地形下仍有水面。
    offsets = (2, 3, 3, 4, 4, 4, 3, 3, 2, 1, 1, 0, 0, 0, 1, 1)
    raw = archive_entry((original/"FDOTHER.DAT").read_bytes(), 15)
    x, y = screen[0]-4, screen[1]-4
    w, h = size
    if (len(raw) != 64004 or struct.unpack_from("<HH", raw) != (320, 200) or
            not (0 <= x < x+w <= 312 and 0 <= y < y+h <= 192)):
        raise ValueError("invalid stage 25 background or view")
    for phase in range(16):
        base = []
        for row in range(y, y+h):
            start = 4+320*row+x+offsets[(row+phase) % 16]
            base.append(raw[start:start+w])
        image = Image.frombytes("P", size, b"".join(base))
        image.putpalette(palette)
        yield image


def sea_tiles(original, tile, screen):
    if tile.size != (24, 24):
        raise ValueError("invalid stage 25 tile")
    mask = tile.point([0]+[255]*255, "L")
    for image in sea_layers(original, tile.getpalette(), screen, tile.size):
        image.paste(tile, (0, 0), mask)
        yield image


def range_tiles(original, state, data, assets, world, *, lower_actor=None, raw_actor=0):
    """用可达的整格静态地形判读范围，避开左上信息板及角色头部。"""
    x, y = world
    width, height = struct.unpack_from("<HH", data["grid"])
    if not 0 <= raw_actor < state[META+1]:
        raise ValueError("invalid range actor")
    actor = UNITS+raw_actor*STRIDE
    # 第 21 关主角四邻占满。往上经过槽 5 到第二格，途中两格都是同一种平地。
    through = (raw_actor == 0 and state[META+2] == 21 and (x, y) == (22, 30) and
               tuple(state[UNITS:UNITS+2]) == (22, 32) and lower_actor == 5 and
               state[UNITS+5*STRIDE+6] == state[UNITS+6] == 2)
    # 第 27 关向下第一格 217 会变色。第二格 220 静止，两格都是空地。
    below = (raw_actor == 0 and state[META+2] == 27 and (x, y) == (32, 23) and
             tuple(state[UNITS:UNITS+2]) == (32, 21) and lower_actor is None)
    steps = 2 if through or below else 1
    if (not 0 <= x < width or not 0 <= y < height or
            abs(x-state[actor])+abs(y-state[actor+1]) != steps):
        raise ValueError("non-adjacent range probe")
    cell, = struct.unpack_from("<I", data["grid"], 4+4*(width*y+x))
    profile, _ = movement_profile(original/"FD2.EXE", state[actor+0x20])
    if through and struct.unpack_from("<I", data["grid"], 4+4*(width*(y+1)+x))[0] != cell:
        raise ValueError("unexpected terrain between hero and range probe")
    if below and (cell != 220 or struct.unpack_from("<I", data["grid"], 4+4*(width*(y-1)+x))[0] != 217 or
                  any(data["attrs"][i*4:i*4+2] != bytes(2) for i in (217, 220)) or
                  visible_actor_at(state, (x, y-1)) is not None):
        raise ValueError("unexpected path below stage 27 leader")
    if (cell >> 10 or data["attrs"][cell*4] or
            not 0 < profile[data["attrs"][cell*4+1]]*steps <= state[actor+0x3b] or
            visible_actor_at(state, (x, y)) is not None or visible_actor_at(state, (x, y+1)) != lower_actor):
        raise ValueError("unusable movement probe")
    tile = sheet_frame(data["tiles"], cell)
    tile.putpalette(assets["palette"])
    # 第 25 关先合成海面、地形，再对整格应用范围表，最后叠加下方角色。
    linked = state[META+2] == 25 and cell == 75 and world in ((14, 4), (15, 3), (15, 5))
    leader = state[META+2] == 25 and cell == 13 and world == (14, 43) and lower_actor == 0
    if (any(224 <= p < 240 for p in tile.tobytes()) or
            tile.tobytes().count(0) != (144 if linked else 184 if leader else 0)):
        raise ValueError("non-static terrain")
    screen = (4+24*(x-state[META+3]), 4+24*(y-state[META+4]))
    backgrounds = list(sea_tiles(original, tile, screen)) if linked or leader else [tile]
    sheet = archive_entry((original/"FDOTHER.DAT").read_bytes(), 3)
    count, = struct.unpack_from("<H", sheet, 4)
    offsets = [*struct.unpack_from(f"<{count}I", sheet, 6), len(sheet)]
    ranges = []
    for index, (start, end) in enumerate(zip(offsets, offsets[1:])):
        lut = sheet[start:end]
        if len(lut) != 256:
            raise ValueError("invalid range LUT")
        for phase, background in enumerate(backgrounds):
            image = Image.frombytes("P", tile.size, background.tobytes().translate(lut))
            image.putpalette(assets["palette"])
            if not exact_tile(image.convert("RGB"), background, (0, 0)):
                ranges.append(([index, phase] if linked or leader else index, image))
    if not ranges:
        raise ValueError("no distinguishable range resource")
    if lower_actor is not None:
        # 11cac 在范围图之后画下邻角色。合成整格，不裁掉被头部遮挡的末六行。
        from run_original_player import cursor_assets
        sprites, _ = cursor_assets(original/"FDICON.B24", state, assets, raw_actor=lower_actor)
        full = []
        for index, image in ranges:
            for sprite in sprites:
                combined = image.copy()
                combined.paste(sprite, (0, 18), sprite.point(lambda v: 255 if v else 0, mode="L"))
                full.append((index, combined))
        ranges = full
    return tile, ranges


class Walk:
    def __init__(self, original, source, assets, data):
        self.east = source[META] == 3
        if self.east:
            check_turn(source, 3, data)
            wait_save(source)
            pos = native_focus_reference((0, 11), (6, 12), (9, 12), (24, 24))
            if (source[META+3:META+9] != bytes((0, 11, 6, 12, 6, 1)) or
                    any(step["camera"] != [0, 11] for step in pos["steps"]) or
                    visible_actor_at(source, (9, 12)) is not None):
                raise ValueError("unverified turn 3 path to the east")
            self.base, self.ranges = range_tiles(original, source, data, assets, (8, 12))
            _, self.left_ranges = range_tiles(original, source, data, assets, (6, 12))
        else:
            pos = self.north_route(source, data)
            self.base, self.ranges = range_tiles(original, source, data, assets, (7, 15))
        self.assets = assets
        self.focus = tuple(pos["screen"])
        self.oracle = PlayerOracle(source, actor_view(original, source, assets, 0), None, None)
        self.sprites, self.normal = cursor_assets(original/"FDICON.B24", source, assets, raw_actor=0)
        acted = bytearray(source)
        acted[UNITS+5] |= 0x80
        _, self.acted = cursor_assets(original/"FDICON.B24", acted, assets, raw_actor=0)
        panel = sheet_frame(archive_entry((original/"FDOTHER.DAT").read_bytes(), 5), 22, lmi=True)
        panel.putpalette(assets["palette"])
        if panel.size != (149, 42):
            raise ValueError("unexpected selection summary")
        self.edges = [(panel.crop(rect), (9+rect[0], 9+rect[1])) for rect in
                      ((0, 0, 149, 2), (0, 40, 149, 42), (0, 2, 2, 40), (147, 2, 149, 40))]

    @staticmethod
    def north_route(source, data):
        check_turn(source, 2, data)
        pos = native_focus_reference((0, 13), (6, 14), (7, 12), (24, 24))
        if (source[META+3:META+9] != bytes((0, 13, 6, 14, 6, 1)) or
                source[UNITS:UNITS+2] != bytes((7, 14)) or source[UNITS+5] or
                [(s["world"], s["camera"]) for s in pos["steps"]] !=
                [([7, 14], [0, 13]), ([7, 13], [0, 12]), ([7, 12], [0, 11])]):
            raise ValueError("unexpected camera or leader")
        return pos

    def east_match(self, name, frame):
        if name == "left-empty":
            return RoundOracle(self.assets, (196, 28)).closed_browse(frame)
        if name in ("east-command", "wait-selected"):
            return self.oracle.command(frame, self.focus, 3 if name == "wait-selected" else None)
        if name in ("leader", "acted"):
            x, sprites = (220, self.acted) if name == "acted" else (172, self.normal)
            if not exact_tile(frame, self.base, (196, 28)) or self.oracle.command(frame, (x, 28)):
                return None
            for index, (sprite, offset) in enumerate(sprites):
                if offset == -6 and match_indexed(frame, sprite, (x, 22))["ok"]:
                    return dict(kind="leader_browse", focus_screen=[x, 28], acted=name == "acted", sprite=index)
            return None
        step = {"selection": 0, "armed": 0, "east-one": 1, "east-two": 2}[name]
        x = 172+24*step
        if any(match_indexed(frame, edge, at)["ok"] != (step == 0) for edge, at in self.edges):
            return None
        if step:
            if (not match_indexed(frame, self.assets["cursor"], (x, 28))["ok"] or
                    not any(match_indexed(frame, sprite, (172, 22))["ok"] for sprite in self.sprites)):
                return None
        elif not any(offset == -6 and match_indexed(frame, sprite, (172, 22))["ok"]
                     for sprite, offset in self.normal):
            return None
        point, ranges = ((148, 28), self.left_ranges) if step else ((196, 28), self.ranges)
        for lut, tile in ranges:
            if exact_tile(frame, tile, point):
                return dict(kind="movement_range", focus_screen=[x, 28], focus_world=[7+step, 12],
                            camera=[0, 11], lut=lut)

    def at_leader(self, frame, steps=0, scroll=0, acted=False):
        x, y = self.focus
        y += 24*(scroll-steps)
        if steps == 2:
            if not match_indexed(frame, self.assets["cursor"], (x, y))["ok"]:
                return None
            candidates = [(sprite, 42) for sprite in self.sprites]
        else:
            candidates = [(im, offset) for im, offset in (self.acted if acted else self.normal)
                          if offset == (-6 if not steps else 0)]
        for phase, (image, offset) in enumerate(candidates):
            if match_indexed(frame, image, (x, y+offset))["ok"]:
                return dict(sprite=phase, focus_screen=[x, y], focus_world=[7, 12 if acted else 14-steps],
                            camera=[0, 11 if acted else 13-scroll], acted=acted)

    def match(self, name, frame):
        if self.east:
            return self.east_match(name, frame)
        menu = RoundOracle(self.assets, (148, 28))
        if name in ("left-empty", "empty-restored"):
            return menu.closed_browse(frame)
        if name in ("parent", "parent-restored"):
            return menu.menu(frame, 0)
        if name in ("save-disabled", "save-refused"):
            return menu.secondary(frame, 0, save_available=False)
        if name.endswith("-command") or name == "wait-selected":
            return self.oracle.command(frame, self.focus, 3 if name == "wait-selected" else None)
        if name in ("leader", "acted"):
            if self.oracle.command(frame, self.focus):
                return None
            hit = self.at_leader(frame, acted=name == "acted")
            if hit and exact_tile(frame, self.base, (172, 52 if name == "leader" else 100)):
                return dict(kind="leader_browse", **hit)
            return None
        steps = 1 if name.endswith("-north") else 2 if name.endswith("-destination") else 0
        # 18b84 在初选和取消后重入时显示状态板，首方向键后撤去。
        if any(match_indexed(frame, edge, at)["ok"] != (steps == 0) for edge, at in self.edges):
            return None
        # 原版取消后角色和焦点回到原格，镜头保留在卷屏后的位置。
        scroll = 2 if name == "cancelled" or name.startswith("move-") else steps
        hit = self.at_leader(frame, steps, scroll)
        if hit:
            for index, image in self.ranges:
                if exact_tile(frame, image, (172, 52+24*scroll)):
                    return dict(kind="movement_range", lut=index, tile=[7, 15], **hit)
