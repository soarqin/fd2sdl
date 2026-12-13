"""首两关自然 END 路线的增援、对白、空格和存档判据。"""
from itertools import permutations
import struct

from fd2_g3_prepare_pages import notice, notice_match
from fd2_opening_oracle import build_pages, geometry, page_match
from fd2_reward_oracle import GROWTH_FIELDS, page_match as reward_match, reward_pages, reward_tables
from run_original_battle_menu import match_indexed
from run_original_comparison import archive_entry
from run_original_end_turn import META, STRIDE, UNITS, RoundOracle
from run_original_player import exact_tile, sheet_frame, sprite_cursor


# 事件发生在结束该玩家回合之后。第 3 回合先由组 3 入场，组 7 随后追加。
GROUPS = {2: (), 3: (3, 7), 4: (4,), 5: (5,), 6: (6,)}
FRAGMENTS = {2: (), 3: (11, 3), 4: (4,), 5: (5,), 6: (6,)}
RETREAT = [(1, 15), (3, 45), (1, 61), (3, 94)]
STAGE0_TURNS = range(3, 15)
VILLAGE_TURNS = range(2, 11)


def after_arrivals(metadata, rosters, by_turn):
    """首战触发器只到第 6 回合。后续 END 不产生新的定时增援或入场对白。"""
    if (metadata[:3] != bytes((0, 4, 30)) or metadata[15:51] != bytes((255, 255, 0))*12 or
            len(rosters[7]) != 27):
        raise ValueError("unexpected late turn event or roster")
    for turn in range(7, STAGE0_TURNS.stop-1):
        rosters[turn+1] = rosters[7].copy()
        by_turn[turn] = []


def resources(original, assets):
    data = (original / "FDFIELD.DAT").read_bytes()
    grid, metadata = archive_entry(data, 0), archive_entry(data, 1)
    if (struct.unpack_from("<HH", grid) != (24, 24) or len(metadata) != 937 or
            list(metadata[3:15]) != [3, 0, 1, 4, 1, 0, 5, 2, 0, 6, 3, 1]):
        raise ValueError("unexpected stage 0 resource")
    templates = [metadata[131+26*i:157+26*i] for i in range(metadata[2])]
    actors = [(u["side"], u["unit_id"]) for u in geometry(original)["actors"]]
    rosters = {2: actors.copy()}
    for turn, groups in GROUPS.items():
        for group in groups:
            actors.extend((t[0], t[1]) for t in templates if t[21] == group)
        rosters[turn+1] = actors.copy()
    if [len(rosters[n]) for n in range(2, 8)] != [12, 12, 14, 18, 23, 27]:
        raise AssertionError("stage 0 arrival counts changed")
    ids = [a[1] for a in actors]
    fragments = [k for group in FRAGMENTS.values() for k in group] + [7]
    pages = build_pages(original, assets, stage_plan=((0, 12),), identities_by_stage={0: ids},
                        text_identities_by_stage={0: {i: i for i in ids}}, fragment_indices_by_stage={0: fragments})
    by_turn = {turn: [p for k in keys for p in pages if p["fragment"] == k] for turn, keys in FRAGMENTS.items()}
    retreat = [p for p in pages if p["fragment"] == 7]
    if [(p["portrait_id"], p["token_offset"]) for p in retreat] != RETREAT:
        raise AssertionError("unexpected stage 0 retreat sequence")
    if [len(by_turn[t]) for t in range(2, 7)] != [0, 14, 2, 11, 7]:
        raise AssertionError("unrecognized reinforcement dialogue count")
    after_arrivals(metadata, rosters, by_turn)
    shape = (original / "FDSHAP.DAT").read_bytes()
    tables, proof = reward_tables(original / "FD2.EXE")
    if proof["growth_branch"] != "740e":
        raise ValueError("this route expects the original random growth branch")
    # 第 5、6 回合实窗出现的普通掉落。不代选背包或丢弃。
    other = (original / "FDOTHER.DAT").read_bytes()
    text = dict(palette=assets["palette"], font=archive_entry(other, 4),
                portraits=(original / "DATO.DAT").read_bytes(),
                text=archive_entry((original / "FDTXT.DAT").read_bytes(), 0))
    levels = {identity: notice(text, 489, portrait=identity, xy=(95, 138))
              for side, identity in actors if side == 2}
    loot = [(notice(text, 432, portrait=identity, dynamic=181+192, xy=(99, 127)), 192)
            for identity in levels]
    loot += [(notice(text, 435, portrait=identity, value=1000, xy=(99, 127)), 1000)
             for identity in levels]
    return dict(grid=grid, tiles=archive_entry(shape, 0), attrs=archive_entry(shape, 1),
                icons=(original/"FDICON.B24").read_bytes(),
                rosters=rosters, by_turn=by_turn, growth=tables["growth"], loot=loot,
                text=text, levels=levels, retreat=retreat)


def village_arrivals(metadata, initial, arrived, dialogs):
    """第 3 回合之后没有定时增援。也不把结算时的组 4 队员算进活动名单。"""
    if (metadata[3:6] != bytes((3, 6, 1)) or metadata[6:51] != bytes((255, 255, 0))*15 or
            len(initial) != 21 or len(arrived) != 27 or arrived[:21] != initial):
        raise ValueError("unexpected village event or roster")
    rosters = {1: initial}
    by_turn = {}
    for turn in VILLAGE_TURNS:
        rosters[turn] = (initial if turn <= 3 else arrived).copy()
        by_turn[turn-1] = dialogs if turn == 4 else []
    return rosters, by_turn


def village_resources(original, assets, source):
    """第 1 关的第 3 回合友军阶段触发 34778，组 3 追加在村民和首批敌军之后。"""
    field = (original/"FDFIELD.DAT").read_bytes()
    grid, metadata = archive_entry(field, 3), archive_entry(field, 4)
    if (struct.unpack_from("<HH", grid) != (27, 21) or len(metadata) != 1171 or
            metadata[:6] != bytes((1, 5, 40, 3, 6, 1)) or source[:1171] != metadata):
        raise ValueError("invalid stage 1 map or turn 3 trigger")
    templates = [metadata[131+i*26:157+i*26] for i in range(40)]
    initial = [(2, i) for i in (0, 9, 4, 30, 1)]
    initial += [(row[0], row[1]) for group in (1, 2) for row in templates if row[21] == group]
    group3 = [row for row in templates if row[21] == 3]
    if (len(initial) != 21 or len(group3) != 6 or
            any(row[:2] != bytes((0, 96)) or row[4] != 3 for row in group3) or
            [source[UNITS+i*STRIDE+50] for i in range(5, 11)] != list(range(11, 17))):
        raise ValueError("unexpected village dialogue or group 3 identities")
    arrived = initial+[(row[0], row[1]) for row in group3]
    ids = [i for _, i in arrived]
    pages = build_pages(original, assets, stage_plan=((1, 17),), identities_by_stage={1: ids},
                        text_identities_by_stage={1: {i: i for i in ids}},
                        fragment_indices_by_stage={1: [4, *range(11, 17)]})
    dialogs = [p for p in pages if p["fragment"] == 4]
    losses = [p for p in pages if p["fragment"] != 4]
    if len(dialogs) != 9 or [(p["fragment"], p["portrait_id"]) for p in losses] != [
            (i+6, initial[i][1]) for i in range(5, 11)]:
        raise ValueError("unrecognized village dialogue")
    shape = (original/"FDSHAP.DAT").read_bytes()
    rosters, by_turn = village_arrivals(metadata, initial, arrived, dialogs)
    return dict(stage=1, grid=grid, tiles=archive_entry(shape, 2), attrs=archive_entry(shape, 3),
                icons=(original/"FDICON.B24").read_bytes(),
                rosters=rosters, by_turn=by_turn, losses=losses, levels={}, retreat=[])


class CounterReward:
    """首战反击升级。按已显示的增量构造下一页，不预设随机结果。"""

    def __init__(self, original, assets, growth, actor, gain):
        self.original, self.assets = original, assets
        self.actor, self.gain = actor, gain
        self.events = [dict(fragment=488, value=gain, line=0, requires_key=False)]
        self.options = [[(489, 0)]]
        for i, (_, fragment) in enumerate(GROWTH_FIELDS):
            low, high = growth[2*i:2*i+2]
            if low == high == 0:
                continue
            if not 0 < low <= high:
                raise ValueError("unverified optional growth step")
            self.options.append([(fragment, n) for n in range(low, max(low+1, high))])
        self.choices = None

    @property
    def pending(self):
        return 1 < len(self.events) <= len(self.options)

    def accept(self, frame):
        i = len(self.events)-1
        if i == len(self.options):
            return None
        if self.choices is None:
            self.choices = []
            for fragment, value in self.options[i]:
                event = dict(fragment=fragment, value=value, line=min(i+1, 2),
                             scroll_before=i >= 2, requires_key=True)
                page = reward_pages(self.original, self.assets, self.actor, self.events + [event])[-1]
                self.choices.append((event, page))
        for event, page in self.choices:
            detail = reward_match(frame, page, self.assets)
            if detail:
                self.events.append(event)
                self.choices = None
                return dict(**detail, actor=self.actor, gain=self.gain, value=event["value"])


class BattleNotices:
    """从原资源逐页识别退场、战利品和升级。开始后必须走完该段全部按键。"""

    def __init__(self, original, assets, data, turn):
        self.original, self.assets, self.data = original, assets, data
        self.turn = turn
        self.level = None
        self.loot_seen = set()
        self.retreat_index = 0
        self.done = set()
        self.gain_text = None
        self.villager_page_open = False

    @property
    def pending(self):
        return (self.level is not None and self.level.pending or
                0 < self.retreat_index < len(self.data["retreat"]))

    def accept(self, frame):
        if self.data.get("stage") == 1:
            # 只有一页的退场提示在确认后还可能短暂留屏，不重复发键。
            hits = [hit for page in self.data["losses"]
                    if match_indexed(frame, self.assets["dialog_top"], page["border_position"])["ok"]
                    and (hit := page_match(frame, page, self.assets))]
            if not hits:
                self.villager_page_open = False
            elif not self.villager_page_open:
                self.villager_page_open = True
                return dict(hits[0], kind="villager_wait", actor=hits[0]["portrait_id"], gain=0,
                            fragment=[hit["fragment"] for hit in hits], value=hits[0]["token_offset"])
            return None
        if self.level is not None and self.level.pending:
            return self.level.accept(frame)
        if self.turn >= 3 and self.retreat_index < len(self.data["retreat"]):
            page = self.data["retreat"][self.retreat_index]
            if match_indexed(frame, self.assets["dialog_top"], page["border_position"])["ok"]:
                hit = page_match(frame, page, self.assets)
                if hit:
                    self.retreat_index += 1
                    return dict(hit, kind="retreat_wait", actor=page["portrait_id"], gain=0,
                                value=page["token_offset"])
            if self.retreat_index:
                return None
        border = match_indexed(frame, self.assets["dialog_top"], (5, 112))
        if not border["ok"]:
            return None
        if self.turn >= 5:
            for page, value in self.data["loot"]:
                key = (page["portrait"], page["fragment"])
                if key in self.loot_seen:
                    continue
                hit = notice_match(frame, page)
                if hit:
                    self.loot_seen.add(key)
                    return dict(hit, kind="reward_resource_wait", value=value, actor=page["portrait"],
                                gain=0, dialog_border=border)
        for identity, expected in self.data["levels"].items():
            if (identity in self.done or (2, identity) not in self.data["rosters"][self.turn] or
                    not notice_match(frame, expected)):
                continue
            if self.gain_text is None:
                self.gain_text = {
                    n: notice(self.data["text"], 488, portrait=identity, value=n, xy=(95, 119))["text"].crop(
                        (94, 119, 223, 136)) for n in range(1, 100)}
            gains = [n for n, page in self.gain_text.items() if match_indexed(frame, page, (94, 119))["ok"]]
            if len(gains) != 1:
                return None
            growth = self.data["growth"][identity*11:identity*11+11]
            level = CounterReward(self.original, self.assets, growth, identity, gains[0])
            found = level.accept(frame)
            if found:
                self.level = level
                self.done.add(identity)
                return found


def reward_key(detail):
    return [detail[key] for key in ("actor", "gain", "fragment", "value")]


def verify_late_end(before, after, rewards):
    """首战第 7 回合以后直接 END。记录哪些单位改变可变字段，其余字节必须原样保留。"""
    changes = []
    for raw in range(before[META+1]):
        at = UNITS+raw*STRIDE
        old, new = before[at:at+STRIDE], after[at:at+STRIDE]
        different = {i for i, (x, y) in enumerate(zip(old, new)) if x != y}
        if old[5] & 1:
            if different:
                raise AssertionError(f"hidden actor {raw} changed")
            continue
        hp, maximum = struct.unpack_from("<HH", new, 64)
        if hp > maximum or new[5] != int(hp == 0):
            raise AssertionError(f"unexpected HP or flags at actor {raw}")
        allowed = {5, 64, 65}
        if raw == 13 and old[6] == 2 and new[6] == 1:
            allowed.add(6)  # 转为友军另核四页对白。
        if new[6] != 2:
            allowed.update((0, 1))
        if old[6] == 2:
            allowed.add(60)
            pages = [event[2] for event in rewards if event[0] == old[7]]
            if 432 in pages:
                allowed.update(range(10, 26))  # 逐格写入由 verify_reward_writes 核验。
            if 489 in pages:
                allowed.add(33)
                allowed.update(range(72, 80))
                for field, fragment in GROWTH_FIELDS:
                    if fragment in pages:
                        allowed.update((field, field+1))
        if different-allowed:
            raise AssertionError(f"unrelated bytes changed at actor {raw}: {sorted(different-allowed)}")
        if different:
            changes.append(dict(raw=raw, offsets=sorted(different), before=list(old[:2]), after=list(new[:2]),
                                hp=[struct.unpack_from("<H", old, 64)[0], hp], removed=hp == 0))
    return changes


def verify_reward_writes(before, after, rewards):
    if before[META+2] == 1:
        # 相同文字和头像不能区分同一组村民。逐页保留候选，要求恰能匹配实际退场集合。
        lost = []
        for raw in range(5, 11):
            at = UNITS+raw*STRIDE
            if before[at+5] & 1 and not after[at+5] & 1:
                raise AssertionError("villager reappeared")
            if not before[at+5] & 1 and after[at+5] & 1:
                if any(after[at+64:at+66]):
                    raise AssertionError("villager disappeared without lethal damage")
                lost.append((before[at+7], before[at+50]))
        if (len(lost) != len(rewards) or not any(all(
                event[0] == actor and fragment in event[2] for event, (actor, fragment) in zip(rewards, order))
                for order in permutations(lost))):
            raise AssertionError("missing or incorrect villager dialogue")
        return
    # field_stage0_ally_side1_event @0x34738 写 raw13+6 并播放片段 7。
    # raw12 退场，raw13 转为友军。后者的隐藏位不是阵营字段。
    first, ally = UNITS+12*STRIDE, UNITS+13*STRIDE
    retreat = [r for r in rewards if r[2] == 7]
    converted = (after[META+1] >= 14 and after[ally+6] == 1 and
                 (before[META+1] < 14 or before[ally+6] == 2))
    if retreat or converted:
        if (not converted or after[first+5] & 1 == 0 or after[first+6:first+8] != bytes((2, 1)) or
                after[ally+7] != 3 or retreat != [[i, 0, 7, k] for i, k in RETREAT]):
            raise AssertionError("retreat pages or ally side change missing")
    earned = sum(value for _, _, fragment, value in rewards if fragment == 435)
    if (struct.unpack_from("<I", after, META+10)[0] !=
            struct.unpack_from("<I", before, META+10)[0] + earned):
        raise AssertionError("amount of gold does not match the loot dialogue")
    for identity, _, fragment, value in rewards:
        if fragment == 7:
            continue
        positions = [UNITS+i*STRIDE for i in range(before[META+1])
                     if before[UNITS+i*STRIDE+6:UNITS+i*STRIDE+8] == bytes((2, identity))]
        if len(positions) != 1:
            raise AssertionError("unknown or ambiguous reward actor")
        at = positions[0]
        if fragment == 435:
            continue
        if fragment == 432:
            old = before[at+10:at+26]
            new = after[at+10:at+26]
            empty = next((i for i in range(0, 16, 2) if old[i] & 128), None)
            if empty is None or new != old[:empty]+bytes((0, value))+old[empty+2:]:
                raise AssertionError("announced loot missing or overwrote another inventory slot")
        elif fragment == 489:
            if after[at+0x21] != before[at+0x21]+1:
                raise AssertionError("announced level-up missing")
        else:
            offset = at + next(i for i, k in GROWTH_FIELDS if k == fragment)
            if struct.unpack_from("<H", after, offset)[0] != struct.unpack_from("<H", before, offset)[0]+value:
                raise AssertionError("growth different from the number in the dialogue")
    if before[META] >= 7:
        return verify_late_end(before, after, rewards)


def check_turn(plain, turn, data, prior=None):
    if len(plain) != 0x59cb or sum(plain[:-4]) != int.from_bytes(plain[-4:], "little"):
        raise AssertionError("invalid archive")
    actors = data["rosters"][turn]
    stage = data.get("stage", 0)
    width, height = (27, 21) if stage == 1 else (24, 24)
    roster = 4 if stage == 0 and turn <= 3 else 5
    if plain[META:META+3] != bytes((turn, len(actors), stage)) or plain[META+9] != roster:
        raise AssertionError(f"wrong turn, stage, or arrival count on turn {turn}")
    cx, cy, x, y, rx, ry = plain[META+3:META+9]
    if (x-cx, y-cy) != (rx, ry) or rx >= 13 or ry >= 8 or cx > width-13 or cy > height-8:
        raise AssertionError("bad saved focus")
    if [plain[0x8a3 + i*STRIDE + 7] for i in range(roster)] != [0, 9, 4, 30, 1][:roster]:
        raise AssertionError("unexpected persistent party after arrival")
    records = []
    for i, (side, identity) in enumerate(actors):
        u = plain[UNITS+i*STRIDE:UNITS+(i+1)*STRIDE]
        if i == 13 and (side, identity) == (2, 3) and plain[UNITS+12*STRIDE+5] & 1:
            side = 1
        if u[6:8] != bytes((side, identity)):
            raise AssertionError(f"wrong reinforcement order at actor {i}")
        if not u[5] & 1 and (u[0] >= width or u[1] >= height):
            raise AssertionError(f"visible actor {i} outside stage {stage}")
        if stage == 1 and i >= 21 and (u[33] != 3 or u[5] & 0x80):
            raise AssertionError("unexpected reinforcement level or acted bit")
        records.append(dict(raw=i, side=side, unit=identity, position=list(u[:2]),
                            flags=u[5], hp=int.from_bytes(u[64:66], "little")))
    if prior is not None:
        # 这些回合只从空格选择 END。入场只追加名册，不能重建前面的记录和未用区。
        if prior[META] != turn-1 or prior[META+9] != (4 if stage == 0 and turn <= 4 else 5):
            raise AssertionError("incorrect previous turn")
        for start, end in ((0, 0x8a3+prior[META+9]*STRIDE), (0x8a3+roster*STRIDE, UNITS),
                           (UNITS+len(actors)*STRIDE, META), (META+14, 0x59c7)):
            if prior[start:end] != plain[start:end]:
                raise AssertionError(f"unrelated bytes changed at {start:#x}..{end:#x}")
        if stage == 1 and plain[META+10:META+14] != prior[META+10:META+14]:
            raise AssertionError("unexpected change of gold in the village")
    return dict(turn=turn, focus=[x, y], camera=[cx, cy], units=records, roster=roster)


def leader_focus(frame, assets):
    # 下格角色可能遮住光标末 6 行。保留主角的整个 24x24 精灵和可见光标。
    matches = []
    for y in range(28, 173, 24):
        for x in range(4, 293, 24):
            for index, tile in enumerate(assets["leader_cursors"][:3]):
                if match_indexed(frame, tile.crop((0, 0, 24, 24)), (x, y-6))["ok"]:
                    oracle = RoundOracle(assets, (x, y))
                    if not oracle.menu(frame) and not oracle.buttons(frame):
                        matches.append((x, y, index))
                    break
    if len(matches) == 1:
        x, y, phase = matches[0]
        return dict(kind="leader_cursor", focus_screen=[x, y], sprite_frame=phase)


def overlap_match(frame, tile, at, sprite):
    """下格精灵向上伸六行。核完整精灵和整块叠加图，不跳过被遮挡的像素。"""
    if tile.size != (24, 24) or sprite.size != (24, 24) or not sprite.crop((0, 0, 24, 6)).getbbox():
        return False
    if not match_indexed(frame, sprite, (at[0], at[1]+18))["ok"]:
        return False
    combined = tile.convert("RGB")
    combined.paste(sprite.convert("RGB"), (0, 18), sprite.point(lambda p: 255 if p else 0, mode="L"))
    return bool(exact_tile(frame, combined, at))


def check_neighbor(target, snapshot):
    x, y = target["world"]
    visible = [u for u in snapshot["units"] if not u["flags"] & 1]
    if any(u["position"] == [x, y] for u in visible):
        raise AssertionError("save cursor landed on an actor")
    if "below" in target and [u["unit"] for u in visible if u["position"] == [x, y+1]] != [target["below"]]:
        raise AssertionError("saved actor below cursor differs from the observed sprite")


def neighbor_oracle(target, assets, data):
    frames = []
    if "below" in target:
        for phase in range(3):
            sprite = sheet_frame(data["icons"], target["below"]*12+phase)
            frames.append((phase, sprite_cursor(assets, sprite, below=True)))
    return RoundOracle(assets, target["focus_screen"], cursor_frames=frames)


def empty_neighbor(frame, focus, state, assets, data, *, leader=None):
    # 优先选择整块地形可见的相邻空格，再验下方精灵覆盖上边缘的情况。
    x, y = state[UNITS:UNITS+2] if leader is None else leader
    width, height = struct.unpack_from("<HH", data["grid"])
    sx, sy = focus
    candidates = []
    for key, dx, dy in (("LEFT", -1, 0), ("RIGHT", 1, 0), ("DOWN", 0, 1), ("UP", 0, -1)):
        if ((dx < 0 and sx <= 52) or (dx > 0 and sx >= 268) or
                (dy < 0 and sy <= 52) or (dy > 0 and sy >= 148)):
            continue
        tx, ty = x+dx, y+dy
        if not 0 <= tx < width or not 0 <= ty < height:
            continue
        cell = struct.unpack_from("<I", data["grid"], 4+4*(width*ty+tx))[0]
        if cell >> 10 or data["attrs"][cell*4]:
            continue
        tile = sheet_frame(data["tiles"], cell)
        tile.putpalette(assets["palette"])
        at = (sx+24*dx, sy+24*dy)
        target = dict(key=key, focus_screen=list(at), world=[tx, ty], tile=cell)
        if exact_tile(frame, tile, at):
            return target
        if at[1]+42 <= 196 and exact_tile(frame, tile.crop((0, 0, 24, 18)), at):
            candidates.append((target, tile, at))
    for target, tile, at in candidates:
        hits = []
        for identity in sorted({i for _, i in data["rosters"][state[META]+1]}):
            for phase in range(3):
                sprite = sheet_frame(data["icons"], identity*12+phase)
                sprite.putpalette(assets["palette"])
                if overlap_match(frame, tile, at, sprite):
                    hits.append((identity, phase))
        if len({i for i, phase in hits}) == 1:
            return dict(target, below=hits[0][0], phases=[phase for _, phase in hits])
    raise AssertionError("no verified empty adjacent tile for Save")
