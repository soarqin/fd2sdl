"""复用已经审计的原版运行。FD2 比对读档画面，FDPS 比对倒地后的状态，不把取指覆盖当作一致性。"""

import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

if __package__:
    from .report import REFERENCES, ROOT, WORK, check, checksum, digest, read
else:
    from report import REFERENCES, ROOT, WORK, check, checksum, digest, read
from guest_coverage.recover import battle_route_order
from replay import check_log, work_directory

KILLS = {5: 12, 7: 14, 12: 37, 14: 16, 25: 86, 26: 16, 29: 12}


def binary(directory, name):
    return (directory / (name + (".exe" if os.name == "nt" else ""))).resolve(strict=True)


def save(path, value):
    path.write_text(json.dumps(value, ensure_ascii=False, indent=2) + "\n", encoding="utf8")


def receipt(folder, row):
    check(
        folder.resolve() == folder
        and folder.parent in (REFERENCES, REFERENCES.with_name("recovered-pc"))
        and digest(folder / "report.json") == row["report_sha256"],
        "mismatched audit",
    )
    info = read(folder / "report.json")
    check(
        info["complete"]
        and digest(folder / "fixture.sav") == row["fixture"]
        and digest(folder / "pc.z") == row["trace_sha256"],
        "mismatched guest data",
    )
    return info


def fallen(exe, home, folder, row, out, env, proof):
    info = receipt(folder, row)
    snapshots = info["field"]
    initial, final = snapshots[0], snapshots[-1]
    stage = initial["stage"]
    target = KILLS[stage]
    writes = proof.get(str(stage), {})
    check(stage == final["stage"] and info["scenario"]["required"], "wrong stage")
    rebuilt = "recipe" in info["scenario"]["source"]
    command = [exe, "--loaded-fallen" if rebuilt else "--fallen", home, folder / "fixture.sav", str(target)]
    run = subprocess.run(command, cwd=out, env=env, capture_output=True, timeout=60, stdin=subprocess.DEVNULL)
    check(run.returncode == 0, run.stderr.decode(errors="replace"))
    checkpoints = [
        ln.split() for ln in run.stdout.decode("ascii").splitlines() if not ln.startswith("focus ")
    ]
    check(len(checkpoints) >= 2 and len(checkpoints[-1]) == 10, "missing event transition")
    result = dict(
        stage=stage,
        target=target,
        receipt=folder.name,
        probe_sha256=checksum(run.stdout),
        source=row["report_sha256"],
        changes=[],
        mismatches=[],
    )
    for at, snapshot, probe in (("before", initial, checkpoints[0]), ("after", final, checkpoints[-1])):
        live = bytes.fromhex(snapshot["actors"])
        port = bytes.fromhex(probe[9])
        context = [snapshot["tiles"], snapshot["detail"], snapshot["count"], snapshot["flags"]]
        port_context = [*map(int, probe[5:8]), probe[8]]
        if context != port_context:
            result["mismatches"].append([at, "map or actor count", context, port_context])
        check(len(port) == len(live), "different number of units")
        # 移植版从标记倒地开始，没有执行战斗。目标单位仍严格逐字节比对。
        if at == "after":
            for block in (live, port):
                check(
                    block[target * 80 + 5] & 1 and block[target * 80 + 64 : target * 80 + 66] == bytes(2),
                    "target is still alive",
                )
        changes = [(i // 80, i % 80, a, b) for i, (a, b) in enumerate(zip(live, port, strict=True)) if a != b]
        combat = []
        if at == "after":
            check(
                live[5] == (port[5] | 0x80) and live[33] - port[33] in (0, 1),
                "unexpected action flag or level gain",
            )
            # 攻击者的朝向、行动位、经验，以及此次升级才会写入的基础属性和派生能力。
            fields = {3, 5, 60}
            if live[33] > port[33]:
                fields.update([33, 55, 56, 57, 58, 62, 63, 66, 67, 70, 71, *range(72, 80)])
            combat = [e for e in changes if e[0] == 0 and e[1] in fields]
        # 只在本次追加的单位上区分 sub_232B0 从未写入的字节。缺少写入记录则严格比较。
        untouched = [
            e
            for e in changes
            if at == "after"
            and e[0] >= initial["count"]
            and e[1] in writes.get("offsets", {}).get(str(e[0]), [])
            and 40 <= e[1] <= 48
        ]
        unexpected = [e for e in changes if e not in combat and e not in untouched]
        if unexpected:
            result["mismatches"].append([at, "units", unexpected])
        result["changes"].append(
            dict(
                phase=at,
                map=context,
                guest=checksum(live),
                port=checksum(port),
                combat=combat,
                unwritten=untouched,
                proof=writes.get("log_sha256"),
            )
        )
    result["passed"] = not result["mismatches"]
    if not result["passed"]:
        (out / (folder.name + ".log")).write_bytes(run.stdout + run.stderr)
    return result


def field(exe, home, folder, row, out, env, frames):
    from PIL import Image

    info = receipt(folder, row)
    ready = folder / "ready.png"
    check(digest(ready) == info["files"][ready.name], "changed ready image")
    stage, turn, _, x, y = info["loaded"]["state"][:5]
    point = f"field/{turn}/{x}/{y}/0"
    steps = [point + "=IDLE"] * (frames - 1) + [point + "=END"]
    with Image.open(ready) as image:
        check(image.size == (320, 200), "unexpected VGA dimensions")
        rgb = image.convert("RGBA").tobytes()
    target = checksum(rgb)
    guest_frames = {target: "ready"}
    if info["scenario"]["name"].startswith("idle-"):
        for item in info["frames"][2:]:
            if not item["name"].startswith("step") or int(item["name"][4:]) >= 96:
                break
            check(item["state"] == info["loaded"]["state"], "field changed during idle")
            path = folder / item["file"]
            check(digest(path) == item["sha256"], "altered guest idle frame")
            with Image.open(path) as frame:
                guest_frames.setdefault(checksum(frame.convert("RGBA").tobytes()), item["name"])
    with tempfile.TemporaryDirectory(dir=out) as scratch:
        path = Path(scratch)
        fixture = path / "FD2.SAV"
        shutil.copyfile(folder / "fixture.sav", fixture)
        run = subprocess.run(
            [exe, home, "continue", *steps],
            env=dict(env, FD2SDL_SAVE_PATH=str(fixture)),
            cwd=path,
            capture_output=True,
            stdin=subprocess.DEVNULL,
            timeout=60,
        )
        log = (run.stdout + run.stderr).decode("utf8", errors="replace")
        (out / (folder.name + ".log")).write_text(log, encoding="utf8")
        check(run.returncode == 0, log[-320:])
        check_log(
            log,
            steps,
            [f"field input ready: stage={stage} turn={turn} phase=2", "offscreen video=0 window=0"],
        )
        check(digest(fixture) == row["fixture"], "idle replay changed save")
        unique = {}
        for n in range(frames):
            raw = (path / f"{n:03}.rgba").read_bytes()
            check(len(raw) == len(rgb), "wrong SDL frame size")
            h = checksum(raw)
            unique.setdefault(h, n)
        matches = [h for h in guest_frames if h in unique]
        aligned = matches[0] if matches else target
        result = dict(
            stage=stage,
            turn=turn,
            point=point,
            frames=frames,
            receipt=folder.name,
            source=row["report_sha256"],
            fixture=row["fixture"],
            ready=target,
            target=aligned,
            guest_frame=guest_frames[aligned],
            frame=unique.get(aligned),
            matching_frames=len(matches),
            guest_unique=len(guest_frames),
            unique=len(unique),
            passed=bool(matches),
        )
        if not result["passed"]:
            # 仅诊断差异。不能用近似匹配或忽略光标替代整帧通过。
            import array

            wanted = array.array("I", rgb)

            def delta(n):
                words = array.array("I", (path / f"{n:03}.rgba").read_bytes())
                return sum(a != b for a, b in zip(wanted, words, strict=True))

            diff, n = min((delta(index), index) for index in unique.values())
            result.update(different_pixels=diff, nearest=n)
            shutil.copyfile(path / f"{n:03}.rgba", out / (folder.name + ".rgba"))
        return result


def choose(game, cases, reference):
    if game == "fdps":
        for stage in KILLS:
            label = "settled" if stage in (5, 26, 29) else "state"
            matches = [key for key in cases if key.startswith(f"fdps-{label}-{stage:02}-")]
            check(len(matches) == 1, f"need a single field snapshot trace for {stage}")
            yield matches[0]
    else:
        # 每个关卡选一份到达玩家操作点的存档。
        used = set()
        for key in sorted(cases, key=lambda k: battle_route_order(k.removeprefix("fd2-"))):
            info = read(reference / key / "report.json")
            if "loaded" not in info:
                continue
            stage = info["loaded"]["state"][0]
            if stage not in used and 0 <= stage < 30:
                used.add(stage)
                yield key


def selected_cases(data, games, requested, reference):
    groups = {game: [] for game in games}
    if requested:
        for key in requested:
            game = key.partition("-")[0]
            check(game in groups and key in data.get(game, {}).get("cases", {}),
                  f"unknown or excluded comparison case: {key}")
            groups[game].append(key)
        return {game: keys for game, keys in groups.items() if keys}
    return {game: list(choose(game, data[game]["cases"], reference)) for game in groups}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("audit", type=Path)
    parser.add_argument("--bin", type=Path, required=True)
    parser.add_argument("--recovered", action="store_true", help="compare the fresh runs from recover.py")
    parser.add_argument("--fdps", type=Path, required=True)
    parser.add_argument("--game", choices=("fd2", "fdps"), action="append")
    parser.add_argument("--case", action="append", help="explicit audit case name")
    parser.add_argument("--frames", type=int, default=288)
    args = parser.parse_args()
    check(2 <= args.frames <= 512 and WORK.resolve() == WORK, "invalid frames or path")
    out = work_directory(WORK, [ROOT / "original_game", args.fdps, REFERENCES], "compare-")
    print(out, flush=True)
    data = read(args.audit / "summary.json")
    results = {"audit": digest(args.audit / "summary.json"), "binaries": {}, "rows": []}
    env = dict(
        os.environ,
        SDL_VIDEO_DRIVER="dummy",
        SDL_AUDIO_DRIVER="dummy",
        FD2SDL_CONFIG="none",
        FDPSSDL_CONFIG="none",
        TMP=str(out),
        TEMP=str(out),
        TMPDIR=str(out),
    )
    for var in (
        "FD2SDL_APP_PCM_CAPTURE_DIR",
        "FD2SDL_FIELD_RNG_SEED",
        "FD2SDL_SAVE_PATH",
        "FDPSSDL_SAVE_PATH",
    ):
        env.pop(var, None)
    reference = REFERENCES.with_name("recovered-pc") if args.recovered else REFERENCES
    selected = selected_cases(data, args.game or ("fdps", "fd2"), args.case, reference)
    for game, keys in selected.items():
        app = binary(args.bin, "fdps_event_probe" if game == "fdps" else "fd2_replay_test")
        results["binaries"][app.name] = digest(app)
        cases = data[game]["cases"]
        for key in keys:
            folder = reference / key
            try:
                if game == "fdps":
                    row = fallen(
                        app, args.fdps.resolve(), folder, cases[key], out, env, data[game]["unwritten"]
                    )
                else:
                    row = field(app, ROOT / "original_game", folder, cases[key], out, env, args.frames)
            except Exception as e:
                row = dict(passed=False, receipt=key, error=repr(e))
            results["rows"].append(row)
            save(out / "comparison.json", results)
            print(
                "ok" if row["passed"] else "FAIL",
                key,
                row.get("frame"),
                row.get("different_pixels"),
                row.get("error", "")[:160],
                flush=True,
            )
    check(results["rows"] and all(row["passed"] for row in results["rows"]), "comparison failed")
    if not args.case:
        for game in selected:
            stages = {row["stage"] for row in results["rows"] if row["receipt"].startswith(game + "-")}
            needed = set(KILLS) if game == "fdps" else set(range(30))
            check(stages == needed, f"{game} missing stages {sorted(needed - stages)}")


if __name__ == "__main__":
    main()
