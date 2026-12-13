"""第 26、29 关的终止等待。使用原始对白、人物、字幕写点、标志和终画面。"""
from PIL import ImageChops

from fd2_battle_animation_frames import figani_parts
from fd2_opening_oracle import build_pages, portraits
from run_original_comparison import TOLERANCE, archive_entry, compare, decode_image
from run_original_player import exact_tile


def ending_pages(original, assets, stage, roster):
    # 25462、25975 的两条路径汇入 31bdf。长结局还要先取内部地图 30 的对白。
    if stage == 29:
        speakers = {record[8]: record[7] for record in roster}
        extra = build_pages(original, assets, stage_plan=[(30, 2)], text_identities_by_stage={30: speakers})
        if len(extra) != 19:
            raise ValueError("unexpected internal stage 30 story")
        resource, start, people = 30, 2, (37, 21, 26, 105, 32, 45, 32, 36)
    elif stage == 26:
        extra = []
        resource, start, people = 26, 17, (4, 21, 24, 26, 32, 36, 32)
    else:
        raise ValueError("not a terminal stage")
    stop = start+len(people)
    notices = build_pages(original, assets, stage_plan=[(resource, stop)],
                          fragment_indices_by_stage={resource: range(start, stop)},
                          cinematic_portraits={(resource, start+i): actor for i, actor in enumerate(people)})
    if [p["fragment"] for p in notices] != ([2, 3, 4, 5, 6, 7, 8, 8, 9] if stage == 29 else list(range(17, 24))):
        raise ValueError("unexpected ending notices")
    return extra+notices


def ending_steps(total):
    """选中主角并取消后进入首个对白。仅在首张人物卡确认一次加速，依次等到原画出现。"""
    for n in range(1, total):
        yield f"story-{n:02d}", "ENTER"
    yield "credits-first", "ENTER"
    yield "credits-last", "ENTER"
    yield "logo", None
    for n in range(20):
        yield f"caption-{n:02d}", None
    yield "terminal", None
    yield "terminal-enter", "ENTER"
    yield "terminal-escape", "ESC"
    yield "terminal-held", None


def caption_match(frame, part):
    # 只核对 RLE 确实写入的所有像素。包含显式的黑色像素，跳过动态背景。
    x, y = part["at"]
    img, mask = part["image"], part["mask"]
    actual = frame.crop((x, y, x+img.width, y+img.height))
    delta = ImageChops.difference(img.convert("RGB"), actual.convert("RGB"))
    delta.paste((0, 0, 0), (0, 0, img.width, img.height), ImageChops.invert(mask))
    maximum = max(high for _, high in delta.getextrema())
    pixels = mask.histogram()[255]
    if pixels and maximum <= TOLERANCE:
        return dict(kind="caption", part=part["index"], checked_pixels=pixels, max_channel_delta=maximum)
    return None


def caption_resource(part, index):
    # FDOTHER 58 的每段字幕包含十种颜色。原版第二段整帧只有 28 色，不能按标题的色数判空。
    pixels, mask = part["image"], part["mask"]
    x, y = part["at"]
    if (part["index"] != index or pixels.size != mask.size or
            not (0 <= x < x+pixels.width <= 320 and 0 <= y < y+pixels.height <= 200)):
        raise ValueError("invalid ending caption position or order")
    colors = {rgb for rgb, m in zip(pixels.convert("RGB").getdata(), mask.getdata()) if m == 255}
    if len(colors) != 10 or mask.histogram()[255] < 3000:
        raise ValueError("empty or incomplete ending caption resource")


def role_background(other):
    """sub_31C49 @0x31c49 的 FDOTHER 56 和 dialog_box_draw_tiles @0x168b6 的 5×5 头像框。"""
    from fd2_opening_oracle import raw_ui
    base = decode_image(archive_entry(other, 56))
    sheet = archive_entry(other, 5)
    for row, ids in enumerate(((1, 5, 9, 9, 9, 6, 2), (3, 7, 12, 12, 12, 8, 4))):
        for x, tile in zip((5, 8, 24, 40, 56, 72, 88), ids):
            base.paste(raw_ui(sheet, tile), (x, 7+83*row))
    for y, a, b in zip((10, 26, 42, 58, 74), (14, 10, 10, 10, 16), (15, 11, 11, 11, 17)):
        base.paste(raw_ui(sheet, a), (5, y))
        base.paste(raw_ui(sheet, b), (88, y))
    return base


def role_frames(original, member, faces, *, last):
    from fd2_magic_list_oracle import fragment, glyphs
    from fd2_opening_oracle import fragments
    other = (original/"FDOTHER.DAT").read_bytes()
    text = (original/"FDTXT.DAT").read_bytes()
    ui, font = archive_entry(text, 0), archive_entry(other, 4)
    stories = dict(fragments(text, 30, 46))
    if any(stories[k][-1:] != [-1] for k in (10, 11, 12+member[8], 45)):
        raise ValueError("missing credits text terminator")
    parts, _ = figani_parts((original/"FIGANI.DAT").read_bytes(), member[7]*3)
    background = role_background(other)
    for face, portrait in enumerate(faces):
        for part in parts:
            base = background.copy()
            base.paste(portrait, (8, 10))
            base.paste(part["image"], part["at"], part["mask"])
            for pos, tokens in (((105, 18), stories[10][:-1]), ((155, 18), fragment(ui, 1+member[8])),
                                ((105, 38), stories[11][:-1]), ((155, 38), fragment(ui, 150+member[32]))):
                if any(t < 0 for t in tokens) or pos[0]+len(tokens)*16 > base.width:
                    raise ValueError("bad credit label")
                glyphs(base, font, tokens, *pos, 205)
            for story in ([12+member[8], 45] if last else [12+member[8]]):
                card = base.copy()
                x, y = 8, 100
                for token in stories[story][:-1]:
                    if token == -2:
                        x, y = 8, y+20
                    elif token < 0 or x+16 > 320 or y+17 > 200:
                        raise ValueError("unknown or clipped credit text")
                    else:
                        glyphs(card, font, [token], x, y, 205)
                        x += 16
                card.putpalette(portrait.getpalette())
                yield (face*3, part["index"], story), card


def match_role(frame, variants):
    from analyze_fd2_opening_frames import rgb
    if frame.mode != "RGB" or frame.size != (320, 200):
        raise ValueError("invalid credit image")
    hits = [key for key, card in variants if rgb(card).tobytes() == frame.tobytes()]
    if not hits:
        raise ValueError("unrecognized credit card")
    return hits


class Ending:
    def __init__(self, original, assets, roster):
        self.original, self.roster = original, roster
        other = (original/"FDOTHER.DAT").read_bytes()
        palette = assets["palette"]
        self.cards = {}
        for name, raw in (("credits-first", len(roster)-1), ("credits-last", 1)):
            person = roster[raw]
            self.cards[name] = (raw, person[7], person[8], portraits(original, person[7], palette, False))
        self.background = decode_image(archive_entry(other, 56)).crop((0, 0, 320, 4))
        self.background.putpalette(palette)
        self.parts, _ = figani_parts(other, 58)
        colors = archive_entry(other, 57)
        if len(colors) != 768 or max(colors) > 63 or len(self.parts) != 20:
            raise ValueError("wrong montage resources")
        for index, part in enumerate(self.parts):
            part["image"].putpalette([v << 2 for v in colors])
            caption_resource(part, index)
        self.logo, self.final = (decode_image(archive_entry(other, index)) for index in (60, 59))
        for image in (self.logo, self.final):
            image.putpalette(palette)

    def check_cards(self, frames):
        # 采集仍按头像和顶部背景定位。归档时独立重建整张卡，保留所有等像帧号。
        results = {}
        for name, (raw, unit, text, faces) in self.cards.items():
            variants = role_frames(self.original, self.roster[raw], faces, last=raw == 1)
            results[name] = dict(raw=raw, unit=unit, text=text, matches=match_role(frames[name], variants))
        return results

    def match(self, name, frame):
        if name in self.cards:
            raw, unit, text, faces = self.cards[name]
            bg = exact_tile(frame, self.background, (0, 0))
            if bg:
                for i, face in enumerate(faces):
                    hit = exact_tile(frame, face, (8, 10))
                    if hit:
                        return dict(kind=name, raw=raw, unit=unit, text_id=text, background=bg,
                                    portrait=hit, phase=3*i)
        elif name.startswith("caption-"):
            return caption_match(frame, self.parts[int(name[8:])])
        elif name in ("logo", "terminal", "terminal-enter", "terminal-escape", "terminal-held"):
            hit = compare(self.logo if name == "logo" else self.final, frame)
            if hit["ok"]:
                return dict(kind=name, **hit)
        else:
            raise ValueError(name)
        return None
