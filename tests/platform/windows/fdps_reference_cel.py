"""Decode original index art independently for same-phase frame checks."""

from struct import unpack_from

from PIL import Image


def cel_frame(data, index):
    directory, width, height, count, mode = unpack_from("<5H", data, 5)
    assert data[:5] == b"CEL\x01\0" and mode == 2 and 0 <= index < count
    offset, end = unpack_from("<2I", data, directory + 4 * index)
    return rle_frame(data, offset, end, width, height)


def rle_frame(data, offset, end, width, height):
    frame = Image.new("I", (width, height), -1)
    for y in range(height):
        x = 0
        while x < width:
            code = data[offset]
            offset += 1
            run, operation = (code & 63) + 1, code >> 6
            step = 2 if operation == 1 else 1
            limit = x + step * run
            assert limit <= width
            if operation == 2:
                for i in range(run):
                    frame.putpixel((x + i, y), data[offset + i])
                offset += run
            elif operation <= 1:
                for position in range(x + step - 1, limit, step):
                    frame.putpixel((position, y), data[offset])
                offset += 1
            x = limit
    assert offset == end
    return frame


def blit_frame(target, frame, left, top):
    for y in range(max(0, -top), min(frame.height, target.height - top)):
        for x in range(max(0, -left), min(frame.width, target.width - left)):
            index = frame.getpixel((x, y))
            if index >= 0:
                target.putpixel((left + x, top + y), index)


def icon_panel_frames(background, icons, icon, *, number=None, hp=None, color=0):
    for phase in range(3):
        panel = background.copy()
        blit_frame(panel, cel_frame(icons, 12 * icon + phase), 0, 0)
        if hp is not None:
            for column, digit in enumerate(f"{hp:04d}"):
                blit_frame(panel, cel_frame(number, 13 * color + int(digit)), 6 * column, 15)
        yield panel
