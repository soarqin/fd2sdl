"""Compare original VGA index planes at an observed terrain palette phase."""

from PIL import Image


def indexed_frame(pixels, dac):
    frame = Image.frombytes("P", (320, 200), pixels)
    frame.putpalette(bytes((value << 2) | (value >> 4) for value in dac))
    return frame.convert("RGB").resize((640, 400), Image.Resampling.NEAREST)


def original_dac_run(executable, channels, phase, count):
    # The fingerprinted FDPS.EXE object 1 maps these VAs to file offsets by subtracting 0xe00.
    return bytes(executable[va - 0xe00 + i] for i in range(phase, phase + count) for va in channels)


def command_highlight(executable, dac, highlight):
    # sub_15BE0 @0x15c5f writes the selected command colors at palette slots 8–15.
    assert highlight is not None and 0 <= highlight < 16
    menu = (0x14740, 0x14758, 0x14770)
    original = next(phase for phase in range(16) if original_dac_run(executable, menu, phase, 8) == dac[24:48])
    dac[24:48] = original_dac_run(executable, menu, highlight, 8)
    return {"native": original, "candidate": highlight}


def terrain_palette(executable, original_dac, stage, terrain, highlight=None):
    dac = bytearray(original_dac)
    if stage in (3, 7, 17, 25):  # sub_2EAB0 leaves these maps' DAC unchanged.
        assert terrain == 0 and highlight is None
        return dac, {}
    # sub_2EAB0 reads the three channel tables and changes the DAC rotation once per four steps.
    stage = {26: 0, 27: 28}.get(stage, stage)
    ground, first, count = {
        0: ((0x2b2a0, 0x2b2a9, 0x2b2b2), 240, 5),
        2: ((0x2b2bb, 0x2b2d8, 0x2b2f5), 240, 15),
        21: ((0x2b39d, 0x2b3aa, 0x2b3b7), 248, 7),
        22: ((0x2b3c4, 0x2b3e1, 0x2b3fe), 240, 15),
        23: ((0x2b41b, 0x2b430, 0x2b445), 240, 11),
        28: ((0x2b45a, 0x2b46d, 0x2b480), 245, 10),
        29: ((0x2b493, 0x2b4b0, 0x2b4cd), 240, 15),
    }[stage]
    assert 0 <= terrain < 4 * count
    slots = slice(first * 3, (first + count) * 3)
    original_ground = next(phase for phase in range(count)
                           if original_dac_run(executable, ground, phase, count) == dac[slots])
    dac[slots] = original_dac_run(executable, ground, terrain // 4, count)
    phases = {"ground": {"native": original_ground, "candidate": terrain // 4}}
    if highlight is not None:
        assert stage == 22
        phases["highlight"] = command_highlight(executable, dac, highlight)
    return dac, phases


def original_vga_plane(raw, original):
    assert len(raw) == 768 + 320 * 200 and max(raw[:768]) <= 63
    dac, pixels = raw[:768], raw[768:]
    assert indexed_frame(pixels, dac).tobytes() == original.tobytes()
    return dac, pixels


def terrain_palette_frame(executable, raw, original, stage, terrain, highlight=None):
    dac, pixels = original_vga_plane(raw, original)
    if terrain is None:
        updated = bytearray(dac)
        phases = {"highlight": command_highlight(executable, updated, highlight)}
        return indexed_frame(pixels, updated), phases
    updated, phases = terrain_palette(executable, dac, stage, terrain, highlight)
    return indexed_frame(pixels, updated), phases
