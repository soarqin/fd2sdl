"""在已确认的酒店、片尾和标题画面之间截取录音。"""
from pathlib import Path
import time

from fd2_app_mix_capture import AppMixCapture
from run_original_transition import audio_toggle, collect_native_audio


MAX_MS = 120000
# 阶段名、最后一次确认画面、录音停止检查点。
EXCERPTS = {"hotel": ("stage18-entry", "restored", "reopened"),
            "title": ("intro-skip", "title", "still"),
            "credits": ("stage26-five", "story-30", "caption-01")}


def excerpt_steps(steps, name):
    stops = [p for p, _ in steps]
    _, first, last = EXCERPTS[name]
    if stops.count(first) != 1 or stops.count(last) != 1 or stops.index(first) >= stops.index(last):
        raise ValueError("录音前后检查点不完整")
    return steps[:stops.index(last)+1]


def mix_environment(work, env, *, limit=None):
    folder = work / "app-mix"
    folder.mkdir()
    env.update(FD2SDL_APP_PCM_CAPTURE_DIR=str(folder), FD2SDL_APP_PCM_CAPTURE_QUIET="1",
               FD2SDL_APP_PCM_CAPTURE_MAX_MS=str(limit or MAX_MS))


class Excerpt:
    def __init__(self, capture, report, name):
        self.capture = capture
        self.report = report
        self.name = name
        self.mix = None
        self.started = False

    def checkpoint(self, point):
        if point != EXCERPTS[self.name][1]:
            return
        if self.started:
            raise AssertionError("不能重复开始录音")
        self.started = True
        self.report["audio"] = dict(excerpt=self.name, before=time.monotonic())
        if self.report["kind"] == "original":
            self.report["native_audio"] = dict(enabled=True, started=False, stopped=False)
            audio_toggle(self.capture, self.report)
        else:
            self.mix = AppMixCapture(self.capture.artifacts / "app-mix", self.capture.process.pid, MAX_MS)
            self.mix.start(self.capture.process)
        self.report["audio"]["ready"] = time.monotonic()
        if self.name == "hotel":
            # 保留胜利前战场主曲，便于和停曲后的背景噪声区分。
            time.sleep(3)

    def finish(self):
        if not self.started:
            raise AssertionError("未到录音起点")
        from run_original_battle_animation import wav_info
        row = self.report["audio"]
        row["stop"] = time.monotonic()
        if self.mix:
            self.mix.assert_running(self.capture.process)
            row["app_mix"] = self.mix.finish(self.capture.process)
            path = self.mix.wav
        else:
            audio_toggle(self.capture, self.report)
            collect_native_audio(self.report, self.capture.artifacts, expected_rate=48000)
            item, = self.report["native_audio"]["files"]
            path = Path(item["path"])
        row["wav"] = wav_info(path, expected_rate=48000)
        row["finished"] = time.monotonic()

    def abort(self):
        if self.mix:
            self.mix.request_stop()
        elif self.report["kind"] == "original":
            audio_toggle(self.capture, self.report, cleanup=True)


def check_audio(directory, report, name, points):
    from fd2_app_mix_capture import fact, validate_summary
    from fd2_opening_evidence import sha
    from run_original_battle_animation import wav_info
    phase, first, last = EXCERPTS[name]
    proc, = report["processes"]
    row = report["audio"]
    start = next(i for i, p in enumerate(points) if p["name"] == first)
    if (row["excerpt"] != name or report["source"]["case"] != phase or points[-1]["name"] != last or
            not points[start]["time"] <= row["before"] <= row["ready"] < points[start+1]["time"] or
            not points[-1]["time"] <= row["stop"] <= row["finished"]):
        raise ValueError("音频未覆盖指定画面")
    if report["kind"] == "original":
        native = report["native_audio"]
        file, = native["files"]
        path, = (directory / "captures").glob("*.wav")
        toggles = [e["time"] for e in report["inputs"] if e.get("key") == "HOST_W"]
        if (not native["started"] or not native["stopped"] or file["path"] != str(path) or
                file["sha256"] != sha(path) or len(toggles) != 2 or
                not row["before"] <= toggles[0] <= native["start_time"] <= row["ready"] or
                not row["stop"] <= toggles[1] <= native["stop_time"] <= row["finished"]):
            raise ValueError("DOSBox-X 录音按键或录音文件与回执不符")
    else:
        import json
        mix = row["app_mix"]
        folder = directory / "app-mix"
        for key in ("ready", "summary"):
            proof = folder / (key + ".json")
            if mix[key + "_fact"] != fact(proof) or json.loads(proof.read_text(encoding="utf-8")) != mix[key]:
                raise ValueError("SDL 混音回执发生变化")
        validate_summary(mix["summary"], mix["ready"], proc["pid"], MAX_MS)
        path = folder / "app-mix.wav"
        if mix["summary"]["frames"] != row["wav"]["frames"]:
            raise ValueError("SDL 混音样本数量不符")
    if (path.resolve(strict=True) != path or row["wav"] != wav_info(path, 48000) or
            row["wav"]["frames"] / 48000 < row["stop"] - row["ready"] - 1):
        raise ValueError("录音不完整或已变化")
    return row["wav"]
