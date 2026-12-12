"""Replay native title slot selection and chapter entry with the original turn-3 save."""
import json
import os
from pathlib import Path
import re
import shutil
import sys
import tempfile
import time

from PIL import Image

from fdps_window_support import capture_series, check_music_source, match_recorded_frame, reference_entries, skip_opening
from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, running


def check_chapter(controls, log, recording, native, report, start, insert, track, save):
    phases = native["states"]
    pages = [(9, 0x28, 4), (10, 0x38, 2), (11, 0x47, 1), (12, 0x51, 3), (13, 0x60, 2)]
    expected = [(fragment, page, offset) for fragment, offset, count in pages for page in range(1, count + 1)]
    assert [(p["fragment"], p["page"]) for p in native["dialogue"]] == [(f, p) for f, p, _ in expected]
    assert native["swap"]["posted"]
    matches = report["chapter"] = {}

    def wait(text, offset=0, timeout=30):
        deadline = time.monotonic() + timeout
        while controls.process.poll() is None and time.monotonic() < deadline:
            with log.open("rb") as stream:
                stream.seek(offset)
                if text.encode() in stream.read():
                    return
            time.sleep(.025)
        raise AssertionError((text, offset, log))

    def series(name, seconds, interval_ms=1):
        return capture_series(controls, name, report["checks"].setdefault(name, {}), size=(640, 400),
                              interval_ms=interval_ms, max_ms=1000 * seconds, frame_limit=3200)

    def checked(name, folder, after):
        matches[name] = match_recorded_frame(folder, after, phases[name], recording)
        matches[name]["series"] = folder.name

    def key(name):
        controls.key(name, fast=True)
        return controls.trace[-1]["delivery"]["down_tick_ms"]

    def trim(folder):
        keep = {entry["candidate"] for entry in matches.values() if entry["series"] == folder.name}
        for frame in folder.glob("frame*.png"):
            assert frame.resolve(strict=True).parent == folder
            if frame.name not in keep:
                frame.unlink()

    with series("chapter-pages", 120, 32) as folder:
        pos = log.stat().st_size
        after = start()["down_tick_ms"]
        for i, (fragment, page, offset) in enumerate(expected):
            if i:
                pos = log.stat().st_size
                after = key("ENTER")
            wait(f"FDPS opening dialogue 0x{offset:x} ", pos, timeout=45)
            checked(f"dialogue-{fragment}-{page}", folder, after)
            trace = re.findall(r"^FDPS opening dialogue 0x([0-9a-f]+)", log.read_text(encoding="utf-8"), re.M)
            assert [int(x, 16) for x in trace] == [e[2] for e in expected[:i + 1]]
            time.sleep(.145)
    trim(folder)
    with series("first-notice", 45) as folder:
        after = key("ENTER")
        wait("FDPS disc prompt waits for CD1")
        checked("cd1-prompt", folder, after)
    trim(folder)
    assert "FDPS CD source CD1/" not in log.read_text(encoding="utf-8")
    assert "FDPS field resume banner" not in log.read_text(encoding="utf-8")
    with series("wrong-disc", 45) as folder:
        pos = log.stat().st_size
        after = key("ESC")
        checked("cd1-ack", folder, after)
        wait("FDPS disc prompt rejected CD1", pos)
        wait("FDPS disc prompt waits for CD1", pos)
        checked("cd1-retry", folder, after)
    trim(folder)
    assert "FDPS CD source CD1/" not in log.read_text(encoding="utf-8")
    before = save.read_bytes()
    insert()
    with series("correct-disc", 50) as folder:
        pos = log.stat().st_size
        after = key("ENTER")
        checked("cd1-retry-ack", folder, after)
        wait("FDPS CD source CD1/14 ", pos)
        wait("FDPS first field ready", pos)
        checked("field", folder, after)
        pos = log.stat().st_size
        after = key("RIGHT")
        wait("FDPS field cursor", pos)
        checked("field-right", folder, after)
        after = key("ENTER")
        wait("FDPS field system menu ready", pos)
        checked("field-menu", folder, after)
    trim(folder)
    assert save.read_bytes() == before
    report["field_music"] = check_music_source(log, "chapter 1 field", 1, 14, track)
    tracks = []
    for disc, number, path in re.findall(r"FDPS CD source CD([12])/(\d+) ([^\r\n]+)", log.read_text(encoding="utf-8")):
        cd_audio = Path(report["music"]["path"]).parent if disc == "2" else track.parent
        assert Path(path).samefile(cd_audio / f"track{number}.ogg"), (disc, number, path)
        tracks.append((int(disc), int(number)))
    assert tracks == [(disc, n) for disc, group in zip((2, 1), native["tracks"], strict=True) for n in group], tracks
    report["chapter_tracks"] = tracks
    print(f"Chapter CD2 to CD1: {len(matches)} exact 640x400 WGC checks, 12 dialogue pages, wrong-disc retry and track 14.")


def run(app, driver, artifacts, install, cd1, cd2, attack, saved_round, recording, title_recording, chapter=None, *, tavern=None):
    protected = (install, cd1, cd2, attack, saved_round, recording, title_recording, (ROOT / "original_game").resolve())
    if chapter:
        protected += (chapter,)
    if tavern:
        from fdps_reference_church_services import VILLAGE_CASES, WRITTEN_CASES, village_fixture
        protected += (tavern,)
    assert all(not artifacts.is_relative_to(p) for p in protected)
    empty, fixture = attack / "fixture.sav", saved_round / "round3.SAV"
    title, load_title = saved_round / "title-wgc.png", title_recording / "manual-wgc.png"
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    inputs = [(install / name, row) for name, row in identity["installation"].items()
              if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES]
    inputs += [(disc / "PACK.VFS", identity["disc"][str(n)]["pack"]) for n, disc in enumerate((cd1, cd2), 1)]
    inputs += reference_entries(saved_round, [fixture, title]) + reference_entries(attack, [empty])
    inputs += reference_entries(title_recording, [load_title]) + reference_entries(recording, [recording / "report.json"])
    verify(inputs)
    original = json.loads((recording / "report.json").read_bytes())
    assert original["passed"] and original["case"] == "title-manual-slots"
    assert original["saved"]["sha256"] == original["fixture"]["sha256"] == fact(fixture)["sha256"]
    states = original["states"]
    inputs += reference_entries(recording, [recording / p for group in states.values() for p in group.values()])
    inputs += [(p, fact(p)) for p in (app, driver, cd2 / "audio/track03.ogg")]
    native = None
    if tavern:
        inputs += reference_entries(tavern, [tavern / "report.json", tavern / "dosbox.log"])
        native = json.loads((tavern / "report.json").read_bytes())
        assert native["passed"] and native["case"] in ("village-tavern", "village-tavern-services",
                                                       "village-tavern-quit", "village-tavern-late", "village-tavern-bonus",
                                                       *VILLAGE_CASES.values())
        if native["case"] == "village-tavern-bonus":
            from fdps_record_tavern_bonus import bonus_fixture
            assert (tavern / "BONUS.SAV").read_bytes() == bonus_fixture(fixture)
            fixture = tavern / "BONUS.SAV"
            inputs += reference_entries(tavern, [fixture, tavern / "tavern-slot1.SAV"])
        if native["case"] in VILLAGE_CASES.values():
            kind, = [key for key, case in VILLAGE_CASES.items() if case == native["case"]]
            archived = tavern / (kind.upper()+".SAV")
            assert archived.read_bytes() == village_fixture(fixture, kind)
            fixture = archived
            inputs += reference_entries(tavern, [fixture])
            if kind in WRITTEN_CASES:
                inputs += reference_entries(tavern, [tavern / (kind+"-slot1.SAV")])
        assert native["fixture"]["sha256"] == fact(fixture)["sha256"]
        assert all(c["summary"]["backend"] == "WGC-HWND-session" for c in native["captures"].values())
        inputs += reference_entries(tavern, [tavern / f for group in native["states"].values() for f in group.values()])
        if native["case"] == "village-tavern-services":
            inputs += reference_entries(tavern, [tavern / "tavern-slot1.SAV"])
    if chapter:
        for source in (chapter, chapter / "retry-phases"):
            if source != chapter and not (source / "SHA256SUMS").is_file():
                continue
            inputs += reference_entries(source, [source / "report.json"])
            take = json.loads((source / "report.json").read_bytes())
            assert take["passed"] and take["case"] == "manual-chapter-disc"
            assert take["saved"]["sha256"] == take["fixture"]["sha256"] == fact(fixture)["sha256"]
            executable, = [row for row in take["sources"] if Path(row["path"]).name.upper() == "FDPS.EXE"]
            assert executable["sha256"] == identity["installation"]["FDPS.EXE"]["sha256"]
            assert all(cap["summary"]["backend"] == "WGC-HWND-session" for cap in take["captures"].values())
            inputs += reference_entries(source, [source / f for group in take["states"].values() for f in group.values()])
            if native is None:
                native = take
            else:
                assert take["tracks"] == native["tracks"] and take["states"].keys() == native["states"].keys()
                for name, group in take["states"].items():
                    native["states"][name].update({digest: (source.relative_to(chapter) / f).as_posix()
                                                  for digest, f in group.items()})
        track = cd1 / "audio/track14.ogg"
        inputs.append((track, fact(track)))
        for number in (2, 5):
            path = cd2 / "audio" / f"track{number:02}.ogg"
            inputs.append((path, fact(path)))
    verify(inputs)
    if tavern and native["case"] == "village-tavern-late":
        from fdps_reference_tavern_window import ensure_tavern_recording
        ensure_tavern_recording(driver, install, saved_round, native, tavern.with_name("village-tavern-slot-phases"),
                                "slot-phases")
    offsets = (0x3b2b, 0x4553, 0x4f7b)
    blank, party = decode_save(empty), decode_save(fixture)
    stage = 4 if tavern and native["case"] == "village-hidden-keys" else 1
    assert [blank[i] for i in offsets] == [255, 255, 255] and [party[i] for i in offsets] == [28, 27, stage]
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="manual-", dir=artifacts)).resolve(strict=True)
    assert work.parent == artifacts
    save, config = work / "FDE.SAV", work / "game.cfg"
    inserted = work / "inserted" if chapter else cd1
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={inserted.as_posix()}\ncd2_dir={cd2.as_posix()}\n",
                      encoding="utf-8")
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), FDPSSDL_TEST_AUDIO_QUIET="1", SDL_AUDIO_DRIVER="dummy", SDL_LOGGING="app=trace,audio=debug")
    if tavern and native["case"] == "village-tavern-bonus":
        month, day, hour, minute = native["bonus"]["timestamp"]
        assert (month, day) == (1, 28) and native["guest_date"] == "1998-01-28"
        env["FDPSSDL_REFERENCE_TIME"] = f"{native['guest_date']} {hour}:{minute}"
    if tavern and native["case"] in VILLAGE_CASES.values() and kind in WRITTEN_CASES:
        from struct import unpack_from
        minute, hour, day, month = unpack_from("<4I", decode_save(tavern / (fixture.stem.lower()+"-slot1.SAV")), 0x312b+2560-16)
        assert (month, day) == (1, 27) and native["guest_date"] == "1998-01-27"
        env["FDPSSDL_REFERENCE_TIME"] = f"{native['guest_date']} {hour}:{minute}"
    command = [str(app), "--config", str(config), "--insert-disc", "2"]
    report = {"passed": False, "processes": [], "keys": [], "responses": [], "checks": {}, "inputs": [
        {"path": str(path), "sha256": row["sha256"]} for path, row in inputs], "config": fact(config)}
    try:
        if chapter:
            (inserted / "audio").mkdir(parents=True)
            inserted_track, pack = inserted / "audio" / track.name, inserted / "PACK.VFS"
            shutil.copyfile(track, inserted_track)
            shutil.copyfile(cd2 / "PACK.VFS", pack)
            verify([(pack, identity["disc"]["2"]["pack"])])

            def insert():
                shutil.copyfile(cd1 / "PACK.VFS", pack)
                verify([(pack, identity["disc"]["1"]["pack"])])

        for visit in ((True,) if chapter or tavern else (True, False)):
            name = "village" if visit else "direct"
            log = work / (name + ".log")
            save.write_bytes(empty.read_bytes() if visit and not (chapter or tavern) else fixture.read_bytes())
            with running(command, work, env, log, driver, report["processes"]) as process:
                controls = Capture(driver, process, work, report["keys"], startup_skip=False)
                last_response = 0

                def press(key, response, timeout=9):
                    nonlocal last_response
                    offset = last_response if key is None else log.stat().st_size
                    if key is not None:
                        controls.key(key, fast=True)
                        if response is None:
                            # 没有日志的按键由投递后的完整窗口验收。
                            return controls.trace[-1]["delivery"]
                    until = time.monotonic() + timeout
                    with log.open("rb") as stream:
                        while time.monotonic() < until and process.poll() is None:
                            stream.seek(offset)
                            needle = response.encode()
                            index = stream.read().find(needle)
                            if index >= 0:
                                last_response = offset + index + len(needle)
                                report["responses"].append({"key": key, "response": response})
                                return controls.trace[-1]["delivery"] if key is not None else None
                            time.sleep(.025)
                    raise AssertionError((key, response, log))

                def expect_title(path, *, startup=False):
                    with Image.open(path) as image:
                        expected = image.convert("RGB")
                    assert controls.wait(expected, startup=startup).tobytes() == expected.tobytes()

                skip_opening(controls, log)
                expect_title(title, startup=True)
                controls.key("DOWN", fast=True)
                if tavern:
                    from fdps_reference_tavern_window import check_tavern
                    check_tavern(controls, press, log, save, fixture, tavern, native, report, cd1, cd2, install, recording)
                    continue
                if visit and not chapter:
                    press("ENTER", "FDPS interlude LOAD.CEL")
                    before = log.stat().st_size
                    controls.key("ENTER", fast=True)
                    press("LEFT", "FDPS manual slot selection=2")
                    assert b"FDPS manual load slot" not in log.read_bytes()[before:] and save.read_bytes() == empty.read_bytes()
                    controls.key("ESC", fast=True)
                    expect_title(load_title)
                    save.write_bytes(fixture.read_bytes())

                if not visit:
                    press("ENTER", "FDPS interlude LOAD.CEL")
                    press("DOWN", "FDPS manual slot selection=1")
                    press("ENTER", "FDPS chapter entry ICONANI.VFS/ICON27.DAT")
                    assert b"FDPS manual load slot=2 stage=27 roster=12" in log.read_bytes()
                    assert b"FDPS interlude SAVE.CEL" not in log.read_bytes()
                    assert save.read_bytes() == fixture.read_bytes()
                    continue

                check = report["checks"]
                with capture_series(controls, "title-slots", check, size=(640, 400), max_ms=50000, frame_limit=2000) as series:
                    matches = check["matches"] = {}
                    for group, key, response in (("slot-1", "ENTER", "FDPS interlude LOAD.CEL"),
                                                 ("slot-3", "UP", "FDPS manual slot selection=2")):
                        delivery = press(key, response)
                        if not chapter:
                            matches[group] = match_recorded_frame(series, delivery["down_tick_ms"], states[group], recording)
                    if not chapter:
                        damaged = bytearray(fixture.read_bytes())
                        damaged[-1] ^= 1
                        save.write_bytes(damaged)
                        press("ENTER", "checksum mismatch")
                        assert save.read_bytes() == damaged
                        save.write_bytes(fixture.read_bytes())
                    delivery = press("ENTER", "FDPS village VILLAGE.CEL selection=0")
                    matches["village-ready"] = match_recorded_frame(series, delivery["down_tick_ms"], states["village-ready"], recording)
                keep = {row["candidate"] for row in matches.values()}
                for row in check["frames"]:
                    frame = series / row["file"]
                    assert frame.resolve(strict=True).parent == series
                    if frame.name not in keep:
                        frame.unlink()
                assert b"FDPS manual load slot=3 stage=1 roster=1 funds=507" in log.read_bytes()
                for cue in ("BEEP.WAV", "SURE.WAV"):
                    assert f"MISC.VFS/BASEWAV.VFS/{cue}".encode() in log.read_bytes()
                report["music"] = check_music_source(log, "manual village", 2, 3, cd2 / "audio/track03.ogg")

                def depart():
                    return press("ENTER", "FDPS chapter entry ICONANI.VFS/ICON01.DAT")

                if chapter:
                    check_chapter(controls, log, chapter, native, report, depart, insert, inserted_track, save)
                else:
                    depart()
                assert save.read_bytes() == fixture.read_bytes()
        verify(inputs)
        if tavern:
            if report["saved_slot_windows"] and native["case"] in VILLAGE_CASES.values():
                from fdps_reference_church_services import check_save_windows
                check_save_windows(driver, install, saved_round, tavern, native, report)
            elif report["saved_slot_windows"]:
                from fdps_reference_tavern_window import check_saved_windows
                check_saved_windows(driver, install, saved_round, tavern, save, report)
            assert report["matches"].keys() == native["states"].keys()
            assert all(report["matches"].values()), [name for name, match in report["matches"].items() if not match]
            for name, match in report["matches"].items():
                folder = (work / (name + "-series")).resolve(strict=True)
                assert folder.parent == work
                keep = {match["candidate"]}
                if "choice_before_key" in report["checks"][name]:
                    keep.add(report["checks"][name]["choice_before_key"])
                if name == "bonus-wheel":
                    keep.update(row["candidate"] for row in report["wheel_frames"].values())
                if name == "growth-return":
                    for growth in report["growth_pages"].values():
                        keep.update(growth["frames"].values())
                for image in folder.glob("frame*.png"):
                    if image.name not in keep:
                        image.unlink()
            print(f"{native['case']}: {len(report['matches'])} complete DOSBox-X window matches, CD {report['tracks']}.")
        report["passed"] = True
        if not chapter and not tavern:
            print("Manual slots: empty and corrupt saves preserved; slot 3 entered village and ICON01, slot 2 entered ICON27; 3 exact 640x400 WGC matches.")
    finally:
        (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        if report["passed"]:
            save.unlink()
        if chapter:
            for path in (inserted / "PACK.VFS", inserted / "audio/track14.ogg"):
                assert path.resolve().is_relative_to(work)
                path.unlink(missing_ok=True)
            (inserted / "audio").rmdir()
            inserted.rmdir()
        print(work, flush=True)


if __name__ == "__main__":
    owned_job_required()
    if sys.argv[1] == "--tavern":
        run(*(Path(value).resolve() for value in sys.argv[2:-1]), tavern=Path(sys.argv[-1]).resolve(strict=True))
    else:
        run(*(Path(value).resolve() for value in sys.argv[1:]))
