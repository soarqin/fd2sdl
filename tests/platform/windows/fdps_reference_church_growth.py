"""用原版手工槽、连续 WGC 和最终存档核对教堂转职的自动翻页。"""
from hashlib import sha256
from struct import unpack_from

from PIL import Image

from fd2_save_checks import decode_save
from fdps.index_inputs import iter_resources
from fdps_reference_cel import cel_frame
from fdps_record_dialogue_pages import fragment_pages, keep_frame
from fdps_record_chapter_disc import glyph_pixels
from fdps_reference_church_services import META, NO_RANKS, SLOT, STRIDE


ROUTE = [
    *NO_RANKS[:3],
    ("candidates", "ENTER", "FDPS church promotion candidates=1", "roster", None),
    ("promotion-quote", "ENTER", "FDPS church promotion quote member=0", "prompt", None),
    ("growth-return", "ENTER", "FDPS shop commands restored selection=1", "commands", None),
    NO_RANKS[-1],
    ("tavern-return", "LEFT", "FDPS village selection=1", "tavern", "BEEP"),
    ("tavern-greeting", "ENTER", "FDPS tavern BARSHOP.CEL selection=0", "greeting", None),
    ("save-command", "RIGHT", "FDPS shop command selection=1", "greeting", "BEEP"),
    ("save-slots", "ENTER", "FDPS interlude SAVE.CEL stage=1 selection=0", "save", None),
    ("slot-1-written", "ENTER", "FDPS interlude saved stage=1 slot=1", "save", "SURE"),
    ("return-from-save", "ESC", "FDPS shop commands restored selection=1", "returning", None),
]

DECLINE = [
    *ROUTE[:4],
    ("leave-list", "ESC", "FDPS shop commands restored selection=1", "commands", None),
    ("reopen-list", "ENTER", "FDPS church promotion candidates=1", "roster", None),
    ROUTE[4],
    ("choose-refusal", "RIGHT", "FDPS church promotion answer=no", "refusal", None),
    ("rank-declined", "ENTER", "FDPS church promotion candidates=1", "roster", None),
    ("close-list", "ESC", "FDPS shop commands restored selection=1", "commands", None),
    *ROUTE[6:],
]


def check_decline(fixture, written):
    before, after = decode_save(fixture), decode_save(written)
    expected = bytearray(before[:-4])
    start, size = SLOT + 2 * STRIDE, META + 10
    expected[SLOT:SLOT+size] = before[start:start+size]
    stamp = SLOT + META - 16
    expected[stamp:stamp+16] = after[stamp:stamp+16]
    assert after[:-4] == expected and after[SLOT+33] == 20
    return {"level":after[SLOT+33], "icon":after[SLOT+7], "funds":unpack_from("<I",after,SLOT+META+2)[0]}


def promotion_values(install, rank_slot):
    tables = dict(iter_resources(install / "MISC.VFS", ".DAT"))
    icon, job, move = tables["MISC.VFS/RANKUP.DAT"][3*rank_slot:3*rank_slot+3]
    growth = tables["MISC.VFS/FRILEVUP.DAT"][11*icon:11*icon+11]
    return icon, job, [move, *growth[1:10:2]]


def check_saved_growth(fixture, written, install, rank_slot):
    before, after = decode_save(fixture), decode_save(written)
    start = SLOT + 2 * STRIDE
    icon, job, gains = promotion_values(install, rank_slot)
    assert before[start+7] == before[start+8] == 0 and before[start+33] == 20
    assert (after[SLOT+7], after[SLOT+32], after[SLOT+33]) == (icon, job, 1)
    def delta(offset):
        return unpack_from("<h", after, SLOT+offset)[0] - unpack_from("<h", before, start+offset)[0]
    assert [after[SLOT+59]-before[start+59], *(delta(k) for k in (55,57,62,66,70))] == gains
    assert (delta(64), delta(68)) == tuple(gains[-2:])
    bag = bytearray(before[start+10:start+26])
    if rank_slot in (2,3):
        # sub_25CC0 向前挪动后续物品，只把第八格的标志置空，保留它的编号字节。
        offset = 2 * bag[1::2].index(225 if rank_slot == 2 else 219)
        bag[offset:14] = bag[offset+2:16]
        bag[14] = 128
    assert after[SLOT+10:SLOT+26] == bag
    assert after[SLOT+META:SLOT+META+10] == before[start+META:start+META+10]
    assert before[:SLOT] == after[:SLOT] and before[SLOT+META+10:-4] == after[SLOT+META+10:-4]
    return {"icon":icon, "class":job, "level":1, "gains":gains}


def growth_capture(folder, capture, install, rank_slot, *, evidence=None, original=None):
    from fdps_window_support import reference_entries
    from original_resources import verify
    assert capture["summary"]["backend"] == "WGC-HWND-session"
    field = install / "FIELD.VFS"
    font = dict(iter_resources(field, ".FON"))["FIELD.VFS/FDETXT.FON"]
    table = dict(iter_resources(field, ".TXT"))["FIELD.VFS/FDETXT00.TXT"]
    dac = dict(iter_resources(install / "MISC.VFS", ".PAL"))["MISC.VFS/FDE.PAL"]
    ink = tuple(v << 2 | v >> 4 for v in dac[624:627])
    command = dict(iter_resources(install / "MISC.VFS", ".CEL"))["MISC.VFS/COMMAND.CEL"]
    poses = {}
    for index in range(72, 76):
        sprite = cel_frame(command, index)
        poses[index] = [((280+x,166+y), tuple(v << 2 | v >> 4 for v in dac[3*color:3*color+3]))
                        for y in range(sprite.height) for x in range(sprite.width)
                        if (color := sprite.getpixel((x,y))) >= 0]
    _, job, gains = promotion_values(install, rank_slot)
    subs = {0xfffc: next(fragment_pages(table, 1)), 0xfffb: next(fragment_pages(table, job+161))}
    points = {}
    for name, fragments in (("growth-1",(534,535)), ("growth-2",(536,537,538)),
                            ("growth-3",(539,540)), ("nobody-ready",(532,))):
        pixels = []
        for line, fragment in enumerate(fragments):
            if fragment > 534:
                subs[0xfffa] = [int(d) for d in str(gains[fragment-535])]
            words = [glyph for word in next(fragment_pages(table,fragment)) for glyph in subs.get(word,(word,))]
            pixels.extend(glyph_pixels(font, words, 131+19*line, x=20))
        points[name] = pixels
    results = {}
    active, previous = None, None
    if original:
        verify(reference_entries(evidence, [evidence / path for page in original.values() for path in page["frames"].values()]))
    for row in capture["frames"]:
        stamp = row["wgc_timestamp_100ns"]
        with Image.open(folder / row["file"]) as shot:
            assert shot.size == (640,400)
            full = shot.convert("RGB")
        screen = full.resize((320,200), Image.Resampling.NEAREST)
        name = next((label for label, pixels in points.items() if all(screen.getpixel(xy) == ink for xy in pixels)), None)
        if name != active:
            if active:
                results[active]["leave"] = [previous,stamp]
            if name:
                assert previous is not None and name not in results, (name,row)
                results[name] = {"enter":[previous,stamp], "frames":{}}
            active = name
        if name:
            frames = results[name]["frames"]
            if original:
                digest = sha256(full.tobytes()).hexdigest()
                if digest in original[name]["frames"]:
                    frames.setdefault(digest,row["file"])
            else:
                keep_frame(frames, folder, row, full, evidence, name)
        previous = stamp
    assert list(results) == list(points), list(results)
    previous_name = last_leave = None
    for name, result in results.items():
        cursor_frames = {}
        for path in result["frames"].values():
            with Image.open((folder if original else evidence) / path) as shot:
                screen = shot.convert("RGB").resize((320,200), Image.Resampling.NEAREST)
            matching = [index for index, pixels in poses.items()
                        if all(screen.getpixel(xy) == color for xy,color in pixels)]
            if matching:
                # 73 的不透明像素全包含在 75 中，取与实窗匹配的最完整图案。
                cursor_frames[max(matching, key=lambda index: len(poses[index]))] = path
        assert cursor_frames.keys() == poses.keys(), (name, "missing COMMAND.CEL frames", sorted(cursor_frames))
        result["wait_frames"] = cursor_frames
        a,b = result["enter"]
        c,d = result["leave"]
        result["hold_ms"] = [(c-b)/10000,(d-a)/10000]
        if last_leave:
            result["transition_ms"] = [(a-last_leave[1])/10000,(b-last_leave[0])/10000]
        if original:
            # 两端实际绘制、刷新和 WGC 采样落在相邻游戏刻；比较确定可见与可能可见的区间。
            bounds = [(result["hold_ms"],original[name]["hold_ms"])]
            if last_leave:
                last = original[previous_name]["leave"]
                first = original[name]["enter"]
                bounds.append((result["transition_ms"], [(first[0]-last[1])/10000,(first[1]-last[0])/10000]))
            for (lo,hi),(ref_lo,ref_hi) in bounds:
                assert hi-lo < 250 and ref_hi-ref_lo < 250, (name, "WGC sampling gap", lo, hi, ref_lo, ref_hi)
                assert lo <= ref_hi+40 and ref_lo <= hi+40, (name, lo, hi, ref_lo, ref_hi)
        previous_name, last_leave = name, result["leave"]
    return results
