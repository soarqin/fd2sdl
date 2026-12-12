"""Rebuild proven animation phases in the original 320x200 index plane."""

import re
from functools import cache
from struct import unpack, unpack_from
from zlib import crc32

from PIL import Image

from fdps.index_inputs import archived_entries
from fdps_reference_cel import cel_frame
from fdps_reference_palette import indexed_frame, original_dac_run, original_vga_plane, terrain_palette


DIALOGUE_COPY = re.compile(r"^FDPS dialogue raster .*? used=(\d+) camera=\((-?\d+),(-?\d+)\)"
                           r" indices=([0-9a-f]+)$", re.MULTILINE)
FIELD_COPY = re.compile(r"^FDPS field scanout (\S+) palette=(\d+) camera=\((-?\d+),(-?\d+)\)"
                        r" indices=([0-9a-f]+) colors=([0-9a-f]+) copy_ns=(\d+) ", re.MULTILINE)


def changing_pixels(poses, position, *, clip, background=None):
    left, top = position
    width, height = poses[0].size
    assert all(pose.size == (width, height) for pose in poses)
    offsets, variants = [], [bytearray() for _ in poses]
    for y in range(max(0, clip[1] - top), min(height, clip[3] - top)):
        for x in range(max(0, clip[0] - left), min(width, clip[2] - left)):
            values = [pose.getpixel((x, y)) for pose in poses]
            if len(set(values)) == 1:
                continue
            if min(values) < 0:
                assert background is not None, (position, x, y)
                value = background.getpixel((left + x - 9, top + y - 120))
                assert value > 0
                values = [index if index >= 0 else value for index in values]
            offsets.append((top + y) * 320 + left + x)
            for variant, value in zip(variants, values, strict=True):
                variant.append(value)
    assert offsets
    return offsets, [bytes(variant) for variant in variants]


def dialogue_arrow(misc):
    # sub_203D0 @0x204d7 and @0x204ee draw frames 72..75 at work (300,186).
    # sub_2F390 @0x204bb has already composited the MESSAGE.CEL panel underneath.
    command = misc["MISC.VFS/COMMAND.CEL"]
    panel = cel_frame(misc["MISC.VFS/MESSAGE.CEL"], 0)
    return changing_pixels([cel_frame(command, i) for i in range(72, 76)], (280, 166),
                           clip=(4, 4, 316, 196), background=panel)


def map_tiles(install, stage, layer=0):
    field = (install / "FIELD1.VFS").read_bytes()
    name = f"M{stage:02d}{layer}"
    mpl = dict(archived_entries(field, "FIELD1.VFS", ".MPL"))[f"FIELD1.VFS/{name}.MPL"]
    cel = dict(archived_entries(field, "FIELD1.VFS", ".CEL"))[f"FIELD1.VFS/{name}.CEL"]
    width, height = unpack_from("<2H", mpl, 7)
    assert len(mpl) == 11 + 2 * width * height

    def tile_at(x, y):
        assert 0 <= x < width and 0 <= y < height
        return unpack_from("<H", mpl, 11 + 2 * (y * width + x))[0]

    return cel, tile_at


def type_two_art(install, stage):
    # The cells in these fixtures are unmodified, visible base-layer art.
    # sub_2C330 @0x2c542 selects tile + 96 * ((tick // 4) & 3).
    cel, tile_at = map_tiles(install, stage)
    descriptors = (install / "FIELD2.VFS").read_bytes()
    attributes = dict(archived_entries(descriptors, "FIELD2.VFS", ".DAT"))[f"FIELD2.VFS/ATTR{stage:02d}0.DAT"]

    @cache
    def frames(tile):
        poses = [cel_frame(cel, tile + 96 * phase) for phase in range(4)]
        assert poses[0].size == (24, 24)
        return poses

    def animation_at(x, y):
        tile = tile_at(x, y)
        return frames(tile) if attributes[17 + 4 * tile] & 0x87 == 2 else ()

    return animation_at


def type_two_cells(install, stage, camera, cells):
    animation_at = type_two_art(install, stage)
    patches = []
    for x, y in cells:
        poses = animation_at(x, y)
        assert poses, (stage, x, y)
        patches.append(changing_pixels(poses, (4 + 24 * x - camera[0], 4 + 24 * y - camera[1]),
                                       clip=(4, 4, 316, 196)))
    return patches


def map21_focus_planes(animation_at, camera, plane):
    # sub_2C330 @0x2c542 reads the clock for each tile in raster order. A
    # single draw in these focus records spans at most one four-step boundary.
    cx, cy = camera
    assert cx % 24 == cy % 24 == 0
    patches = []
    for y in range(cy // 24, cy // 24 + 8):
        for x in range(cx // 24, cx // 24 + 13):
            art = animation_at(x, y)
            if not art or any(frame.getextrema()[0] < 0 for frame in art) or all(
                    frame.tobytes() == art[0].tobytes() for frame in art[1:]):
                continue
            offsets, poses = changing_pixels(art, (4 + 24 * x - cx, 4 + 24 * y - cy), clip=(4, 4, 316, 196))
            if bytes(plane[offset] for offset in offsets) in poses:
                patches.append(((x, y), offsets, poses))
    yield plane, {}
    for phase in range(4):
        later = (phase + 1) & 3
        updated = bytearray(plane)
        for _, offsets, poses in patches:
            for offset, index in zip(offsets, poses[later], strict=True):
                updated[offset] = index
        yield bytes(updated), dict(tile=later)
        for cell, offsets, poses in patches:
            for offset, index in zip(offsets, poses[phase], strict=True):
                updated[offset] = index
            yield bytes(updated), dict(tile=phase, through_cell=cell)


def map02_dialogue_palette(install, executable, image, camera, terrain):
    # sub_2EAB0 uses these original DAC runs for MAP02. Only recolor exposed
    # terrain pixels whose original CEL indices agree with the captured RGB.
    channels = (0x2b2bb, 0x2b2d8, 0x2b2f5)
    palettes = []
    for phase in range(15):
        colors = [(value << 2) | (value >> 4) for value in original_dac_run(executable, channels, phase, 15)]
        palettes.append(tuple(zip(colors[::3], colors[1::3], colors[2::3])))
    cel, tile_at = map_tiles(install, 2)

    @cache
    def tile_frame(x, y):
        return cel_frame(cel, tile_at(x, y))

    cx, cy = camera
    plane = image.resize((320, 200), Image.Resampling.NEAREST)
    pixels = plane.load()
    active = []
    for y in range(4, 196):
        if 120 <= y < 175:  # MESSAGE.CEL and the dialogue arrow can cover terrain here.
            continue
        ty, sy = divmod(y + cy - 4, 24)
        for x in range(4, 316):
            tx, sx = divmod(x + cx - 4, 24)
            index = tile_frame(tx, ty).getpixel((sx, sy))
            # 单位或界面可以遮住地形。只有原图颜色属于该地形索引的原版 DAC 周期才会换色。
            if 240 <= index < 255 and any(pixels[x, y] == dac[index - 240] for dac in palettes):
                active.append((x, y, index - 240))
    original = [phase for phase, dac in enumerate(palettes)
                if all(pixels[x, y] == dac[index] for x, y, index in active)]
    assert active and len(original) == 1, (camera, len(active), original)
    phase = terrain // 4
    for x, y, index in active:
        pixels[x, y] = palettes[phase][index]
    return plane.resize((640, 400), Image.Resampling.NEAREST), dict(ground=dict(native=original[0], candidate=phase))


def arrival41_shadow(install, misc, dac, plane, actor, camera):
    assert (actor["id"], actor["flags"], actor["cell"]) == (0, 0, [6, 25])
    return stationary_shadows(install, misc, dac, plane, 25, camera, [(*actor["cell"], 7)])


def stationary_shadows(install, misc, dac, plane, stage, camera, sprites):
    # sub_2D240 draws shadows before sprites. sub_2CDA0 @0x2cdcc samples each pass independently.
    icon = (install / "ICON.CEL").read_bytes()
    cel, tile_at = map_tiles(install, stage)
    shadows = [cel_frame(misc["MISC.VFS/SHADOW.CEL"], i) for i in range(3)]
    mixed = shadow_blender(dac)

    patches = []
    for x, y, frame in sprites:
        left, top = 4 + 24 * x - camera[0], 24 * y - camera[1] - 2
        actor_sprite = cel_frame(icon, frame)
        assert actor_sprite.size == (24, 24)
        columns = range(max(0, 4 - left), min(24, 316 - left))
        for sy in range(max(0, 4 - top), min(24, 196 - top)):
            for sx in columns:
                index = actor_sprite.getpixel((sx, sy))
                assert index < 0 or plane[(top + sy) * 320 + left + sx] == index
        terrain = [cel_frame(cel, tile_at(x, ty)) for ty in (y - 1, y)]
        offsets, variants = [], [bytearray() for _ in shadows]
        for sy in range(max(0, 2 - top), min(24, 194 - top)):
            ty = sy - 4  # The shadow is two pixels lower than the sprite and four above the tile.
            for sx in columns:
                if sy < 22 and actor_sprite.getpixel((sx, sy + 2)) >= 0:
                    continue
                sources = [shadow.getpixel((sx, sy)) for shadow in shadows]
                if len(set(sources)) == 1:
                    continue
                ground = terrain[int(ty >= 0)].getpixel((sx, ty % 24))
                assert ground >= 0
                indices = [mixed(source, ground) if source >= 0 else ground for source in sources]
                if len(set(indices)) > 1:
                    offsets.append((top + 2 + sy) * 320 + left + sx)
                    for pose, index in zip(variants, indices, strict=True):
                        pose.append(index)
        assert offsets and bytes(plane[offset] for offset in offsets) in variants
        patches.append((offsets, variants))
    return patches


def shadow_blender(dac, weight=6):
    palette = tuple(zip(dac[::3], dac[1::3], dac[2::3]))

    @cache
    def mixed(source, ground):
        # sub_5761B blends RGB components at the given weight before the RGB lookup.
        target = tuple(4 * ((weight * (src >> 2) + (16 - weight) * (dst >> 2)) // 16)
                       for src, dst in zip(palette[source], palette[ground]))
        return min(range(256), key=lambda i: sum((c - t) ** 2 for c, t in zip(palette[i], target)))

    return mixed


def still_field_poses(install, stage, camera, cursor, actors, plane, foreground=None, *,
                      clock_steps=False, ground_transform=None, loss_sprite_split=False):
    """Recompose stationary slots in a recorded field viewport."""
    assert stage in (2, 21, 26, 29) and len(actors) % 80 == 0
    data = (install / "MISC.VFS").read_bytes()
    misc = dict(archived_entries(data, "MISC.VFS", ".CEL"))
    dac = dict(archived_entries(data, "MISC.VFS", ".PAL"))["MISC.VFS/FDE.PAL"]
    mixed = shadow_blender(dac)
    acted_color = shadow_blender(dac, 8)
    cursor_art = cel_frame(misc["MISC.VFS/CUSOR.CEL"], 0)
    cels = [misc["MISC.VFS/SHADOW.CEL"], (install / "ICON.CEL").read_bytes()]
    cel, tile_at = map_tiles(install, stage)
    cels.append(cel)
    cx, cy = camera
    if stage == 29:
        descriptors = (install / "FIELD2.VFS").read_bytes()
        info = dict(archived_entries(descriptors, "FIELD2.VFS", ".DAT"))["FIELD2.VFS/DSC29.DAT"]
        count, *values = unpack("<17I", info)
        x, y, scale_x, scale_y, dx, dy, order, mode = values[8:]
        assert count == 2 and not (x or y or dx or dy) and order < 9 and mode == 0
        background, background_tile = map_tiles(install, stage, 1)
        bx, by = cx * scale_x // 8, cy * scale_y // 8
        cels.append(background)

    @cache
    def frame(kind, index):
        return cel_frame(cels[kind], index)

    def ground(x, y):
        tx, sx = divmod(x + cx - 4, 24)
        ty, sy = divmod(y + cy - 4, 24)
        if (tx, ty) == cursor:
            index = cursor_art.getpixel((sx, sy))
            if index >= 0:
                return index
        index = frame(2, tile_at(tx, ty)).getpixel((sx, sy))
        if index < 0 and stage == 29:
            tx, sx = divmod(x + bx - 4, 24)
            ty, sy = divmod(y + by - 4, 24)
            index = frame(3, background_tile(tx, ty)).getpixel((sx, sy))
        return index if ground_transform is None else ground_transform(x, y, index)

    # sub_2D240 renders all shadows, then all sprites, in slot order. sub_2CDA0
    # steps through 0,1,2,1 and can advance between the two passes.
    ticks = range(16) if clock_steps else range(3)
    phases = [((0, 1, 2, 1)[tick // 4] if clock_steps else tick) for tick in ticks]
    pixels = {}
    for kind in range(2):
        for offset in range(0, len(actors), 80):
            record = actors[offset:offset + 80]
            x, y, _, facing, step, flags, _, icon = record[:8]
            if flags & 1 or icon == 128:
                continue
            translucent = icon in (36, 37, 38, 39, 105, 106)
            if kind == 0 and (translucent or icon in (60, 61, 62, 142)):
                continue
            fixed = bool(flags & 128)
            locked = bool(record[0x26])
            unsupported = (step or translucent or any(record[0x22:0x26]) or record[0x27] or
                           (locked and not clock_steps) or (kind == 1 and fixed and not locked))
            start = 12 * icon + 3 * facing if kind else 0
            # sub_2CDA0 @0x2cf2c fixes frame zero and adds the clock parity to X for action lock.
            art = [(frame(kind, start + (1 if fixed else 0 if locked and clock_steps else phase)),
                    (tick & 1) if locked and clock_steps else 0) for tick, phase in zip(ticks, phases, strict=True)]
            left, top = 4 + 24 * x - cx, 24 * y - cy - 2 * kind
            for sy in range(max(0, 4 - top), min(24, 196 - top)):
                for sx in range(max(0, 4 - left), min(24 + (locked and clock_steps), 316 - left)):
                    indices = tuple(image.getpixel((sx - dx, sy)) if 0 <= sx - dx < 24 else -1
                                    for image, dx in art)
                    if kind and fixed and not unsupported:
                        # sub_57916 将已行动小像与色号 0 混合，行动限制仍可水平抖动一像素。
                        indices = tuple(acted_color(index, 0) if index >= 0 else index for index in indices)
                    if max(indices) >= 0 and (foreground is None or not foreground(left + sx, top + sy)):
                        pixels.setdefault((top + sy) * 320 + left + sx, []).append((kind, offset // 80, indices, unsupported))

    poses = ([(a, (a + delta) % 16) for a in ticks for delta in (0, 1)] if clock_steps else
             [(a, b) for a in ticks for b in ticks if abs(a - b) <= 1])
    if loss_sprite_split:
        assert stage == 2 and len(actors) == 54 * 80 and not clock_steps
        # MAP02 战败首帧的 sub_2CDA0 @0x2cda0 按单位重读时钟，一次步态推进可发生在小像绘制中。
        poses.extend((1, 1, 2, slot) for slot in range(1, 54))
    offsets, variants = [], [bytearray() for _ in poses]
    for offset, draws in pixels.items():
        if any(unsupported for _, _, _, unsupported in draws):
            continue
        base = ground(offset % 320, offset // 320)
        values = []
        for pose in poses:
            color = base
            for kind, slot, indices, _ in draws:
                phase = pose[2] if kind and len(pose) == 4 and slot >= pose[3] else pose[kind]
                index = indices[phase]
                if index >= 0:
                    color = index if kind else mixed(index, color) if color >= 0 else -1
            values.append(color)
        if min(values) >= 0 and len(set(values)) > 1:
            offsets.append(offset)
            for variant, value in zip(variants, values, strict=True):
                variant.append(value)
    native = bytes(plane[offset] for offset in offsets)
    assert offsets and native in variants, (stage, camera, len(offsets))
    return offsets, tuple(zip(poses, variants, strict=True)), poses[variants.index(native)]


def map21_last_reinforcement_page(install, plane, actors):
    # FDETXT22.TXT fragment 15 page 9 retains speaker 73 from the previous
    # page. sub_1FF60 leaves the cursor on the speaker and sub_203D0 draws
    # the saved message rectangle and FACE.CEL above the field.
    speaker = next(actors[i:i + 80] for i in range(0, len(actors), 80) if actors[i + 8] == 73)
    cursor = tuple(speaker[:2])
    assert cursor == (9, 8) and speaker[7] == 73 and not speaker[5] & 1
    face = cel_frame((install / "FACE.CEL").read_bytes(), speaker[7])

    def foreground(x, y):
        if 9 <= x < 311 and 120 <= y < 193 and (x, y) not in ((9, 120), (310, 120), (9, 192), (310, 192)):
            return True
        return 12 <= x < 12 + face.width and 90 <= y < 90 + face.height and face.getpixel((x - 12, y - 90)) >= 0

    offsets, poses, native = still_field_poses(install, 21, (144, 168), cursor, actors, plane, foreground)
    assert native == (1, 0)
    for (shadow, sprite), bits in poses:
        pixels = bytearray(plane)
        for offset, index in zip(offsets, bits, strict=True):
            pixels[offset] = index
        yield bytes(pixels), dict(shadow=shadow, sprite=sprite)


def loss_hud_poses(install, plane, actors):
    # sub_2DCF0 @0x2deaf reads its own clock for the icon over the HUD terrain
    # tile. The archived fixture has its left HUD at (5,140) in VGA coordinates.
    actor = next(actors[i:i + 80] for i in range(0, len(actors), 80)
                 if actors[i:i + 2] == bytes((5, 4)) and not actors[i + 5] & 1)
    icon = (install / "ICON.CEL").read_bytes()
    cel, tile_at = map_tiles(install, 2)
    tile = cel_frame(cel, tile_at(5, 4))
    art = [cel_frame(icon, 12 * actor[7] + i) for i in range(3)]
    offsets, variants = [], [bytearray() for _ in art]
    for y in range(24):
        for x in range(24):
            offset = (155 + y) * 320 + 14 + x
            ground = tile.getpixel((x, y))
            values = [frame.getpixel((x, y)) for frame in art]
            values = [value if value >= 0 else ground for value in values]
            # The HP text is composited after the icon. Retain its original pixels.
            if min(values) >= 0 and len(set(values)) > 1 and plane[offset] == values[1]:
                offsets.append(offset)
                for variant, value in zip(variants, values, strict=True):
                    variant.append(value)
    assert offsets
    return offsets, variants


def loss_frame_planes(install, background, plane, actors):
    assert len(actors) >= 54 * 80
    offsets, poses, native = still_field_poses(install, 2, (96, 72), (5, 4), actors[:54 * 80], background,
                                              loss_sprite_split=True)
    assert native == (1, 1)
    hud_offsets, hud_poses = loss_hud_poses(install, background, actors[:54 * 80])
    # Keep the archived GAMEOVER.SAF overlay over each restored map and HUD pose.
    for (shadow, sprite, *split), bits in poses:
        backdrop = bytearray(plane)
        for offset, index in zip(offsets, bits, strict=True):
            if plane[offset] == background[offset]:
                backdrop[offset] = index
        art = dict(shadow=shadow, sprite=sprite)
        if split:
            art.update(sprite_after=split[0], first_sprite_slot_after_step=split[1])
        for hud, icon in enumerate(hud_poses):
            pixels = bytearray(backdrop)
            for offset, index in zip(hud_offsets, icon, strict=True):
                assert plane[offset] == background[offset]
                pixels[offset] = index
            yield bytes(pixels), dict(art, hud=hud)


def phase_planes(plane, patches):
    """Keep the archived plane and generate phases only for art witnessed in it."""
    native = []
    for offsets, poses in patches:
        pixels = bytes(plane[offset] for offset in offsets)
        if pixels not in poses:
            return [(None, plane)]
        native.append(poses.index(pixels))
    if not native:
        return [(None, plane)]
    variants = []
    for phase in range(len(patches[0][1])):
        updated = bytearray(plane)
        for offsets, poses in patches:
            for offset, index in zip(offsets, poses[phase], strict=True):
                updated[offset] = index
        variants.append((phase, bytes(updated)))
    if len(set(native)) > 1:
        variants.append((None, plane))
    return variants


def dialogue_variants(plane, dac, arrow, tiles, backdrops=()):
    variants = []
    fields = [(tile_plane, dict(tile=phase)) for phase, tile_plane in phase_planes(plane, tiles)]
    for field, art in (*fields, *backdrops):
        for arrow_phase, variant in phase_planes(field, [arrow]):
            phases = dict(art, arrow=arrow_phase, indices_crc32=f"{crc32(variant):08x}")
            variants.append((indexed_frame(variant, dac), phases))
    return variants


def arrival39_sprite_variants(install, actor, camera, plane, dac):
    # sub_2CDA0 @0x2cda0 的第 12 槽小像在对白框上方仅露出 2 行。
    assert actor[:8] == bytes((10, 20, 12, 0, 0, 0, 0, 64)) and camera == (96, 360)
    left, top = 4 + 24 * actor[0] - camera[0], 24 * actor[1] - camera[1] - 2
    offsets = [y * 320 + x for y in range(top, 120) for x in range(left, left + 24)]
    terrain, tile_at = map_tiles(install, 24)
    column, sx = divmod(left + camera[0] - 4, 24)
    row, sy = divmod(top + camera[1] - 4, 24)
    assert sx == 0 and sy + 120 - top <= 24
    ground = cel_frame(terrain, tile_at(column, row))
    icons = (install / "ICON.CEL").read_bytes()
    poses = []
    for phase in range(3):
        sprite = cel_frame(icons, 12 * actor[7] + 3 * actor[3] + phase)
        patch = bytearray()
        for y in range(120 - top):
            for x in range(24):
                color = sprite.getpixel((x, y))
                patch.append(ground.getpixel((x, sy + y)) if color < 0 else color)
        poses.append(bytes(patch))
    assert bytes(plane[offset] for offset in offsets) in poses
    return [(indexed_frame(pixels, dac), {"arrow": None, "sprite": phase, "indices_crc32": f"{crc32(pixels):08x}"})
            for phase, pixels in phase_planes(plane, [(offsets, poses)])]


def arrival35_move_variants(install, fixture, plane, dac, weights):
    # sub_2C330 @0x2c61d 先给可达格混色，再画光标、影子和单位。
    assert fixture[0x30c3:0x30ca] == bytes((1, 43, 22, 14, 2, 20, 6))
    archive = (install / "MISC.VFS").read_bytes()
    misc = dict(archived_entries(archive, "MISC.VFS", ".CEL"))
    palette = dict(archived_entries(archive, "MISC.VFS", ".PAL"))["MISC.VFS/FDE.PAL"]
    cursor = cel_frame(misc["MISC.VFS/CUSOR.CEL"], 0)
    shadow = cel_frame(misc["MISC.VFS/SHADOW.CEL"], 1)
    shadow_mix = shadow_blender(palette)
    icons = (install / "ICON.CEL").read_bytes()
    terrain, tile_at = map_tiles(install, 22)
    bases = [cel_frame(terrain, tile_at(x, 6)) for x in (19, 20)]
    actors = []
    for slot, cell, facing, icon in ((8, (20, 6), 2, 31), (37, (19, 7), 0, 107)):
        at = 0x12a3 + 80 * slot
        actor = fixture[at:at + 80]
        assert actor[:2] == bytes(cell) and actor[3:6] == bytes((facing, 0, 0)) and actor[7] == icon
        assert not any(actor[0x22:0x28])
        left, top = 4 + 24 * (cell[0] - 14), 24 * (cell[1] - 2)
        actors.append((left, top, cel_frame(icons, 12 * icon + 3 * facing + 1)))
    variants = {}
    for weight in sorted(set(weights)):
        mix = shadow_blender(palette, weight)
        pixels = bytearray(plane)
        for y in range(100, 124):
            for x in range(124, 172):
                tile, dx = divmod(x - 124, 24)
                dy = y - 100
                color = mix(bases[tile].getpixel((dx, dy)), 255)
                if tile == 0 and (pointer := cursor.getpixel((dx, dy))) >= 0:
                    color = pointer
                for left, top, _ in actors:
                    if left <= x < left + 24 and top <= y < top + 24:
                        if (shade := shadow.getpixel((x - left, y - top))) >= 0:
                            color = shadow_mix(shade, color)
                for left, top, sprite in actors:
                    if left <= x < left + 24 and top - 2 <= y < top + 22:
                        if (opaque := sprite.getpixel((x - left, y - top + 2))) >= 0:
                            color = opaque
                pixels[320 * y + x] = color
        variants[weight] = indexed_frame(pixels, dac)
        if weight == 9:
            assert pixels == plane
    return variants


def dialogue_rgb_variants(image, dac, arrow):
    # The MAP02 arrival archive has WGC images only. The arrow and its panel
    # use fixed DAC entries, independent of the rotating terrain colors.
    offsets, poses = arrow
    assert max(max(pose) for pose in poses) < 240
    expanded = tuple((value << 2) | (value >> 4) for value in dac)
    colors = tuple(zip(expanded[::3], expanded[1::3], expanded[2::3]))
    patches = [tuple(colors[index] for index in pose) for pose in poses]
    base = image.resize((320, 200), Image.Resampling.NEAREST)
    points = [(offset % 320, offset // 320) for offset in offsets]
    assert tuple(base.getpixel(point) for point in points) in patches
    variants = []
    for phase, patch in enumerate(patches):
        variant = base.copy()
        for point, color in zip(points, patch, strict=True):
            variant.putpixel(point, color)
        variants.append((variant.resize((640, 400), Image.Resampling.NEAREST), dict(arrow=phase)))
    return variants


def match_phase_images(paths, variants):
    images = {image.tobytes(): (image, phases) for image, phases in variants}
    if not images:
        return None
    for path in paths:
        with Image.open(path) as shot:
            assert shot.size == (640, 400)
            matched = images.get(shot.convert("RGB").tobytes())
        if matched:
            return path, *matched
    return None


def observed_dialogue(paths, variants, page_log, camera=None):
    observed = {(int(used) // 3 & 3, indices, (int(x), int(y)))
                for used, x, y, indices in DIALOGUE_COPY.findall(page_log)}
    active = [(image, phases) for image, phases in variants
              if any(phases["indices_crc32"] == crc and (phases["arrow"] is None or phases["arrow"] == arrow)
                     and (origin == camera or all(phases.get(key) is None for key in ("tile", "shadow", "sprite")))
                     for arrow, crc, origin in observed)]
    return match_phase_images(paths, active)


def confirmation_buttons(misc):
    buttons = []
    for i in range(4, 8):
        frame = cel_frame(misc["MISC.VFS/SHADOW.CEL"], i)
        assert frame.size == (24, 24) and frame.getextrema()[0] >= 0
        buttons.append(bytes(frame.getdata()))
    return buttons


def confirmation_rgb_poses(original, dac, buttons):
    # MAP16 的原版取证只保留 WGC。按 sub_17990 的位置绘制完整按钮，并核对原图中可见的那一帧。
    palette = bytes((value << 2) | (value >> 4) for value in dac)
    variants = []
    for phase, indices in enumerate(buttons):
        assert max(indices) < 240
        tile = Image.frombytes("P", (24, 24), indices)
        tile.putpalette(palette)
        candidate = original.copy()
        candidate.paste(tile.convert("RGB").resize((48, 48), Image.Resampling.NEAREST), (458, 206))
        variants.append((candidate, {"button": phase}))
    assert any(image.tobytes() == original.tobytes() for image, _ in variants)
    return variants


def confirmation_indices(raw, original, buttons, tiles=()):
    dac, pixels = original_vga_plane(raw, original)
    # sub_17990 @0x17afa uses an opaque 24x24 SHADOW.CEL frame at (229,103) in the VGA view.
    start = 103 * 320 + 229
    offsets = range(start, start + 24 * 320, 320)
    assert b"".join(pixels[offset:offset + 24] for offset in offsets) in buttons
    variants = {}
    for tile_phase, plane in phase_planes(pixels, tiles):
        for pose, bitmap in enumerate(buttons):
            variant = bytearray(plane)
            for row, offset in enumerate(offsets):
                variant[offset:offset + 24] = bitmap[row * 24:(row + 1) * 24]
            registered, art = variants.setdefault(crc32(variant),
                                                  (bytes(variant), dict(button_phases=[], tile=tile_phase)))
            assert registered == variant
            if pose not in art["button_phases"]:
                art["button_phases"].append(pose)
    return dac, variants


def observed_field(dac, variants, executable, stage, output, paths, kind, camera=None, *, palette_steps=(), exact_dac=False):
    choice_clocks = {}
    if kind == "confirmation":
        choice_clocks = {int(copy): int(clock) for copy, clock in re.findall(
            r"^FDPS march confirmation copy palette=\d+ .* copy_us=(\d+) choice_clock=(\d+)$", output, re.MULTILINE)}
        assert choice_clocks
    expected = {}
    palettes = {}
    for label, terrain, x, y, indices, dac_crc, copy in FIELD_COPY.findall(output):
        if label != kind or (camera is not None and (int(x), int(y)) != camera):
            continue
        if palette_steps and int(terrain) not in palette_steps:
            continue
        crc = int(indices, 16)
        if crc not in variants:
            continue
        plane, art = variants[crc]
        if choice_clocks:
            pose = (choice_clocks[int(copy) // 1000] // 3) & 3
            if pose not in art["button_phases"]:
                continue
            art = dict(art, button=pose)
        phase = int(terrain) // 4
        if phase not in palettes:
            colors, phases = terrain_palette(executable, dac, stage, 4 * phase)
            expanded = bytes((value << 2) | (value >> 4) for value in colors)
            palettes[phase] = colors, phases, f"{crc32(expanded):08x}"
        colors, phases, reference_dac = palettes[phase]
        if exact_dac and dac_crc != reference_dac:
            continue
        if (crc, phase) not in expected:
            # The full WGC match verifies every visible DAC slot. A prior menu can leave other slots set.
            expected[crc, phase] = (indexed_frame(plane, colors),
                                    dict(art, **phases, indices_crc32=indices, candidate_dac_crc32=dac_crc,
                                         reference_dac_crc32=reference_dac))
    return match_phase_images(paths, expected.values())
