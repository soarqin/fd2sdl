"""用未跳过片头的连续 WGC 定位滚动长图、闪电调色板和插入段附近的耗时。"""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import sys

from PIL import Image

from fd2_opening_evidence import ORIGINAL, logical_frame
from run_original_comparison import archive_entry, decode_image


INSERTS = (450, 330, 210, 110, 25, 10)
FLASHES = (520, 430, 410, 340, 310, 300, 240, 180, 150, 130, 110, 87, 64, 22)


def templates(data):
    # boot_intro_title_menu @0x1f894，五张 320×147 组成 735 行的索引长图。
    strip = Image.new("P", (320, 735))
    for i in range(5):
        tile = decode_image(archive_entry(data, 69+i))
        if tile.size != (320, 147):
            raise ValueError("unexpected scroll strip")
        strip.paste(tile, (0, i*147))
    lookup = {}
    for palette in (101, 102):
        colors = archive_entry(data, palette)[:768]
        if len(colors) != 768 or max(colors) > 63:
            raise ValueError("unexpected scroll palette")
        strip.putpalette([(v << 2) | (v >> 4) for v in colors])
        rgb = strip.convert("RGB")
        for y in range(536):
            digest = sha256(rgb.crop((0, y, 320, y+200)).tobytes()).digest()
            if digest in lookup:
                raise ValueError("ambiguous full-frame match")
            lookup[digest] = (y, palette)
    return lookup


def collect(folder, kind, exe, lookup):
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tests/platform/windows"))
    from fd2_defeat_window import verify

    receipt, _ = verify(folder, kind, exe)
    body = (folder / "report.json").read_bytes()
    if sha256(body).hexdigest() != receipt["report_sha256"]:
        raise AssertionError("changed defeat recording")
    report = json.loads(body)
    points = {p["name"]: p["series_frame"] for p in report["checkpoints"]}
    frames = report["continuous_wgc"]["frames"]
    start = points["game-over"]["wgc_timestamp_100ns"]
    samples, partial, unmatched = [], [], 0
    for row in frames[points["logo"]["index"]:points["return-title"]["index"]]:
        try:
            frame, _ = logical_frame(Path(row["path"]))
        except AssertionError as error:
            if "non-uniform integer scaling" not in str(error):
                raise
            partial.append(row["index"])
            continue
        known = lookup.get(sha256(frame.tobytes()).digest())
        if known is None:
            unmatched += 1   # 同一段还有 ANI、淡入淡出和静态插图。
            continue
        y, palette = known
        samples.append(dict(y=y, palette=palette, index=row["index"],
                            elapsed_100ns=row["wgc_timestamp_100ns"]-start))
    return dict(receipt=receipt, samples=samples, nonuniform=partial, unmatched=unmatched)


def positions(samples):
    result = {}
    last_y, last_time = 536, 0
    for item in samples:
        y, stamp = item["y"], item["elapsed_100ns"]
        if not 0 <= y <= min(535, last_y) or stamp <= last_time:
            raise AssertionError("out-of-order scroll sample")
        result.setdefault(y, []).append(item)
        last_y, last_time = y, stamp
    return result


def compare(left, right):
    a, b = positions(left), positions(right)
    common = a.keys() & b.keys()
    if not common:
        raise AssertionError("no paired scroll position")
    windows = []
    for y in INSERTS:
        # 用相同的两个相邻位置包住切入和恢复。缺帧时不推算原始时长。
        if y+1 not in common or y-1 not in common:
            windows.append(dict(y=y, measured=False))
            continue

        def duration(rows):
            return (rows[y-1][0]["elapsed_100ns"] - rows[y+1][-1]["elapsed_100ns"])/10000

        windows.append(dict(y=y, measured=True, original_ms=duration(a), sdl_ms=duration(b),
                            delta_ms=round(duration(a)-duration(b), 4)))
    mismatches = [y for y in sorted(common, reverse=True) if
                  {x["palette"] for x in a[y]} != {x["palette"] for x in b[y]}]
    summary = dict(common=len(common), different_palettes=mismatches, windows=windows)
    for kind, rows in (("original", a), ("sdl", b)):
        flashes = {y for y, samples in rows.items() if any(x["palette"] == 102 for x in samples)}
        summary[kind] = dict(positions=len(rows), missing=sorted(set(range(536))-rows.keys()),
                             flash_positions={y: sorted(flashes & set(range(y-10, y+1))) for y in FLASHES})
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("reference", "candidate", "game"):
        parser.add_argument("--"+name, type=Path, required=True)
    args = parser.parse_args()
    lookup = templates((ORIGINAL / "FDOTHER.DAT").read_bytes())
    original = collect(args.reference, "original", None, lookup)
    sdl = collect(args.candidate, "sdl", args.game, lookup)
    print(json.dumps(dict(scope="diagnostic only, sampled frames cannot establish complete timing or SFX",
                          summary=compare(original["samples"], sdl["samples"]),
                          original=original, sdl=sdl), indent=2))


if __name__ == "__main__":
    main()
