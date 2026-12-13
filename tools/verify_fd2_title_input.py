"""标题按键投递、松键后的稳定菜单、LOAD 四槽和完整 WGC 画面分别核对。"""
import argparse
import hashlib
import json
from pathlib import Path

from fd2_g3_prepare_pages import load as load_assets
from fd2_opening_evidence import ORIGINAL, check_window_steps, read_capture, sha
from fd2_save_checks import decode_save
from fd2_transition_oracle import picker_image, picker_match
from run_f2_input_check import qpc_prediction
from run_original_comparison import title_templates, compare
from run_original_end_turn import META
from verify_fd2_archived_events import compare_frame, pixel_diff

STEPS = [("default", None, 0, None), ("down-held", "DOWN", 1, 1176),
         ("down-released", None, 1, None), ("up-held", "UP", 0, 780),
         ("up-released", None, 0, None), ("up-short", "UP", 2, 80),
         ("down-short", "DOWN", 0, 80), ("escape", "ESC", 0, None),
         ("load", "DOWN", 1, None), ("picker", "ENTER", None, None)]


def verify_timing(key, duration, event, point, previous):
    if event["key"] != key or event.get("requested_hold_ms") != duration:
        raise ValueError("按键或时长声明不同")
    delivery = event["delivery"]
    if (delivery["sent"], delivery["release"], delivery["keys"]) != (1, 1, 1):
        raise ValueError("按键释放不完整")
    if duration is None:
        return
    if duration == 80:
        if not delivery["qpc_valid"] or delivery["qpc_frequency"] <= 0:
            raise ValueError("短按时钟无效")
        elapsed = (delivery["up_qpc"] - delivery["down_qpc"]) / delivery["qpc_frequency"]
        if not 0.08 <= elapsed < 0.15:
            raise ValueError("未在短按窗口内释放")
        return
    elapsed, makes, margin = qpc_prediction(delivery, duration)
    if ((elapsed, makes, margin) != (point["duration_ns"], point["predicted_makes"], point["boundary_distance_ns"]) or
            (previous["selected"] + makes * (1 if key == "DOWN" else -1)) % 3 != point["selected"]):
        raise ValueError("QPC 预测和实际菜单不同")


def verify(directory, kind, game, fixture, mode, assets):
    report, deliveries, exe = read_capture(directory, kind, game)
    save = directory / "fixture.sav"
    count = 2 if mode == "manual" else 3
    if (not report["ok"] or not report["original_unchanged"] or report["mode"] != mode or report["kind"] != kind or
            report["exe_sha256"] != exe or report["fixture"]["menu_count"] != count or
            report["measured_save_sha256"] != sha(save) or report["pre_start_save"] != sha(save) or
            decode_save(save) != fixture):
        raise ValueError("标题候选、档案或退出保护不同")
    steps = STEPS if mode == "mixed" else [STEPS[0], *STEPS[-2:]]
    points = check_window_steps(report, deliveries, [(n, k) for n, k, _, _ in steps])
    trace = [json.loads(x) for x in (directory / "input-trace.jsonl").read_text(encoding="utf8").splitlines()]
    if (len(trace) != len(deliveries) or any(t[k] != r[k] for t, r in zip(trace, deliveries)
            for k in ("key", "pid", "time"))):
        raise ValueError("标题投递日志不匹配")
    commands = iter(deliveries[-sum(k is not None for _, k, _, _ in steps):])
    templates = title_templates(ORIGINAL / "FDOTHER.DAT")[count]
    picker = picker_image(assets, fixture, 0)
    frames = []
    for i, (point, (name, key, selected, duration)) in enumerate(zip(points, steps)):
        if key is not None:
            verify_timing(key, duration, next(commands), point, points[i-1])
        elif i and point["time"] - points[i-1]["time"] < 0.6:
            raise ValueError("松键后观察窗口过短")
        raw = directory / (name + ".bmp")
        frame, size = compare_frame(raw, directory / (name + ".png"))
        if (sha(raw) != point["raw_sha256"] or size != point["raw_size"] or
                hashlib.sha256(frame.tobytes()).hexdigest() != point["rgb_sha256"]):
            raise ValueError("标题原图已变更")
        if selected is None:
            if not picker_match(frame, picker):
                raise ValueError("进入 LOAD 后四槽不符")
        elif (point["selected"] != selected or
              [j for j, image in enumerate(templates) if compare(image, frame)["ok"]] != [selected]):
            raise ValueError("选中项不同")
        frames.append(frame)
    return dict(directory=str(directory), report=sha(directory / "report.json"), exe=exe, count=count,
                fixture=sha(save), selection=[p.get("selected") for p in points],
                holds=[(p["duration_ns"], p["predicted_makes"]) for p in points if "duration_ns" in p]), frames


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ("reference", "sdl", "game", "first-save", "output"):
        parser.add_argument("--" + key, required=True, type=Path)
    args = parser.parse_args()
    target = args.output.resolve()
    if (target.exists() or (ORIGINAL.parent / "build/test-artifacts/runs").resolve() not in target.parents or
            ORIGINAL.resolve() in target.parents or args.reference.resolve() in target.parents):
        parser.error("write a new report under runs")
    source = decode_save(ORIGINAL / "START.SAV")
    manual = bytearray(source)
    manual[META + 2] = 255
    manual[-4:] = sum(manual[:-4]).to_bytes(4, "little")
    cases = []
    assets = load_assets(ORIGINAL)
    for mode, fixture in (("mixed", source), ("active", decode_save(args.first_save)), ("manual", bytes(manual))):
        left, a = verify(args.reference / (mode + "-01"), "original", args.game, fixture, mode, assets)
        right, b = verify(args.sdl / (mode + "-01"), "sdl", args.game, fixture, mode, assets)
        if left["fixture"] != right["fixture"] or left["selection"] != right["selection"]:
            raise ValueError("两端菜单或夹具不一致")
        diff = [pixel_diff(l, r) for l, r in zip(a, b)]
        cases.append(dict(mode=mode, original=left, sdl=right, frames=diff))
        print(mode, left["selection"], "different", sum(bool(p["pixels"]) for p in diff))
    target.write_text(json.dumps(dict(cases=cases), indent=2) + "\n", encoding="utf-8")
    return int(any(p["pixels"] for case in cases for p in case["frames"]))


if __name__ == "__main__":
    raise SystemExit(main())
