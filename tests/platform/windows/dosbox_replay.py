"""用原版 DOSBox-X 的显示显存对照 SDL 回放。用法见 docs/tools/replay.md。"""
import argparse
from hashlib import sha256
import json
import os
from pathlib import Path
import shutil
import sys
import time

ROOT = Path(__file__).resolve().parents[3]
sys.path[:0] = [str(ROOT / path) for path in ("tools", "tests/platform", "tests/platform/windows")]
from fd2_windows_job import owned_job_required
from dosbox_vga import EV, session, verify_commands
from title_replay import TITLE_HASHES, title_steps
import replay

ARTIFACTS = ROOT / "build/test-artifacts"
REFERENCES = ARTIFACTS / "dosbox-reference"
RUNS = ARTIFACTS / "runs"
CONFIG = """[sdl]
fullscreen=false
output=surface
videodriver=dummy
showmenu=false
autolock=false
waitonerror=false
[dosbox]
machine=svga_s3
memsize=16
quit warning=false
mcp_server={port}
[render]
aspect=false
frameskip=0
scaler=normal2x
[cpu]
core=normal
cycles=fixed 20000
[mixer]
nosound=true
[joystick]
joysticktype=none
[log]
logfile=dosbox.log
[autoexec]
"""


def digest(path):
    h = sha256()
    with path.open("rb") as handle:
        for block in iter(lambda: handle.read(1024 * 1024), b""):
            h.update(block)
    return h.hexdigest()


def read_json(path):
    return json.loads(path.read_text(encoding="utf-8"))


def write_json(path, data):
    path.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def protect_outputs(paths):
    for output in (RUNS, replay.RUNS, REFERENCES, REFERENCES / "guest-vga"):
        if output.resolve() != output:
            raise ValueError(f"redirected output: {output}")
        for source in paths:
            if output.is_relative_to(source.resolve()) or source.resolve().is_relative_to(output):
                raise ValueError(f"output overlaps source: {source}")


def verify_file(path, expected):
    if ((expected.get("size") is not None and path.stat().st_size != expected["size"])
            or digest(path) != expected["sha256"]):
        raise ValueError(f"original identity mismatch: {path}")


def inputs(case, assets, dosbox, cue):
    reference = read_json(ROOT / "docs/formats/original-reference.json")
    if dosbox.name.lower() != reference["dosbox"]["filename"] or any(k.upper().startswith("DOSBOX_") for k in os.environ):
        raise ValueError("unexpected DOSBox executable name or DOSBOX_ overrides")
    bootstrap = Path(os.environ["LOCALAPPDATA"]) / "DOSBox-X/dosbox-x-2026.10.01.conf"
    verify_file(bootstrap, reference["configuration_source"]["bootstrap"])
    verify_file(dosbox, reference["dosbox"])
    sources = {"dosbox": dosbox, "bootstrap": bootstrap}
    config = CONFIG
    fd2 = case in ("fd2", "physical")
    if fd2:
        if cue:
            raise ValueError("unexpected disc for FD2")
        required = {**reference["files"], ("START.SAV" if case == "physical" else "FD2.SAV"): None}
    else:
        if not cue or cue.name.lower() != "fdps1.cue":
            raise ValueError("expected FDPS1.cue and its matching BIN")
        fdps = read_json(ROOT / "docs/fdps/reference-identity.json")
        required = fdps["installation"]
        for suffix in ("cue", "bin"):
            path = cue.with_suffix("." + suffix)
            if path.resolve(strict=True).parent != cue.parent:
                raise ValueError("redirected disc image")
            verify_file(path, fdps["disc"]["1"][suffix])
            sources["media/FDPS1." + suffix] = path
        config += "imgmount I media/FDPS1.cue -t iso\n"
    for name, expected in required.items():
        if case == "empty" and name.upper() == "FDE.SAV":
            continue
        if expected:
            verify_file(assets / name, expected)
        elif not (assets / name).is_file():
            raise FileNotFoundError(assets / name)
    for path in sorted(assets.iterdir()):
        if (not path.is_file() or (case == "empty" and path.name.upper() == "FDE.SAV")
                or (case == "physical" and path.name.upper() == "FD2.SAV")):
            continue
        if path.resolve(strict=True).parent != assets:
            raise ValueError(f"redirected game file: {path}")
        sources["game/" + path.name] = path
    return sources, config + "mount C game\nC:\n" + ("FD2.EXE" if fd2 else "FDPS.EXE") + "\nexit\n"


def rgba(frame):
    if len(frame) != 64768 or max(frame[:768]) > 63:
        raise ValueError("invalid 320x200 frame or palette")
    from PIL import Image
    image = Image.frombytes("P", (320, 200), frame[768:])
    image.putpalette(bytes((v << 2) | (v >> 4) for v in frame[:768]))
    return image.convert("RGBA").tobytes()


def expected_hash(case, step):
    return TITLE_HASHES[case][int(step.split("=")[0].split("/")[1])]


def observe_title(rpc, case, evidence, frames):
    for i, step in enumerate(title_steps(case)):
        goal = expected_hash(case, step)
        deadline = time.monotonic() + (130 if not i else 10)
        previous = None
        while time.monotonic() < deadline:
            sample = rpc.sample()
            if sample and sample == previous:
                break
            previous = sample if sample and sha256(rgba(sample)).hexdigest() == goal else None
            time.sleep(.08 if previous or i else .4)
        else:
            raise TimeoutError(f"unconfirmed DOS title {i} {step}")
        rpc.check()
        (evidence / f"{i:03d}.vga").write_bytes(sample)
        frames.append(dict(step=step, sha256=sha256(sample).hexdigest(), rgba=goal,
                           last_request=rpc.sequence, elapsed=time.monotonic() - rpc.started))
        print(f"DOS {case} {i} {step}", flush=True)
        key = step.split("=")[1]
        if key != "END":
            rpc.key(key)
            time.sleep(.20)


def capture(work, evidence, sources, identity, battle):
    evidence.mkdir()
    guest = {}
    result = dict(identity=identity, guest=guest, frames=[], passed=False)
    try:
        for name, path in sources.items():
            if "/" in name:
                dst = work / name
                dst.parent.mkdir(exist_ok=True)
                shutil.copyfile(path, dst)
                if digest(dst) != identity["files"][name]:
                    raise ValueError(f"copy mismatch: {name}")
        if battle:
            (work / "game/FD2.SAV").write_bytes(battle["encoded"])
        with session(sources["dosbox"], work, identity["config"], guest) as rpc:
            rpc.started = time.monotonic()
            try:
                if battle:
                    import dosbox_physical
                    dosbox_physical.observe(rpc, evidence, result["frames"], battle, rgba)
                else:
                    observe_title(rpc, identity["case"], evidence, result["frames"])
            except BaseException:
                if rpc.last:
                    (work / "last.vga").write_bytes(rpc.last)
                raise
        if identity["case"] == "empty" and (work / "game/FDE.SAV").exists():
            raise ValueError("unexpected DOS save")
        if battle and (work / "game/FD2.SAV").read_bytes() != battle["encoded"]:
            raise ValueError("changed DOS battle fixture")
        # 关卡初始化用 FDICON.B24 重建工作副本的地图角色缓存（见 data-formats.md §3.3）。
        if battle:
            cache = work / "game/FD2.TMP"
            result["sprite_cache"] = dict(before=identity["files"].get("game/FD2.TMP"),
                                          after=digest(cache) if cache.exists() else None)
        for name, expected in identity["files"].items():
            if battle and name.upper() == "GAME/FD2.TMP":
                continue
            if "/" in name and digest(work / name) != expected:
                raise ValueError(f"DOS changed {name}")
        result["passed"] = True
    finally:
        for name in ("dosbox.conf", "dosbox.log", "stdout.log"):
            if (work / name).is_file():
                shutil.copyfile(work / name, evidence / name)
        write_json(evidence / "report.json", result)
        for name in ("game", "media"):
            if (work / name).is_dir():
                shutil.rmtree(work / name)


def verify(evidence, identity):
    record = read_json(evidence / "report.json")
    case = identity["case"]
    steps = identity["steps"]
    g = record["guest"]
    verify_commands(g["requests"], g["keys"])
    if (record["passed"] is not True or record["identity"] != identity or not g["closed"]
            or not g["tcp_owner_verified"] or not g["quit_sent"] or g["forced"] or g["exit_code"] != 0
            or g["drivers"] != "Video dummy, Audio dummy" or g["window_checks"] < len(steps) + 2
            or "Video dummy, Audio dummy" not in (evidence / "dosbox.log").read_text(errors="replace")
            or g["config_sha256"] != digest(evidence / "dosbox.conf")
            or (evidence / "dosbox.conf").read_bytes() != identity["config"].replace("{port}", str(g["port"])).encode("ascii")
            or [f["step"] for f in record["frames"]] != steps or len(g["keys"]) != sum(
                step.split("=")[1] not in ("END", "WAIT") for step in steps)):
        raise ValueError(f"invalid DOSBox-X receipt: {evidence}")
    pixels = []
    keys = iter(g["keys"])
    for i, (step, frame) in enumerate(zip(steps, record["frames"])):
        end = frame["last_request"]
        if (not 1 <= end <= len(g["requests"]) or g["requests"][end-1]["command"] != EV
                or (i and end <= record["frames"][i-1]["last_request"])):
            raise ValueError(f"out-of-order DOS checkpoint {i}")
        if i and not steps[i-1].endswith("=WAIT"):
            key = next(keys)
            if (key["key"] != steps[i-1].split("=")[1]
                    or not record["frames"][i-1]["last_request"] < key["first_request"]
                    <= key["last_request"] < frame["last_request"]):
                raise ValueError(f"wrong DOS keyboard receipt at {i}")
        sample = (evidence / f"{i:03d}.vga").read_bytes()
        data = rgba(sample)
        if (sha256(sample).hexdigest() != frame["sha256"]
                or sha256(data).hexdigest() != frame["rgba"]
                or (case != "physical" and frame["rgba"] != expected_hash(case, step))):
            raise ValueError(f"invalid DOS frame {i} {step}")
        pixels.append(data)
    return pixels, record["frames"]


def run(case, binary, assets, dosbox, cue=None):
    owned_job_required()
    assets = assets.resolve(strict=True)
    dosbox = dosbox.resolve(strict=True)
    binary = binary.resolve(strict=True)
    cue = cue.resolve(strict=True) if cue else None
    protected = [assets, ROOT / "original_game", dosbox.parent]
    if cue:
        protected.append(cue.parent)
    protect_outputs(protected)
    sources, config = inputs(case, assets, dosbox, cue)
    files = {name: digest(path) for name, path in sources.items()}
    battle = None
    identity = dict(schema=1, case=case, config=config, files=files)
    if case == "physical":
        import dosbox_physical
        battle = dosbox_physical.prepare(assets)
        identity.update(steps=list(dosbox_physical.DOS_STEPS), fixture=sha256(battle["encoded"]).hexdigest())
    else:
        identity["steps"] = title_steps(case)
    key = sha256(json.dumps(identity, sort_keys=True).encode()).hexdigest()
    target = REFERENCES / "guest-vga" / f"{case}-{key[:20]}"
    if target.resolve() != target:
        raise ValueError("redirected reference")
    live = not target.exists()
    work = replay.work_directory(RUNS, protected + [REFERENCES], "guest-" + case + "-")
    evidence = work / "reference" if live else target
    print(f"guest work {work}, {'capture' if live else 'reuse'} {target}", flush=True)
    try:
        if live:
            capture(work, evidence, sources, identity, battle)
        pixels, frames = verify(evidence, identity)
        guest = dict(live=live, case=case, reference=str(target), rgba=pixels,
                     receipt_sha256=digest(evidence / "report.json"))
        if battle:
            result = dosbox_physical.compare(binary, assets, guest, evidence, frames, battle, rgba)
        else:
            result = replay.run("fd2" if case == "fd2" else "fdps",
                                "title-saved" if case == "with-save" else "title", binary, assets, guest=guest)
    finally:
        if any(digest(path) != files[name] for name, path in sources.items()):
            raise ValueError("original input changed")
    if live:
        target.parent.mkdir(parents=True, exist_ok=True)
        evidence.rename(target)
    shutil.rmtree(work)
    print(f"PASS {case}: {len(pixels)} DOS checkpoints, receipt {result / 'case.json'}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("case", choices=[*TITLE_HASHES, "physical"])
    for arg in ("binary", "assets", "dosbox"):
        parser.add_argument(arg, type=Path)
    parser.add_argument("--cue", type=Path)
    run(**vars(parser.parse_args()))
