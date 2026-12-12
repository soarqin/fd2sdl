"""在真实选人画面等待合适的游戏时钟，通过普通按键触发队员小像。"""
from hashlib import sha256
import json
import os
from pathlib import Path
import re
import shutil
from struct import unpack_from
import sys
import tempfile
import time

from PIL import Image

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_dosbox_snapshot import parse_selector
from fd2_windows_job import owned_job_required
from fdps.check_le import read_model
from fdps.index_inputs import iter_resources
from fdps_reference_cel import cel_frame
from fdps_dosbox_recording import record_game
from fdps_record_dialogue_pages import captured_frames
from fdps_window_support import capture_series, match_recorded_frame, reference_entries, skip_opening
from original_resources import verify
from run_le_preentry_check import LoaderRPC
from run_original_comparison import Capture, running

TICK_NS = 40_000_603
MENU = (("slot-1", "ENTER"), ("slot-3", "UP"), ("village-ready", "ENTER"), ("tavern-sign", "RIGHT"),
        ("church-sign", "RIGHT"), ("church-greeting", "ENTER"), ("inspect-command", "LEFT"), ("inspect-roster", "ENTER"))
PAGES = (("inspect-first-spells", "RIGHT"), ("inspect-last-spell", "ESC"), ("inspect-back", "SPACE"))


def advance(seed, ticks=1):
    for _ in range(ticks):
        seed = (seed * 1103515245 + 12345) & 0xffffffff
    return seed


def next_choice(clock, seed, lead, pose_clock=None):
    # 给 WGC 就绪与读取本拍留出时间，再预留从按键到面板展开的实测拍数。
    for offset in range(1, 4097):
        seed = advance(seed)
        same_pose = pose_clock is None or (clock + offset - 1 - pose_clock) % 8 in (0, 1, 7)
        if offset > lead + 14 and same_pose and (seed >> 16 & 32767) % 200 == 0:
            return clock + offset - 1 - lead
    raise AssertionError("No upcoming portrait roll in the observed random stream")


class OriginalClock(LoaderRPC):
    def locate(self, controls, install):
        ram, snap = self.snapshot(controls.artifacts, "roster", explicit_selectors=True)
        raw = read_model((install / "FDPS.EXE").read_bytes())[3]
        def locate(image, sites, fold=False):
            deltas = []
            for at, length in sites:
                anchor = raw[at:at+length]
                if fold:
                    anchor = anchor.lower()
                assert image.count(anchor) == 1, hex(at)
                deltas.append(image.index(anchor) - at)
            assert len(set(deltas)) == 1
            return deltas[0]
        folded = ram.lower()
        self.delta = locate(folded, ((0x62200,64), (0x61ff0,64)), fold=True)
        self.pc = locate(ram, ((0x2b4f0,26), (0x26f41,34))) + 0x170f4
        self.ds, self.cs = snap["view_selector"], snap["registers_before"]["CS"]
        assert not snap["view_linear_base"] and not parse_selector(self.request(f"EXEC SELINFO {self.cs:X}"))["base"]
        self.file = controls.artifacts / "portrait-clock.bin"
        self.record.update(scope="original inspection input and rand return", register_or_memory_writes_used=False)

    def sample(self):
        first, end = 0x6039c, 0x69d68
        self.file.unlink(missing_ok=True)
        lines = self.request(f"EXEC MEMDUMPBIN {self.ds:X}:{first+self.delta:X} {end-first:X} {self.file}")
        assert any("Memory dump binary success." in s for s in lines)
        raw = self.file.read_bytes()
        assert len(raw) == end - first
        return unpack_from("<I", raw, 0x69d64-first)[0], unpack_from("<I", raw)[0]

    def arm(self):
        self._exchange("BREAK")
        self.request(f"EXEC BP {self.cs:X}:{self.pc:X}")
        self.request("EXEC RUN")

    def wait_tick(self, target):
        deadline = time.monotonic() + 90
        while time.monotonic() < deadline:
            tick, seed = self.sample()
            if tick >= target:
                return tick, seed
            time.sleep(min(.15, max(0, (target-tick-2)*.035)))
        raise AssertionError(("Original roster clock did not reach input", target))

    def result(self):
        deadline = time.monotonic() + 4
        while time.monotonic() < deadline:
            regs = self.regs()
            if (regs["CS"], regs["EIP"]) == (self.cs, self.pc):
                tick, seed = self.sample()
                assert seed >> 16 & 32767 == regs["EAX"]
                self.request("EXEC BPDEL *")
                self.request("EXEC RUN")
                return tick, seed
            time.sleep(.015)
        raise AssertionError("Original status page did not reach rand return")


class PortClock:
    def __init__(self, log):
        self.log = log

    def arm(self):
        log = self.log.read_bytes()
        found = re.findall(rb"FDPS inspect roster tick=(\d+) rng=([0-9a-f]+) boundary_ns=(\d+) now_ns=(\d+) counter=(\d+) frequency=(\d+)", log)
        assert found
        tick, seed, boundary, now, counter, freq = found[-1]
        self.tick, self.seed = int(tick), int(seed, 16)
        self.boundary = int(counter) * 10**9 // int(freq) + int(boundary) - int(now)
        self.offset = len(log)

    def sample(self):
        elapsed = (time.perf_counter_ns() - self.boundary) // TICK_NS
        return self.tick + elapsed, advance(self.seed, elapsed)

    def wait_tick(self, target):
        boundary = self.boundary + (target-self.tick)*TICK_NS + 7_000_000
        time.sleep(max(0, boundary - time.perf_counter_ns()) / 10**9)
        return self.sample()

    def result(self):
        deadline = time.monotonic() + 4
        while time.monotonic() < deadline:
            match = re.search(rb"FDPS inspect roll=(\d+) tick=(\d+) rng=([0-9a-f]+)->([0-9a-f]+)", self.log.read_bytes()[self.offset:])
            if match:
                roll, tick, before, after = match.groups()
                assert advance(int(before,16)) == int(after,16) and int(after,16) >> 16 & 32767 == int(roll)
                return int(tick), int(after,16)
            time.sleep(.01)
        raise AssertionError("SDL status page did not draw from the random stream")


def exercise(controls, clock, install, baseline, title, report, evidence, original=None):
    native = json.loads((baseline / "report.json").read_bytes())
    states = native["states"]
    captures = report.setdefault("captures", {})
    def key(name, receipt):
        controls.key(name, fast=True, pulse_ms=45)
        sent = controls.trace[-1]["delivery"]
        assert int(sent["hwnd"],16) == int(receipt["ready"]["hwnd"],16)
        return sent["down_tick_ms"]
    def checkpoint(name, press, prefix=""):
        receipt = captures[prefix+name] = {}
        with capture_series(controls, prefix+name, receipt, size=(640,400), max_ms=12000) as folder:
            after = key(press, receipt)
            if original and name in ("slot-1", "slot-3"):
                # 读档是本用例的入口。核对原版三行存档文字及本次按键选中的槽，色带另有独立实窗回归。
                box = (174, 52, 570, 348)
                with Image.open(baseline/next(iter(states[name].values()))) as expected:
                    body = expected.convert("RGB").crop(box).tobytes()
                with (folder/"frames.jsonl").open("rb") as index:
                    receipt["slots"] = next(row["file"] for row, full, _ in captured_frames(
                        folder, index, after, time.monotonic()+5) if full.crop(box).tobytes() == body)
                wanted = b"FDPS interlude LOAD.CEL stage=0 selection=0" if name == "slot-1" else b"FDPS manual slot selection=2"
                assert wanted in clock.log.read_bytes()
            else:
                receipt["match"] = match_recorded_frame(folder, after, states[name], baseline)
        time.sleep(.12)

    with Image.open(title) as image:
        controls.wait(image.convert("RGB"), startup=True, timeout=45)
    controls.key("DOWN")
    with controls.pulse_session():
        for name, press in MENU:
            checkpoint(name, press)
        if isinstance(clock, OriginalClock):
            clock.locate(controls, install)
        lead = 10
        recorded = {}
        for route in ("interrupt", "complete"):
            pose_clock = next((r["roll_tick"] for r in original["rolls"]
                               if r["route"] == route and r["roll"] % 200 == 0), None) if original else None
            for visit in range(12):
                clock.arm()
                tick, seed = clock.sample()
                target = next_choice(tick, seed, lead, pose_clock)
                # 长等待留在选人页。开始连拍后，只等最后几拍。
                clock.wait_tick(target-10)
                name = f"{route}-{visit}"
                receipt = captures[name] = {}
                with capture_series(controls, name, receipt, size=(640,400), interval_ms=12, max_ms=18000, frame_limit=1500) as folder:
                    pressed, initial = clock.wait_tick(target)
                    key("ENTER", receipt)
                    actual, final = clock.result()
                    assert actual >= pressed and advance(initial, actual-pressed+1) == final, (pressed, initial, actual, final)
                    roll = final >> 16 & 32767
                    report.setdefault("rolls", []).append(dict(route=route, visit=visit, target=target,
                        pressed=pressed, seed=initial, roll_tick=actual, final=final, roll=roll))
                    print(name, "input", pressed, "roll", actual, roll, flush=True)
                    lead = actual-pressed
                    hit = roll % 200 == 0
                    time.sleep((1.2 if route == "interrupt" else 4.6) if hit else .16)
                    after = key("RIGHT", receipt)
                    receipt["spells"] = match_recorded_frame(folder, after, states["inspect-first-spells"], baseline)
                if hit:
                    recorded[route] = keep_motion(folder, receipt, after, evidence, route)
                for page, button in PAGES[1:]:
                    checkpoint(page, button, name+"-")
                if hit:
                    break
            else:
                raise AssertionError(("Timed input did not trigger original portrait", route, report["rolls"]))
        return recorded


def keep_motion(folder, receipt, after, evidence, route):
    frames = {}
    for row in receipt["frames"]:
        if row["arrival_tick_ms"] >= after:
            break
        with Image.open(folder / row["file"]) as shot:
            digest = sha256(shot.convert("RGB").tobytes()).hexdigest()
        if digest not in frames:
            dest = evidence / route / row["file"]
            dest.parent.mkdir(exist_ok=True)
            shutil.copyfile(folder / row["file"], dest)
            frames[digest] = dest.relative_to(evidence).as_posix()
    return frames


def check_motion(install, baseline, original, native, work, result):
    # 只对两端实际 WGC 完整 RGB 相同的帧分类。用原盘小像确认方向、脚步和坐标。
    misc = install/"MISC.VFS"
    dac = dict(iter_resources(misc, ".PAL"))["MISC.VFS/FDE.PAL"]
    colors = [bytes(c << 2 | c >> 4 for c in dac[i:i+3]) for i in range(0,768,3)]
    icons = (install/"ICON.CEL").read_bytes()
    shadow = cel_frame(dict(iter_resources(misc, ".CEL"))["MISC.VFS/SHADOW.CEL"], 3)
    shadow_rgb = b"".join(colors[c] for c in shadow.getdata())
    states = json.loads((baseline/"report.json").read_bytes())["states"]
    with Image.open(baseline/next(iter(states["inspect-items"].values()))) as page:
        lower = page.convert("RGB").resize((320,200), Image.Resampling.NEAREST).crop((161,34,185,194)).tobytes()
    raw = read_model((install/"FDPS.EXE").read_bytes())[3]
    heights = sorted(set(unpack_from("<15i", raw, 0x14818)))
    poses = []
    for direction, rows, name in ((0, heights, "drop"), (9, [170], "turn-9"), (3, [170], "turn-3"),
                                  (6, range(170,10,-4), "rise"), (0, [10], "idle")):
        for phase in range(3):
            cel = cel_frame(icons, direction + phase)
            if name == "drop":
                cel = cel.transpose(Image.Transpose.FLIP_TOP_BOTTOM)
            art = Image.frombytes("RGB", cel.size, b"".join(colors[max(0,c)] for c in cel.getdata()))
            mask = Image.frombytes("L", cel.size, bytes(255*(c>=0) for c in cel.getdata()))
            poses.extend((name, y, art, mask) for y in rows)
    checked = {}
    for route, frames in result.items():
        matches = []
        for digest, path in frames.items():
            if digest not in native["states"][route]:
                continue
            ref = native["states"][route][digest]
            with Image.open(original/ref) as left, Image.open(work/path) as right:
                assert left.size == right.size == (640,400) and left.convert("RGB").tobytes() == right.convert("RGB").tobytes()
                frame = right.convert("RGB").resize((320,200), Image.Resampling.NEAREST)
            for name, y, art, mask in poses:
                region = frame.crop((161,y,185,y+24))
                sample = region.copy()
                sample.paste(art,(0,0),mask)
                if sample.tobytes() == region.tobytes():
                    matches.append(dict(phase=name, y=y, port=path, original=ref))
                    break
            else:
                if frame.crop((161,10,185,34)).tobytes() == shadow_rgb and frame.crop((161,34,185,194)).tobytes() == lower:
                    matches.append(dict(phase="shadow", port=path, original=ref))
        expected = ["drop","turn-9"] if route == "interrupt" else ["drop","turn-9","turn-3","rise","shadow","idle"]
        order = iter(m["phase"] for m in matches)
        assert all(wanted in order for wanted in expected), (route, matches)
        if route == "complete":
            positions = [m["y"] for m in matches if m["phase"] == "rise"]
            assert max(positions) > 100 and min(positions) < 70, positions
        checked[route] = matches
    return checked


def inputs(baseline):
    title = baseline.parent / "event44-cross-disc-turn3/title-wgc.png"
    states = json.loads((baseline / "report.json").read_bytes())["states"]
    paths = [baseline / name for key, _ in MENU + PAGES for name in states[key].values()]
    return title, reference_entries(baseline, [baseline/"report.json", baseline/"CHURCH.SAV", *paths]) + reference_entries(title.parent, [title])


def record(driver, emulator, install, cue, baseline, output):
    title, sources = inputs(baseline)
    with OriginalClock({}) as clock:
        def capture(controls, save, evidence, report):
            result = exercise(controls, clock, install, baseline, title, report, evidence)
            report["debugger"] = dict(pid=clock.process.pid, cs=clock.cs, ds=clock.ds, roll_pc=clock.pc,
                                      data_delta=clock.delta, register_or_memory_writes=False)
            return result
        record_game(driver, emulator, install, cue, baseline, output, baseline/"CHURCH.SAV", sources,
                    disc=2, cycles=60000, case="village-inspect-jump", capture=capture, rpc=clock, debugger=True)


def compare(app, driver, install, cd1, cd2, baseline, original):
    title, sources = inputs(baseline)
    native = json.loads((original / "report.json").read_bytes())
    assert native["passed"] and native["case"] == "village-inspect-jump"
    sources += reference_entries(original, [original/"report.json", *(original/p for group in native["states"].values() for p in group.values())])
    identity = json.loads((ROOT/"docs/fdps/reference-identity.json").read_bytes())
    sources += [(install/k,v) for k,v in identity["installation"].items() if k != "FDE.SAV"]
    sources += [(disc/"PACK.VFS", identity["disc"][str(i)]["pack"]) for i, disc in enumerate((cd1,cd2),1)]
    sources += [(cd2/f"audio/track{n:02}.ogg",fact(cd2/f"audio/track{n:02}.ogg")) for n in (2,3)]
    verify(sources)
    runs = (ROOT/"build/test-artifacts/runs").resolve(strict=True)
    assert all(not runs.is_relative_to(protected) for protected in (install,cd1,cd2,baseline,original,(ROOT/"original_game").resolve()))
    work = Path(tempfile.mkdtemp(prefix="fdps-inspect-jump-", dir=runs)).resolve(strict=True)
    save, config, log = work/"FDE.SAV", work/"game.cfg", work/"port.log"
    fixture = baseline/"CHURCH.SAV"
    shutil.copyfile(fixture, save)
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={cd2.as_posix()}\n", encoding="utf-8")
    env = {k:v for k,v in os.environ.items() if not k.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), FDPSSDL_TEST_AUDIO_QUIET="1", SDL_AUDIO_DRIVER="dummy", SDL_LOGGING="app=trace,audio=debug")
    report = dict(processes=[], keys=[], app=fact(app), driver=fact(driver), fixture=fact(fixture), passed=False,
                  config=fact(config), inputs=[dict(path=str(p),sha256=row["sha256"]) for p,row in sources])
    try:
        with running([str(app),"--config",str(config),"--insert-disc","2"],work,env,log,driver,report["processes"]) as proc:
            controls = Capture(driver, proc, work, report["keys"], startup_skip=False)
            skip_opening(controls, log)
            result = exercise(controls, PortClock(log), install, baseline, title, report, work, native)
        assert save.read_bytes() == fixture.read_bytes()
        report["motion"] = check_motion(install, baseline, original, native, work, result)
        content = log.read_text(encoding="utf-8")
        segments = [list(map(int, re.findall(r"FDPS inspect jump step=(\d+)", chunk)))
                    for chunk in content.split("FDPS inspect roll=")]
        early, complete = [steps for steps in segments if steps]
        assert early == list(range(1,len(early)+1)) and 25 < len(early) < 45 and complete == list(range(1,87))
        report["steps"] = [len(early), len(complete)]
        tracks = re.findall(r"FDPS CD source CD(\d)/(\d+) ([^\r\n]+)", content)
        assert [(int(d),int(t)) for d,t,_ in tracks] == [(2,2),(2,3)]
        assert all(Path(p).samefile(cd2/f"audio/track{t}.ogg") for _,t,p in tracks)
        opens = re.findall(r"FDPS field shop inventory source (.+)", content)
        assert opens == ["MISC.VFS/BASEWAV.VFS/OPWIN1.WAV"] * (2*len(report["rolls"]))
        verify(sources)
        # 完整匹配的小像帧已经独立留存。普通菜单只保留本次核验使用的帧和采集收据。
        for name, cap in report["captures"].items():
            folder = (work/(name+"-series")).resolve(strict=True)
            assert folder.parent == work
            kept = {cap.get("slots"), cap.get("match", {}).get("candidate"), cap.get("spells", {}).get("candidate")}
            for shot in folder.glob("frame*.png"):
                assert shot.resolve(strict=True).parent == folder
                if shot.name not in kept:
                    shot.unlink()
        save.unlink()
        report.update(passed=True, states=result)
        print("Identical original/SDL portrait frames:", {name:len(group) for name,group in report["motion"].items()},
              "draws before key:", report["steps"], flush=True)
    finally:
        (work/"report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    command = {"--record":record, "--compare":compare}[sys.argv[1]]
    command(*(Path(arg).resolve() for arg in sys.argv[2:]))
