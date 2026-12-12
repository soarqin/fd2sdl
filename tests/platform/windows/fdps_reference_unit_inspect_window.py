"""从第 22、27 关活动档查看单位或全图，对照 DOSBox 实窗、回合与单位表。"""
from functools import cache
from hashlib import sha256
import json
from pathlib import Path
import re
from struct import pack_into, unpack_from
import sys
import tempfile
from zlib import crc32

from PIL import Image

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from fdps_record_field_items import directions
from fdps_reference_art_phases import map_tiles
from fdps_reference_cel import cel_frame
from fdps_reference_palette import original_dac_run
from fdps_reference_stage1_window import resumed_battle
from fdps_window_support import capture_series, match_recorded_frame, reference_entries
from original_resources import ASSET_SUFFIXES, verify


def frozen_color(install, path, overview):
    # 用原始图块辨认第 22 关全图北侧的火焰，或第 27 关资料页右边缘的水色。
    if overview:
        stage, channels, first, count = 22, (0x2b3c4, 0x2b3e1, 0x2b3fe), 240, 15
        samples = ((x, y, 33*12 + (x-160)*6, 25*12 + (y-100)*6)
                   for y in range(61, 66) for x in range(190, 195))
    else:
        stage, channels, first, count = 27, (0x2b45a, 0x2b46d, 0x2b480), 245, 10
        samples = ((x, y, 3*24 + x-4, 13*24 + y-4) for y in range(103, 118) for x in range(306, 314))
    cel, tile_at = map_tiles(install, stage)
    @cache
    def tile(index):
        return cel_frame(cel, index)
    dac = original_dac_run((install / "FDPS.EXE").read_bytes(), channels, 0, count)
    colors = [tuple(c << 2 | c >> 4 for c in dac[i:i+3]) for i in range(0, len(dac), 3)]
    choices = set(range(count))
    with Image.open(path) as shot:
        screen = shot.convert("RGB")
        assert screen.size == (640, 400)
        for x, y, sx, sy in samples:
            index = tile(tile_at(sx//24, sy//24)).getpixel((sx % 24, sy % 24))
            if first <= index < first+count:
                rgb = screen.getpixel((2*x, 2*y))
                choices.intersection_update(p for p in range(count) if colors[(index-first+p) % count] == rgb)
    assert len(choices) == 1
    return choices.pop()


def run(app, driver, artifacts, install, cd1, cd2, fixture, recording):
    assert artifacts.is_relative_to((ROOT / "build/test-artifacts/runs").resolve())
    assert not any(artifacts.is_relative_to(p) for p in (install, cd1, cd2, fixture.parent, recording))
    native = json.loads((recording / "report.json").read_bytes())
    assert native["passed"] and native["case"] in ("field-unit-inspect", "field-unit-exclusions", "field-overview")
    exclusions = native["case"] == "field-unit-exclusions"
    overview = native["case"] == "field-overview"
    assert native["fixture"]["sha256"] == fact(fixture)["sha256"]
    phases = native["states"]
    files = ["report.json", "dosbox.log", "dosbox.conf", *(f for group in phases.values() for f in group.values())]
    inputs = reference_entries(recording, [recording / f for f in files])
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    inputs += [(install / n, e) for n, e in identity["installation"].items() if Path(n).suffix.upper() in ASSET_SUFFIXES or n == "FDPS.EXE"]
    inputs += [(disc / "PACK.VFS", identity["disc"][str(i)]["pack"]) for i, disc in enumerate((cd1, cd2), 1)]
    inputs += [(p, fact(p)) for p in (app, driver, fixture)]
    verify(inputs)
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="inspect-", dir=artifacts)).resolve(strict=True)
    report = {"passed": False, "case": native["case"], "processes": [], "keys": [], "captures": {}, "matches": {},
              "actors": {}, "sources": [dict(path=str(path), sha256=e["sha256"]) for path, e in inputs]}
    try:
        with resumed_battle(app, driver, work, install, cd1, cd2, fixture, report, trace=not exclusions) as (
            controls, press, wait_for, log, save
        ), controls.pulse_session():
            def capture(label, key=None, response=None, *, pulse=None, markers=None):
                cap = report["captures"][label] = {}
                with capture_series(controls, label, cap, size=(640, 400), interval_ms=16 if overview else 24,
                                    max_ms=20000, frame_limit=900) as folder:
                    first = 0
                    if key:
                        if markers or label.endswith("-items"):
                            color = frozen_color(install, recording / next(iter(phases[label].values())), overview)
                            wait_for(f" palette={4*color} actors=", log.stat().st_size, 12)
                            # 在相位开始前已将驱动绑定到本进程，避免临时启动驱动而错过整个色带。
                            pulse = 149
                        offset = log.stat().st_size
                        controls.key(key, fast=True, pulse_ms=pulse)
                        delivery = controls.trace[-1]["delivery"]
                        assert int(delivery["hwnd"], 16) == int(cap["ready"]["hwnd"], 16)
                        first = delivery["up_tick_ms"]
                        if response:
                            wait_for(response, offset, 5)
                    references = phases[label]
                    if native["case"] == "field-unit-inspect" and label.endswith("-return"):
                        # 原版内存已确认同一单位关框前后光标、镜头和整表相同。停留时长改变了
                        # 地形和资料栏小像的相对相位，两段实窗都记录了这一自由战场的完整帧。
                        before = label.removesuffix("-return") + "-field"
                        references = {**phases[before], **references}
                    match = match_recorded_frame(folder, first, references, recording)
                    report["matches"][label] = {"series": folder.name, "candidate": match["candidate"],
                                                "original": match["native"], "rgb_sha256": match["rgb_sha256"]}
                    if markers:
                        assert set(markers) == set("01234567")
                        found = report.setdefault("marker_frames", {})[label] = {}
                        for phase, digest in markers.items():
                            found[phase] = match_recorded_frame(folder, first, {digest: phases[label][digest]}, recording)

            source = decode_save(fixture)
            units = bytearray(source[0x12a3:0x12a3+source[0x30c4]*80])
            cursor = list(source[0x30c8:0x30ca])

            def move(cell):
                nonlocal cursor
                for key in directions(cursor, cell):
                    dx, dy = {"LEFT": (-1, 0), "RIGHT": (1, 0), "UP": (0, -1), "DOWN": (0, 1)}[key]
                    cursor = [cursor[0]+dx, cursor[1]+dy]
                    press(key, f"FDPS field cursor ({cursor[0]},{cursor[1]})")

            capture("field")
            if exclusions:
                assert {p["icon"] for p in native["exclusions"]} == {36, 37, 38, 39}
            elif not overview:
                capture("empty-before")
                capture("empty-f2", "F2")
            for profile in native.get("overviews", ()):
                name, cell = profile["name"], profile["cell"]
                assert profile["actors_sha256"] == sha256(units).hexdigest()
                move(cell)
                capture(name+"-field")
                capture(name+"-map", "F1", "FDPS field overview ready", markers=profile["markers"])
                offset = log.stat().st_size
                capture(name+"-return", profile["key"], "FDPS field overview returned", pulse=profile["pulse_ms"])
                cursor = profile["return_cell"]
                if cell != cursor:
                    wait_for(f"FDPS field next unit cursor ({cursor[0]},{cursor[1]})", offset, 2)
                report["actors"][name] = profile["actors_sha256"]
            for profile in native.get("exclusions", ()):
                icon, cell = profile["icon"], profile["cell"]
                start = 80 * profile["index"]
                assert units[start+7] == icon and list(units[start:start+2]) == cell
                assert sha256(units).hexdigest() == profile["actors_sha256"]
                move(cell)
                capture(f"icon-{icon}-field")
                for key in profile["keys"]:
                    capture(f"icon-{icon}-{key.lower()}", key)
                report["actors"][str(icon)] = profile["actors_sha256"]
            for profile in native.get("inspections", ()):
                name, actor, cell = profile["name"], profile["index"], profile["cell"]
                move(cell)
                if name == "acted":
                    for key, marker in (("ENTER", "movement ready at"), ("ENTER", "unit menu ready"), ("DOWN", "menu choice=3")):
                        press(key, "FDPS field " + marker)
                    capture("spent-turn", "ENTER", "FDPS field wait committed at")
                    start = 80 * actor
                    units[start+5] |= 128
                    hp, maximum = unpack_from("<HH", units, start+64)
                    pack_into("<H", units, start+64, min(maximum, hp + maximum//5))
                # 原版的 4160 字节先以 SHA-256 复核，再与两次 SDL 业务日志的整表 CRC 核对。
                digest = sha256(units).hexdigest()
                assert digest == profile["actors_sha256"]
                camera = profile["camera"]
                state = (f"actor={actor} flags={profile['flags']} turn=3 cursor=({cell[0]},{cell[1]}) "
                         f"camera=({camera[0]},{camera[1]}) actors_crc={crc32(units):08x}")
                if name == "ally":
                    # 在连续两次选格轮询前松开 F2，仍留在友军所在的战场。
                    capture(name+"-field", "F2", pulse=1)
                else:
                    capture(name+"-field")
                at = log.stat().st_size
                capture(name+"-items", profile["key"], f"FDPS field inspect items actor={actor} spells={profile['spells']}")
                wait_for("FDPS field inspect entered " + state, at, 1)
                for page, first in enumerate(range(0, profile["spells"], 8), 1):
                    capture(f"{name}-spells-{page}", "RIGHT", f"FDPS field inspect spells actor={actor} first={first}")
                capture(name+"-return", "ESC", "FDPS field inspect returned " + state)
                report["actors"][name] = {"snapshot_sha256": digest, "entered_and_returned": state}
            assert save.read_bytes() == fixture.read_bytes()
            if exclusions or overview:
                move([11, 14] if overview else [23, 24])
                for key, result in (("ENTER", "system menu ready"), ("ENTER", "save menu ready"),
                                    ("LEFT", "menu choice=1"), ("ENTER", "question fragment=499"), ("ENTER", "active save written")):
                    press(key, "FDPS field " + result)
                saved = decode_save(save)
                assert saved[0x12a3:0x12a3+len(units)] == units
                assert saved[0x30c3:0x30c6] == source[0x30c3:0x30c6] and list(saved[0x30c8:0x30ca]) == cursor
                assert saved[0x312b:0x59a3] == source[0x312b:0x59a3]
                report["saved"] = fact(save)
            output = log.read_text(encoding="utf-8")
            tracks = re.findall(r"CDROM: Playing track # (\d+)", (recording / "dosbox.log").read_text(errors="replace"))
            assert tracks[0] == "2" and re.findall(r"FDPS CD source (CD\d/\d+) ", output)[:2] == ["CD2/02", f"CD2/{int(tracks[1]):02d}"]
            opens = output.count("FDPS field unit inspect source MISC.VFS/BASEWAV.VFS/OPWIN1.WAV")
            rolls = output.count("FDPS inspect roll=")
            assert rolls == len(native.get("inspections", ())) and opens == 2 * rolls
            report["audio"] = {"tracks": tracks[:2], "window_cues": opens}
        verify(inputs)
        assert set(phases) == set(report["matches"])
        keep = {(m["series"], m["candidate"]) for m in report["matches"].values()}
        for label, markers in report.get("marker_frames", {}).items():
            keep.update((label+"-series", m["candidate"]) for m in markers.values())
        for label in report["captures"]:
            folder = (work / (label+"-series")).resolve(strict=True)
            assert folder.parent == work
            for path in folder.glob("frame*.png"):
                if (folder.name, path.name) not in keep and path.resolve(strict=True).parent == folder:
                    path.unlink()
        report["passed"] = True
        print(f"{native['case']}: {len(phases)} exact 640x400 checkpoints, {len(report['actors'])} actor-table comparisons")
    finally:
        (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(p).resolve() for p in sys.argv[1:]))
