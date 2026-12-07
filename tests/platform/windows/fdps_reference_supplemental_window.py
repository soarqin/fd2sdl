"""Compare FDPS village trades, WIN26 and player casting using local original-game recordings."""
import json
import os
from pathlib import Path
import re
import sys
import tempfile
import time

from PIL import Image

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
from fd2_windows_job import owned_job_required
from fdps_intro_window import skip_opening
from fdps_reference_cd2_field_window import SIZE
from fdps_reference_first_victory_window import compare_checkpoint, reference_frames, reference_rgb
from fdps_snapshot_window import capture_series, wait_for_wgc_frame
from original_resources import ASSET_SUFFIXES, verify
from run_original_comparison import Capture, running


def terrain_phase_frames(executable, indexed, exact):
    # sub_2EAB0 @0x2eab0 按四个重绘节拍为一组循环关卡 0、26 的五个 DAC 色位。
    bytes_ = indexed.read_bytes()
    palette, pixels = bytes_[:768], bytes_[768:]
    assert len(pixels) == 64000 and max(palette) <= 63
    source = Image.frombytes("P", (320, 200), pixels)
    program = executable.read_bytes()
    colors = [bytes(program[component + i] for component in (0x2a4a0, 0x2a4a9, 0x2a4b2))
              for i in range(5)]

    def render(dac):
        source.putpalette(bytes((value << 2) | (value >> 4) for value in dac))
        return source.convert("RGB").resize(SIZE, Image.Resampling.NEAREST)

    assert render(palette).tobytes() == exact.tobytes(), indexed
    phases = []
    for rotation in range(len(colors)):
        band = b"".join(colors[rotation:] + colors[:rotation])
        phases.append(render(palette[:3 * 240] + band + palette[3 * 245:]))
    assert any(image.tobytes() == exact.tobytes() for image in phases), indexed
    return phases


def run(case, app, driver, artifacts, install, cd1, cd2, recording):
    protected = (install, cd1, cd2, recording, (ROOT / "original_game").resolve())
    assert not any(artifacts.is_relative_to(path) for path in protected)
    receipt, fixture = (recording / name for name in ("report.json", "fixture.sav"))
    original = json.loads(receipt.read_bytes())
    assert original["passed"] and original["case"] == f"original-{case}"
    frames = reference_frames(recording, original)
    prefixes = {"shops": ("item-", "hidden-"), "bad-ending": ("win26-",),
                "player-spell": ("player-spell-",),
                "village-services": ("sale-", "item-menu-after-sale", "transfer-", "weapon-")}[case]
    frames = {name: path for name, path in frames.items() if name.startswith(prefixes)}
    sums = {name: digest for digest, name in (line.split("  ", 1) for line in
            (recording / "SHA256SUMS").read_text(encoding="utf-8").splitlines())}
    indexed = None
    if case == "bad-ending":
        first_page = next(row for row in original["checkpoints"] if row.get("name") == "win26-first-page")
        indexed = recording / f"win26-first-page-{first_page['guest_sample']}.vga"
    sources = []
    evidence = (receipt, fixture, *frames.values(), *((indexed,) if indexed else ()))
    if case == "village-services":
        evidence += tuple(recording / name for name in sums if name.endswith(("-MEMBERS.BIN", "-FUNDS.BIN")))
    for path in evidence:
        assert path.resolve(strict=True).is_relative_to(recording), path
        sources.append((path, {"size": path.stat().st_size, "sha256": sums[path.name]}))
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    for digest in (sums[fixture.name], identity["installation"]["FDPS.EXE"]["sha256"]):
        assert any(row["unchanged"] and row["sha256"] == digest for row in original["sources"])
    sources.extend((install / name, entry) for name, entry in identity["installation"].items()
                   if name == "FDPS.EXE" or Path(name).suffix in ASSET_SUFFIXES)
    sources.extend((disc / "PACK.VFS", identity["disc"][str(number)]["pack"])
                   for number, disc in enumerate((cd1, cd2), 1))
    disc = cd1 if case in ("shops", "village-services") else cd2
    required_media = (disc / "FD1.VID", disc / "FD1.AUD", disc / "audio/track02.ogg")
    if case == "bad-ending":
        required_media += (cd2 / "END.VID", cd2 / "END.AUD")
    sources.extend((path, fact(path)) for path in (app, driver, *required_media))
    verify(sources)
    win26_phases = (terrain_phase_frames(install / "FDPS.EXE", indexed, reference_rgb(frames["win26-first-page"]))
                    if indexed else None)

    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix=f"{case}-", dir=artifacts)).resolve(strict=True)
    assert work.is_relative_to(artifacts) and not any(work.is_relative_to(path) for path in protected)
    log, config, save = (work / name for name in ("run.log", "reference.cfg", "FDE.SAV"))
    initial = fixture.read_bytes()
    save.write_bytes(initial)
    config.write_text(f"[paths]\ngame_dir={install.as_posix()}\ncd1_dir={cd1.as_posix()}\ncd2_dir={cd2.as_posix()}\n",
                      encoding="utf-8")
    env = {key: value for key, value in os.environ.items() if not key.upper().startswith("FDPSSDL_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_LOGGING="audio=debug,app=debug", SDL_PREFERRED_LOCALES="zh_CN")
    report = {"reference": str(recording),
              "sources": [dict(path=str(path), size=entry["size"], sha256=entry["sha256"]) for path, entry in sources],
              "processes": [], "keys": [], "checkpoints": [], "series": {}, "passed": False}
    captured = []

    def seen(pattern, count=1, timeout=30):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            output = log.read_text(encoding="utf-8")
            if output.count(pattern) >= count:
                return output
            if process.poll() is not None:
                break
            time.sleep(.02)
        raise AssertionError(f"Missing game response {pattern!r} ({count}): {log}")

    def send(key, response, count=1, *, timeout=30):
        controls.key(key, fast=True)
        return seen(response, count, timeout)

    def checkpoint(name, *, key=None, response=None, seconds=2.55, timeout=30):
        expected = reference_rgb(frames[name])
        record = report["series"][name] = {}
        with capture_series(controls, name, record, size=SIZE, interval_ms=9,
                            max_ms=int((timeout + seconds + 3) * 1000), frame_limit=1400) as folder:
            after = 0
            if key:
                controls.key(key, fast=True)
                delivery = controls.trace[-1]["delivery"]
                assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
                after = delivery["down_tick_ms"]
            if response:
                output = seen(*response, timeout=timeout)
                if name == "win26-first-page":
                    phase = int(re.search(r"FDPS opening dialogue 0x[0-9a-f]+ palette=(\d+)\n", output)[1])
                    assert 0 <= phase < 4 * len(win26_phases), phase
                    record["terrain_phase"] = phase
                    expected = win26_phases[phase // 4]
            match = wait_for_wgc_frame(folder, expected, seconds, after_ms=after)
        captured.append((name, folder, record, after, match, expected))

    def unit_menu(x, y):
        for key in ("DOWN", "DOWN", "ENTER"):
            controls.key(key, fast=True)
        seen("FDPS first field ready")
        send("ENTER", f"FDPS field movement ready at ({x},{y})")
        send("ENTER", "FDPS field unit menu ready choice=0")

    def play_pages(pages):
        for page in range(2, pages + 1):
            send("ENTER", "FDPS opening dialogue ", page, timeout=60 if page == 41 else 30)

    def first_village():
        unit_menu(16, 16)
        send("ENTER", "FDPS field target ready at (16,15)")
        send("ENTER", "FDPS opening dialogue ")
        play_pages(61)
        send("ENTER", "FDPS village VILLAGE.CEL selection=0")
        for option in (1, 2, 3):
            send("RIGHT", f"FDPS village selection={option}")

    def shops():
        assert len(frames) == 9
        first_village()
        for trade, number, cel, option in zip(original["transactions"], (0, 2), ("ITEM", "SECRET"), (3, 5), strict=True):
            shop, price = trade["shop"], trade["price"]
            checkpoint(f"{shop}-menu", key="ENTER", response=(f"FDPS {shop} shop {cel}.CEL selection=0",))
            controls.key("RIGHT", fast=True)
            checkpoint(f"{shop}-offers", key="ENTER", response=(f"FDPS shop stock group={number} offers=2",))
            checkpoint(f"{shop}-recipient", key="ENTER", response=(f"FDPS shop offer item={trade['item']}",))
            checkpoint(f"{shop}-confirmation", key="ENTER", response=(f"FDPS shop quote member=0 price={price}",))
            send("ENTER", f"FDPS shop bought item={trade['item']} member=0 price={price} funds={trade['funds'][1]}")
            seen(f"FDPS shop purchase finished group={number}")
            controls.key("ESC", fast=True)
            send("ESC", f"FDPS village VILLAGE.CEL selection={option}")
            if not number:
                for key, selection, count in (("RIGHT", 4, 1), ("DOWN", 0, 1), ("RIGHT", 1, 2)):
                    send(key, f"FDPS village selection={selection}", count)
                checkpoint("hidden-sign", key="A", response=("FDPS village selection=5",))
        output = log.read_text(encoding="utf-8")
        assert output.count("FDPS field shop trade source MISC.VFS/BASEWAV.VFS/INCOM.WAV") == 2
        report["transactions"] = original["transactions"]

    def village_services():
        assert len(frames) == 12
        sale, transfer, weapon = (original["transactions"][kind] for kind in ("sale", "transfer", "weapon"))
        first_village()
        send("ENTER", "FDPS item shop ITEM.CEL selection=0")
        for selection in (1, 2):
            send("RIGHT", f"FDPS shop command selection={selection}")
        checkpoint("sale-roster", key="ENTER", response=("FDPS shop sale roster",))
        checkpoint("sale-inventory-first", key="ENTER", response=(f"FDPS shop sale inventory member={sale['member']} slot=0",))
        checkpoint("sale-inventory-last", key="UP",
                   response=(f"FDPS shop sale inventory member={sale['member']} slot={sale['slot']}",))
        checkpoint("sale-quote", key="ENTER", response=(f"FDPS shop quote member={sale['member']} price={sale['price']}",))
        send("ENTER", f"FDPS shop sold item={sale['item']} member={sale['member']} price={sale['price']} funds={sale['funds'][1]}")
        seen("FDPS shop sale roster", 2)
        checkpoint("item-menu-after-sale", key="ESC", response=("FDPS shop returned selection=2",))
        send("RIGHT", "FDPS shop command selection=3")
        send("ENTER", "FDPS shop transfer roster")
        send("ENTER", f"FDPS shop transfer inventory member={transfer['member']} slot=0")
        checkpoint("transfer-inventory", key="UP",
                   response=(f"FDPS shop transfer inventory member={transfer['member']} slot={transfer['slot']}",))
        send("ENTER", f"FDPS shop transfer recipient={transfer['member']}")
        checkpoint("transfer-destination", key="RIGHT", response=(f"FDPS shop transfer recipient={transfer['recipient']}",))
        send("ENTER", f"FDPS shop transferred item={transfer['item']} from={transfer['member']} to={transfer['recipient']}")
        send("ESC", "FDPS shop returned selection=3")
        send("ESC", "FDPS village VILLAGE.CEL selection=3")
        send("RIGHT", "FDPS village selection=4")
        checkpoint("weapon-menu", key="ENTER", response=("FDPS weapon shop WEAPON.CEL selection=0",))
        send("RIGHT", "FDPS shop command selection=1", 2)
        checkpoint("weapon-offers", key="ENTER", response=("FDPS shop stock group=1 offers=4",))
        checkpoint("weapon-recipient", key="ENTER", response=(f"FDPS shop offer item={weapon['item']}",))
        checkpoint("weapon-trade-in", key="ENTER", response=(f"FDPS shop trade-in member={weapon['member']} item=2",))
        checkpoint("weapon-quote", key="ENTER", response=(f"FDPS shop quote member={weapon['member']} price={weapon['price']}",))
        output = send("ENTER", f"FDPS shop bought item={weapon['item']} member={weapon['member']} "
                               f"price={weapon['price']} funds={weapon['funds'][1]}")
        assert output.count("FDPS field shop inventory source MISC.VFS/BASEWAV.VFS/OPWIN1.WAV") == 4
        assert output.count("FDPS field shop trade source MISC.VFS/BASEWAV.VFS/INCOM.WAV") == 2
        assert "FDPS CD source CD1/03 " in output
        report["transactions"] = original["transactions"]

    def bad_ending():
        assert original["victory"]["script"] == "WIN26.DAT" and original["exit"] == 0
        unit_menu(11, 16)
        send("ENTER", "FDPS field target ready at (11,15)")
        checkpoint("win26-first-page", key="ENTER", response=("FDPS opening dialogue ",), timeout=45)
        pages = original["victory"]["pages"]
        play_pages(pages)
        for position, cast in enumerate(original["cast"]):
            slot = cast["slot"]
            label = f"win26-cast-{slot}"
            response = (f"FDPS cast caption slot={slot}\n",)
            if label in frames:
                checkpoint(label, key="ENTER" if not position else None, response=response, timeout=60)
            else:
                seen(*response, timeout=60)
        output = seen("FDPS bad ending WIN26.DAT completed", timeout=220)
        assert process.wait(timeout=15) == 0
        assert "GOODEND.DAT" not in output and "FDPS disc prompt" not in output
        assert [int(slot) for slot in re.findall(r"FDPS cast caption slot=(\d+)", output)] == [
            cast["slot"] for cast in original["cast"]]
        expected_audio = (cd2 / "END.AUD").resolve(strict=True)
        assert Path(re.findall(r"FDPS FMV audio source (.+)", output)[-1]).resolve(strict=True) == expected_audio
        assert output.count("FDPS CD source CD2/02 ") == 2
        report["victory"] = original["victory"]
        report["movie_audio"] = str(expected_audio)

    def player_spell():
        cast = original["cast"]
        assert (cast["caster"], cast["target"], cast["spell"]) == (0, 12, 0)
        unit_menu(11, 16)
        controls.key("LEFT", fast=True)
        ready = "FDPS field spells ready count=4 selected=0"
        target = "FDPS field spell target ready at (11,15)"
        checkpoint("player-spell-list", key="ENTER", response=(ready,))
        checkpoint("player-spell-target", key="ENTER", response=(target,))
        canceled = send("ESC", ready, 2)
        assert "FDPS field spell MP=" not in canceled
        send("ENTER", target, 2)
        output = send("ENTER", "FDPS field spell committed")
        assert output.count(f"FDPS field spell MP={cast['mp'][0]}->{cast['mp'][1]}") == 1
        # 命中点取各自运行的随机状态，定向逻辑用例另用相同状态逐字节核对。
        impacts = re.findall(r"FDPS field spell impact target=12 HP=(\d+)->(\d+) RNG=([\da-f]+)->([\da-f]+)",
                             output)
        assert len(impacts) == 1 and int(impacts[0][0]) == cast["hp"][0], impacts
        assert "FDPS field spell source MISC.VFS/ML00.SAF" in output
        seen("FDPS field attack committed")
        report["cast"] = {"mp": cast["mp"], "impact": impacts[0]}

    finished = False
    try:
        args = [str(app), "--config", str(config)]
        if disc == cd2:
            args.extend(("--insert-disc", "2"))
        with running(args, work, env, log, driver, report["processes"]) as process:
            controls = Capture(driver, process, work, report["keys"], startup_skip=False)
            skip_opening(controls, log)
            seen(f"FDPS CD source CD{2 if disc == cd2 else 1}/02 ")
            {"shops": shops, "village-services": village_services,
             "bad-ending": bad_ending, "player-spell": player_spell}[case]()
        verify(sources)
        assert save.read_bytes() == initial
        assert {name for name, *_ in captured} == set(frames)
        finished = True
    finally:
        try:
            for name, folder, record, after, match, expected in captured:
                paths = [folder / match["file"]] if match else [
                    folder / row["file"] for row in record["frames"] if row["arrival_tick_ms"] >= after]
                try:
                    compare_checkpoint(name, frames[name], expected, work / f"{name}.png", paths, report)
                finally:
                    for row in record["frames"]:
                        (folder / row["file"]).unlink()
        finally:
            if save.is_file() and save.read_bytes() == initial:
                save.unlink()
            failed = [row["name"] for row in report["checkpoints"] if row["different_pixels"]]
            report["passed"] = finished and not failed
            (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
            print(f"{case}: {len(captured) - len(failed)}/{len(frames)} exact WGC checkpoints. {work}", flush=True)
    assert not failed, failed


if __name__ == "__main__":
    owned_job_required()
    assert sys.argv[1] in ("shops", "village-services", "bad-ending", "player-spell")
    run(sys.argv[1], *(Path(arg).resolve() for arg in sys.argv[2:]))
