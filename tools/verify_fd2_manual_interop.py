"""复核两条从对端接力的四槽读档链。保留原始整帧差异，另核城镇动画相位。"""
import argparse
from functools import lru_cache
import hashlib
import json
from pathlib import Path

from PIL import Image, ImageChops

from fd2_manual_interop import project, route, seed, transfer
from fd2_opening_evidence import ORIGINAL, check_window_steps, logical_frame, read_capture, sha
from fd2_save_checks import decode_save
from fd2_transition_oracle import notice_resources, resources, town_images


@lru_cache(maxsize=3)
def town_assets(stage):
    return resources(ORIGINAL, stage)


def town_frame(state, phase, entry=4):
    if phase not in (0, 1, 2):
        raise ValueError("invalid marker frame")
    assets = dict(town_assets(state["stage"]), background=town_assets(entry)["background"])
    page = town_images(ORIGINAL, assets, state, 0)[phase]
    expected = Image.new("RGB", (320, 200))
    expected.paste(page.convert("RGB").point(lambda n: n | (n >> 6)), (4, 4))
    return expected


def blink_frames(left, right, notice):
    """保留整张左图，只在确认两端的完整头像后用对应帧重建右图。"""
    x, y = notice["portrait_position"]
    phases = []
    for picture in (left, right):
        area = picture.crop((x, y, x+80, y+80))
        matches = []
        for i, portrait in enumerate(notice["portraits"]):
            expected = portrait.convert("RGB").point(lambda n: n | (n >> 6))
            if ImageChops.difference(area, expected).getbbox() is None:
                matches.append((i*3, expected))
        if len(matches) != 1:
            return None
        phase, expected = matches[0]
        phases.append(phase)
    rebuilt = left.copy()
    rebuilt.paste(expected, (x, y))
    if phases[0] != phases[1] and ImageChops.difference(rebuilt, right).getbbox() is None:
        return phases
    return None


def verify_session(directory, kind, index, previous, args):
    data, identity = seed(args.pairs, kind) if previous is None else transfer(previous, kind, index)
    record, keys, exe = read_capture(directory, kind, args.game)
    if (record["kind"] != kind or record["slot"] != index or not record["collected"] or
            not record["verified"] or not record["original_unchanged"] or record["source"] != identity or
            record["exe_sha256"] != exe or exe != sha(args.game if kind == "sdl" else args.dosbox) or
            record["driver_sha256"] != sha(args.driver) or (directory/"input.SAV").read_bytes() != data or
            record["pre_start_save"] != sha(directory/"input.SAV")):
        raise ValueError("wrong candidate, inputs, or reference")
    points = check_window_steps(record, keys, [(name, key) for name, key, *_ in route(index)])
    title, middle, hotel, end = project(decode_save(directory/"input.SAV"), index)
    saves = {name: sha(directory/name) for name in ("title.SAV", "hotel.SAV")}
    if (record["saves"] != saves or record["measured_save_sha256"] != saves["hotel.SAV"] or
            decode_save(directory/"title.SAV") != middle or decode_save(directory/"hotel.SAV") != end):
        raise ValueError("changed manual save")
    if kind == "sdl":
        lines = (directory/"game.log").read_text(encoding="utf-8").splitlines()
        if [line for line in lines if line.startswith(("prepare load:", "prepare save:"))] != [
                f"prepare load: slot={index} stage=4 roster={title['count']} title=1",
                f"prepare save: slot={(index+1)%4} stage=4 roster={title['count']}",
                f"prepare load: slot={(index+2)%4} stage={hotel['stage']} roster={hotel['count']} title=0",
                f"prepare save: slot={index} stage={hotel['stage']} roster={hotel['count']}"]:
            raise ValueError("unexpected application load or save order")
    frames, phases = {}, {}
    for point in points:
        name = point["name"]
        raw = directory/(name+".bmp")
        frame, size = logical_frame(raw)
        if (sha(raw) != point["raw_sha256"] or size != point["raw_size"] or
                hashlib.sha256(frame.tobytes()).hexdigest() != point["rgb_sha256"]):
            raise ValueError("changed window evidence")
        if name in ("town-before", "town-after"):
            phases[name] = point["marker_phase"]
            expected = town_frame(title if name == "town-before" else hotel, phases[name])
            if ImageChops.difference(frame, expected).getbbox():
                raise ValueError(f"unexpected town frame {directory} {name}")
        frames[name] = frame
    return dict(report=sha(directory/"report.json"), source=identity, program=exe, saves=saves,
                first_save=record["pre_start_save"], phases=phases, input_count=len(keys)), frames


def verify(args):
    cases = []
    recorded = args.recorded_sdl or args.sdl
    for index in range(4):
        if index and (recorded[index-1]/"hotel.SAV").read_bytes() != (args.sdl[index-1]/"hotel.SAV").read_bytes():
            raise ValueError("the archived DOSBox-X input cannot be reused with a different save")
        original, left = verify_session(args.original[index], "original", index,
                                        recorded[index-1] if index else None, args)
        sdl, right = verify_session(args.sdl[index], "sdl", index,
                                    args.original[index-1] if index else None, args)
        if (left.keys() != right.keys() or original["first_save"] != sdl["first_save"] or
                original["saves"] != sdl["saves"]):
            raise ValueError("mismatched cases or saves")
        diff, explained = {}, set()
        for name, frame in left.items():
            delta = ImageChops.difference(frame, right[name])
            if delta.getbbox():
                diff[name] = dict(pixels=sum(pixel != (0, 0, 0) for pixel in delta.getdata()), box=delta.getbbox())
                if name in ("town-before", "town-after"):
                    explained.add(name)
                elif name.startswith("hotel-picker-"):
                    notice = notice_resources(ORIGINAL, town_assets(4), 478)
                    phases = blink_frames(frame, right[name], notice)
                    if phases:
                        diff[name]["portrait_frames"] = phases
                        explained.add(name)
        cases.append(dict(title_slot=index, hotel_slot=(index+2)%4, original=original, sdl=sdl,
                          pairs=len(left), differences=diff,
                          unexplained=sorted(diff.keys()-explained)))
    return dict(cases=cases, paired=sum(c["pairs"] for c in cases),
                different=sum(len(c["differences"]) for c in cases),
                unexplained=sum(len(c["unexplained"]) for c in cases))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for option in ("game", "dosbox", "driver"):
        parser.add_argument("--"+option, type=Path, required=True)
    parser.add_argument("--pairs", nargs=3, type=Path, required=True)
    parser.add_argument("--original", nargs=4, type=Path, required=True)
    parser.add_argument("--sdl", nargs=4, type=Path, required=True)
    parser.add_argument("--recorded-sdl", nargs=3, type=Path,
                        help="复用原版录像时给出当时为后续三轮提供输入的旧 SDL 目录")
    evidence = verify(parser.parse_args())
    print(json.dumps(evidence, indent=2))
    return 1 if evidence["unexplained"] else 0


if __name__ == "__main__":
    raise SystemExit(main())
