"""按游戏读键点回放 SDL 输入。只在本轮独立目录保存离屏帧和收据。"""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import platform
import re
import subprocess
import sys
import tempfile

from field_play_scenarios import FIELD_FRAME_HASHES, field_replay
from title_replay import TITLE_HASHES, title_steps


ROOT = Path(__file__).resolve().parents[2]
RUNS = ROOT / "build/test-artifacts/runs/replay"
sys.path.insert(0, str(ROOT / "tests/fdps"))
from fdps_save_fixture import title_save


def work_directory(parent, protected, prefix):
    parent = parent.resolve()
    for path in protected:
        if path and parent.is_relative_to(path.resolve()):
            raise ValueError(f"output inside read-only data: {path}")
    parent.mkdir(parents=True, exist_ok=True)
    return Path(tempfile.mkdtemp(dir=parent, prefix=prefix))


def check_log(log, steps, expected):
    events = []
    for i, step in enumerate(steps):
        point, key = step.split("=")
        events += [f"frame {i} {point}", f"idle {i}" if key == "IDLE" else f"delivered {i} {key}"]
    actual = [line for line in log.splitlines() if line.startswith(("frame ", "delivered ", "idle "))]
    if actual != events:
        raise ValueError("missing, unexpected or out-of-order frame/input receipt")
    offset = 0
    for response in expected:
        # 只匹配完整数值，例如 remaining=4 不能接受 remaining=40。
        pattern = re.escape(response) + (r"(?!\d)" if response[-1:].isdigit() else "")
        match = re.compile(pattern).search(log, offset)
        if not match:
            raise ValueError(f"missing or out-of-order response: {response}")
        offset = match.end()
    if log.splitlines().count("offscreen video=0 window=0") != 1:
        raise ValueError("missing or duplicate offscreen renderer check")


def check_frame(path, point, title):
    data = path.read_bytes()
    if len(data) != 320 * 200 * 4:
        raise ValueError(f"truncated or oversized frame: {path}")
    digest = sha256(data).hexdigest()
    if title:
        row = int(point.split("/")[1])
        if digest != TITLE_HASHES[title][row]:
            raise ValueError(f"title mismatch at {point}: {path}, sha256={digest}")
    elif len(set(memoryview(data).cast("I"))) < 8:
        raise ValueError(f"blank or nearly uniform field frame: {path}")
    return digest


def check_sequence(scenario, frames):
    digest = sha256(b"".join(bytes.fromhex(f["sha256"]) for f in frames)).hexdigest()
    if scenario in FIELD_FRAME_HASHES and digest != FIELD_FRAME_HASHES[scenario]:
        raise ValueError(f"{scenario} field frame sequence mismatch: {digest}")
    return digest


def run(game, scenario, binary, assets, *, guest=None):
    binary, assets = binary.resolve(strict=True), assets.resolve(strict=True)
    if guest is not None and scenario not in ("title", "title-saved"):
        raise ValueError("guest frames require a separate title comparison")
    title = fixture = None
    if scenario == "title" and game == "fd2":
        title = "fd2"
        fixture = (assets / ("FD2.SAV" if guest is not None else "START.SAV")).read_bytes()
    elif scenario == "title" and game == "fdps":
        title = "empty"
    elif scenario == "title-saved" and game == "fdps":
        title = "with-save"
        fixture = (assets / "FDE.SAV").read_bytes() if guest is not None else title_save()

    if title:
        mode, seed, steps = "title", None, title_steps(title)
        if guest is not None and (guest["case"] != title or len(guest["rgba"]) != len(steps)):
            raise ValueError("wrong guest case or checkpoint count")
        expected = ["title items 3" if game == "fd2" else f"title saved {int(fixture is not None)}"]
    elif game == "fdps" and scenario == "demo":
        mode, seed, steps, expected = "demo", None, [], ["end 0 80 "]
    elif game == "fd2" and scenario in FIELD_FRAME_HASHES:
        mode = "field"
        seed, steps, expected = field_replay(scenario)
    else:
        raise ValueError("invalid replay case")

    work = work_directory(RUNS, [ROOT / "original_game", assets,
                                 ROOT / "build/test-artifacts/dosbox-reference"], f"{game}-{scenario}-")
    print(work, flush=True)
    save = work / ("FD2.SAV" if game == "fd2" else "FDE.SAV")
    log = work / "game.log"
    report = dict(game=game, scenario=scenario, platform=platform.platform(), passed=False,
                  binary=str(binary), binary_sha256=sha256(binary.read_bytes()).hexdigest(),
                  assets=str(assets), renderer="software", dimensions=[320, 200],
                  seed=seed, steps=steps, expected=expected, frames=[], dosbox_live=False)
    try:
        if guest is not None:
            report.update(dosbox_live=guest["live"], guest_reference=guest["reference"],
                          guest_receipt_sha256=guest["receipt_sha256"])
        if game == "fd2":
            report["clock"] = {"initial_bios_ticks": 1, "epoch_ns": 0, "advance": "virtual delays"}
            names = ("FDOTHER.DAT", "ANI.DAT") if title else (
                "FDOTHER.DAT", "FDFIELD.DAT", "FDSHAP.DAT", "FDICON.B24", "FDTXT.DAT",
                "DATO.DAT", "FIGANI.DAT", "TAI.DAT", "BG.DAT")
        elif scenario == "demo":
            names = ("FDPS.EXE", "MISC.VFS", "FIELD.VFS", "FIELD1.VFS", "FIELD2.VFS", "ICON.CEL",
                     "FACE.CEL", "FIGHT.VFS", "FIGACT.VFS", "BACKGRND.VFS")
        else:
            names = ("MISC.VFS",)
        report["resource_sha256"] = {name: sha256((assets / name).read_bytes()).hexdigest() for name in names}
        if fixture is not None:
            report["fixture_sha256"] = sha256(fixture).hexdigest()
            save.write_bytes(fixture)

        env = dict(os.environ, SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy",
                   FD2SDL_CONFIG="none", FDPSSDL_CONFIG="none")
        env[game.upper() + "SDL_SAVE_PATH"] = str(save)
        env.pop("FD2SDL_APP_PCM_CAPTURE_DIR", None)
        env.pop("FD2SDL_FIELD_RNG_SEED", None)
        if seed is not None:
            env["FD2SDL_FIELD_RNG_SEED"] = str(seed)
        command = [binary, assets, mode, *steps]
        with log.open("xb") as output:
            result = subprocess.run(command, cwd=work, env=env, stdin=subprocess.DEVNULL,
                                    stdout=output, stderr=subprocess.STDOUT, timeout=100)
        report["exit_code"] = result.returncode
        result.check_returncode()
        text = log.read_text(encoding="utf-8", errors="replace")
        check_log(text, steps, expected)
        report.update(video_initialized=False, window_created=False)
        if scenario == "cancel" and "field action:" in text:
            raise ValueError("cancel committed an action")
        if fixture is not None:
            if sha256(save.read_bytes()).hexdigest() != report["fixture_sha256"]:
                raise ValueError("title replay changed the save")
        elif save.exists():
            raise ValueError("unexpected save")
        for i, step in enumerate(steps):
            point, key = step.split("=")
            path = work / f"{i:03d}.rgba"
            if guest is not None and path.read_bytes() != guest["rgba"][i]:
                raise ValueError(f"DOSBox-X and SDL pixels differ at {i} {point}: {path}")
            digest = check_frame(path, point, title)
            report["frames"].append(dict(frame=i, point=point, key=key, sha256=digest))
        if steps:
            report["sequence_sha256"] = check_sequence(scenario, report["frames"])
        report["passed"] = True
    except BaseException as error:
        report["error"] = str(error)
        if log.exists():
            print(log.read_text(encoding="utf-8", errors="replace")[-1800:], file=sys.stderr)
        raise
    finally:
        (work / "case.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
        if report["passed"]:
            for path in work.glob("*.rgba"):
                path.unlink()
            save.unlink(missing_ok=True)
    print(f"{game} {scenario}: passed" + (f" ({len(steps)} checkpoints)" if steps else ""))
    return work


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", choices=["fd2", "fdps"])
    parser.add_argument("scenario", choices=["title", "title-saved", "demo", "wait", "attack", "lethal", "cancel"])
    parser.add_argument("binary", type=Path)
    parser.add_argument("assets", type=Path)
    run(**vars(parser.parse_args()))
