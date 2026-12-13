"""按原版检查点回放单条 FD2SDL 路线。只接受已核验的源目录，不执行旧命令行。"""
import argparse
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(ROOT/"tools"))


def checked_runs_root(root):
    """创建输出之前排除原始介质、DOSBox 参照及其目录联接。"""
    runs = (root/"build/test-artifacts/runs").resolve(strict=True)
    for protected in (root/"original_game", root/"build/test-artifacts/dosbox-reference"):
        path = protected.resolve(strict=True)
        if path == runs or path in runs.parents or runs in path.parents:
            raise ValueError("output tree aliases a read-only source")
    return runs


def route_options(recording, image=None, *, root=ROOT):
    """只读已知参数。采集使用当前程序、驱动及单独输出，绝不沿用原命令的进程或写入参数。"""
    from fd2_stage_settlement import DEFEAT_SLOTS, LEADER_DEFEATS, ROUTES
    root = root.resolve(strict=True)
    directory = recording.resolve(strict=True)
    reference_root = (root/"build/test-artifacts/dosbox-reference/fd2").resolve(strict=True)
    if reference_root not in directory.parents:
        raise ValueError("expected a local DOSBox reference directory")
    report = json.loads((directory/"report.json").read_text(encoding="utf-8-sig"))
    argv = report.get("argv")
    if (report.get("kind") != "original" or not report.get("collected") or not report.get("original_unchanged")
            or not isinstance(argv, list) or not argv or len(argv) % 2 != 1
            or not all(isinstance(v, str) and v for v in argv)
            or Path(argv[0]).name != "fd2_settlement_window.py"):
        raise ValueError("missing complete settlement recording")
    fields = dict(zip(argv[1::2], argv[2::2]))
    required = {"--source", "--archive-case", "--driver", "--dosbox", "--bootstrap", "--output"}
    optional = {"--hotel", "--entry", "--image", "--reinforcement", "--defeat-slot", "--audio-excerpt"}
    name = fields.get("--archive-case")
    if (len(fields)*2+1 != len(argv) or not required <= fields.keys() <= required | optional
            or name not in ROUTES or ("--hotel" in fields) != ("--image" in fields)
            or "--entry" in fields and "--hotel" not in fields):
        raise ValueError("invalid archived route")
    defeat = fields.get("--defeat-slot")
    stage = ROUTES[name].stage
    if defeat:
        source = report.get("source")
        if ("--hotel" in fields or not isinstance(source, dict) or
                source.get("stage") != stage or source.get("case") != name or
                (defeat == "0" and ROUTES[name] not in LEADER_DEFEATS) or
                source.get("defeat_slot") not in DEFEAT_SLOTS.get(stage, ()) or str(source["defeat_slot"]) != defeat):
            raise ValueError("unrelated defeat condition")
    label = ("defeat-" + name + "-slot" + defeat if defeat else
             ("restart-" if "--entry" in fields else "entry-" if "--hotel" in fields else "settle-") + name)
    # 第 9、11、12、14 关的早期战败目录名中只有槽位。关号与来源在原版回执中核对。
    legacy = (defeat and stage in (9, 11, 12, 14) and
              re.fullmatch("defeat-slot" + re.escape(defeat) + r"-[0-9]+", directory.name))
    if not legacy and not re.fullmatch(re.escape(label) + r"-[0-9]+", directory.name):
        raise ValueError("recording does not match requested phase or branch")
    route = ["--archive-case", name]
    if "--audio-excerpt" in fields:
        from fd2_settlement_audio import EXCERPTS
        excerpt = fields["--audio-excerpt"]
        if excerpt not in EXCERPTS or EXCERPTS[excerpt][0] != name or defeat or "--hotel" in fields:
            raise ValueError("wrong settlement audio recording")
        route += ["--audio-excerpt", excerpt]
    for key in ("--source", "--reinforcement", "--hotel", "--entry"):
        if key in fields:
            path = (root/fields[key]).resolve(strict=True)
            if not path.is_dir() or (root/"build/test-artifacts").resolve(strict=True) not in path.parents:
                raise ValueError("unverified evidence path")
            route += [key, str(path)]
    if defeat:
        route += ["--defeat-slot", defeat]
    if "--hotel" in fields:
        if image is None:
            raise ValueError("entry and restart require the validated LE image")
        route += ["--image", str(image.resolve(strict=True))]
    return route


def main():
    from fd2_windows_job import owned_job_required
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check-phases", action="store_true", help="用原版镜像和资源逐像素复核动态相位")
    for name in ("driver", "game", "recording", "image", "output"):
        parser.add_argument("--"+name, type=Path, required=name in ("driver", "game", "recording"))
    args = parser.parse_args()
    owned_job_required()
    reference = args.recording.resolve(strict=True)
    route = route_options(reference, args.image)
    python = [sys.executable, "-B"]
    audit = [*python, ROOT/"tools/fd2_settlement_evidence.py", *route, "--recording", reference]
    # 采集之前先验原版身份、逐页资源、输入、全档与清理记录。旧记录无效时不启动窗口。
    subprocess.run(audit, cwd=ROOT, check=True, stdout=subprocess.DEVNULL, timeout=120)
    root = checked_runs_root(ROOT)
    if args.output:
        work = args.output.resolve()
    else:
        # 让窗口脚本独占创建叶目录，重复 CTest 也不会覆盖已有结果。
        work = Path(tempfile.mkdtemp(prefix=reference.name+"-", dir=root))/"sdl"
    if root not in work.parents or work.exists():
        parser.error("expected a new output under build/test-artifacts/runs")
    game = args.game.resolve(strict=True)
    if args.check_phases:
        from fd2_window_regression import StageComparison
        comparison = StageComparison(game, args.image)
    env = os.environ.copy()
    if "--defeat-slot" in route:
        # WGC 会给不同亮度的连续画面标同一时间戳，额外图像单独留档。
        env["FD2SDL_WGC_TRACE_DUPLICATES"] = "1"
    subprocess.run([*python, Path(__file__).with_name("fd2_settlement_window.py"),
                    "--driver", args.driver.resolve(strict=True), "--game", game, *route,
                    "--output", work], cwd=ROOT, check=True, env=env, timeout=1020)
    result = subprocess.run([*audit, "--candidate", work, "--game", game], cwd=ROOT, capture_output=True, timeout=180)
    if result.returncode not in (0, 1) or result.stderr or not result.stdout:
        raise RuntimeError(result.stderr.decode(errors="replace") or "missing stage comparison")
    pair = json.loads(result.stdout)
    if pair["pair_equal"] != (result.returncode == 0):
        raise AssertionError("inconsistent comparison status")
    with (work/"pair.json").open("x", encoding="utf-8") as stream:
        json.dump(pair, stream, ensure_ascii=False, indent=2)
    print(reference.name, "frames", pair["frames"]["paired"], "different", len(pair["frames"]["different"]),
          "changed bytes", sum(map(len, pair["differences"].values())), work, flush=True)
    if args.check_phases:
        comparison.verify(work/"pair.json")
        return 0
    return result.returncode


if __name__ == "__main__":
    raise SystemExit(main())
