"""从实窗录音核对 FD2 核心三场的重复音效、已配对整帧及最终存档。"""

import argparse
import json
import math
from pathlib import Path

import numpy as np
from scipy import signal

import original_reference
from fd2_battle_animation_sfx import declare
from fd2_core_sfx_gate import (IDENTITY_MARGIN, MIN_SCORE, PREFIX_FRAMES, SOURCE_RATE,
                               _prepared)
from fd2_opening_evidence import ORIGINAL, logical_frame, sha
from fd2_save_checks import decode_save
from fd2_sfx_oracle import _match, read_recording


def load(path):
    return json.loads(path.read_text(encoding="utf-8-sig"))


def occurrences(values, template):
    """按完整模板的起点拆分搜索范围。相邻峰至少隔半个模板，与 _match 相同。"""
    size = len(template)
    distance = max(1, size // 2)
    ranges = [(0, len(values) - size + 1)]
    while ranges:
        start, stop = ranges.pop()
        if start >= stop:
            continue
        best = _match(values[start:stop + size - 1], template)
        if best["score"] < MIN_SCORE:
            continue
        peak = start + best["offset_frames"]
        yield peak, best["score"]
        ranges.extend(((start, peak - distance + 1), (peak + distance, stop)))


def cue_sequence(values, templates, expected, rate):
    """对所有预期声音的强峰检查同一位置的反候选。歧义峰和多余峰均保留。"""
    matches = []
    for key in sorted(set(expected)):
        template = templates[key]
        for start, score in occurrences(values, template):
            clip = values[start:start + len(template)]
            other = max((_match(clip, alt)["score"] for k, alt in templates.items() if k != key),
                        default=-1)
            matches.append(dict(frame=start, ms=start * 1000 / rate, voice=key, score=score,
                                other=other, supported=score - other >= IDENTITY_MARGIN))
    matches.sort(key=lambda row: row["frame"])
    steps = [b["frame"] - a["frame"] for a, b in zip(matches, matches[1:])]
    complete = ([x["voice"] for x in matches] == expected and all(x["supported"] for x in matches)
                and all(n > 0 for n in steps))
    return dict(complete=complete, matches=matches, intervals_ms=[n * 1000 / rate for n in steps])


def frame_check(row, case, directory):
    frame = case["animation_capture"]["frames"][row["index"]]
    process, = case["processes"]
    path = directory / "animation-series" / f"frame{row['index']:05d}.png"
    ready = case["animation_capture"]["ready"]
    if (frame["index"] != row["index"] or frame["pid"] != ready["pid"] or
            frame["pid"] != process["pid"] or frame["hwnd"] != ready["hwnd"] or
            Path(row["path"]) != path or Path(frame["path"]) != path or
            frame["sha256"] != row["sha256"] or sha(path) != frame["sha256"]):
        raise ValueError("WGC 画面与采集回执不符")
    image, size = logical_frame(path)
    if size != [frame["client_width"], frame["client_height"]]:
        raise ValueError("采集尺寸有误")
    return image, dict(index=frame["index"], size=size, timestamp_ms=frame["timestamp_ms"])


def recording(case, directory, templates, expected):
    wav = case["audio_capture"]["wav"]
    path = Path(wav["path"]).resolve(strict=True)
    path.relative_to(directory)
    metadata, samples = read_recording(path)
    if (metadata["sha256"] != wav["sha256"] or metadata["sample_rate"] != 48000 or
            metadata["channels"] != 2 or metadata["frames"] != wav["frames"] or not metadata["nonzero_samples"]):
        raise ValueError("WAV 摘要或格式不符")
    final = case["completed_save"]
    snapshot = directory / "b6-final-measured.SAV"
    if Path(final["snapshot"]) != snapshot or sha(snapshot) != final["sha256"]:
        raise ValueError("测量档与回执不符")
    return decode_save(snapshot), dict(wav=metadata, save=final["sha256"],
                                       **cue_sequence(samples, templates, expected, metadata["sample_rate"]))

def audit(path, game):
    report = load(path)
    original, sdl = report["cases"]
    source = Path(report["original_profile"]["path"]).resolve(strict=True)
    reference = source.parent
    candidate = path.parent / "sdl"
    dos = original_reference.verify(source)
    native, = original["processes"]
    job, = sdl["processes"]
    if (original["kind"] != "original" or sdl["kind"] != "sdl" or
            not report["paired_collected"] or not report["verify_core_requested"] or
            not report["final_guards"] or not all(report["final_guards"].values()) or
            report["sdl_audio_source"] != "app-mix" or not sdl["audio_capture"]["suppress_device_output"] or
            not original["guards"]["original_profile_unchanged"] or
            original["profile"] != report["original_profile"] or sha(source) != original["profile"]["sha256"] or
            reference == candidate or dos["original"] != str(ORIGINAL.resolve()) or
            load(reference / "comparison.json") != original or load(candidate / "comparison.json") != sdl or
            native["command"] != [dos["dosbox"]["path"], "-conf", str(reference / "dosbox.conf"),
                                  "-noconsole", "-set", "mixer nosound=true"] or
            job["command"] != [str(game), "--no-config"] or report["binaries"][str(game)]["sha256"] != sha(game)):
        raise ValueError("实窗报告来源不符")
    for case in (original, sdl):
        proc, = case["processes"]
        if (not case["collection_passed"] or not case["guards"] or not all(case["guards"].values())
                or not proc["cleaned"] or proc["forced_cleanup"] or proc["exit_code"] != 0):
            raise ValueError("采集或进程清理未完成")
    name = report["scenario"]
    declaration = declare(ORIGINAL, name)
    plan, refs = _prepared(ORIGINAL / "FDOTHER.DAT", declaration)
    if (name != original["scenario"] or plan != report["core_sfx_predeclared_plan"] or
            not (sha(path.parent / "controlled.SAV") == declaration["source"]["fixture_sha256"]
                 == original["fixture_sha256"] == report["fixture_manifest"]["derived_sha256"])):
        raise ValueError("触发档或声音声明与实窗不符")
    expected = [cue["voice_sha256"] for cue in declaration["expected_action_cue_subsequence"]]
    factor = math.gcd(48000, SOURCE_RATE)
    templates = {k: signal.resample_poly(v["values"][:PREFIX_FRAMES], 48000 // factor, SOURCE_RATE // factor)
                 for k, v in refs.items()}
    first, left = recording(original, reference, templates, expected)
    second, right = recording(sdl, candidate, templates, expected)
    changed = [i for i, (a, b) in enumerate(zip(first, second, strict=True)) if a != b]
    frames = []
    pairing = report["independent_frame_pairing"]
    phases = {"physical-full-hit": ["physical-attack", "physical-impact"],
              "player-magic0": ["casting", "casting"], "player-heal13": ["map-heal", "map-heal"]}[name]
    previous = (-1, -1)
    for phase, group in pairing["paired_phases"].items():
        for item in group["pairs"]:
            a, l = frame_check(item["original"], original, reference)
            b, r = frame_check(item["sdl"], sdl, candidate)
            if l["index"] <= previous[0] or r["index"] <= previous[1]:
                raise ValueError("检查点顺序不符")
            previous = l["index"], r["index"]
            pixels = int(np.any(np.asarray(a) != np.asarray(b), axis=2).sum())
            frames.append(dict(phase=phase, original=l, sdl=r, changed_pixels=pixels))
    exact = pairing["ok"] and [x["phase"] for x in frames] == phases and not any(x["changed_pixels"] for x in frames)
    return dict(scenario=name, receipt=sha(path), candidate=sha(game), source=original["fixture_sha256"],
                original=left, sdl=right, changed_plain_offsets=changed, same_save=left["save"] == right["save"],
                aliases={g["sha256"]: g["aliases"] for g in plan["voice_groups"] if g["sha256"] in expected},
                expected=expected, phases=frames, exact_pairs=exact,
                expected_peaks=left["complete"] and right["complete"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", required=True, type=Path)
    parser.add_argument("reports", type=Path, nargs="+")
    args = parser.parse_args()
    game = args.game.resolve(strict=True)
    rows = [audit(path.resolve(strict=True), game) for path in args.reports]
    if len({r["scenario"] for r in rows}) != len(rows):
        raise ValueError("场景重复")
    print(json.dumps(dict(results=rows, scope="selected RGB pairs and declared voice prefixes in recordings only",
                          clock_alignment=False, runtime_bank_pointer=False, whole_animation=False),
                     indent=2, allow_nan=False))
    return int(not all(x["exact_pairs"] and x["expected_peaks"] and x["same_save"] for x in rows))


if __name__ == "__main__":
    raise SystemExit(main())
