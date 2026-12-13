"""从已配对的逐关回执核对 SDL 请求顺序。只读日志，不推定 DOSBox 或设备实际发声。"""

import argparse
from collections import Counter
import json
from pathlib import Path
import re

from fd2_opening_evidence import ORIGINAL, sha
from fd2_original_cpu import checked_image
from fd2_stage_settlement import checked_session
from original_reference import load_json


def requests(log):
    pattern = re.compile(r"music request: stage=(\d+) track=(-?\d+) reason=([a-z-]+) "
                         r"available=1 result=0 current=(-?\d+) loop=0")
    rows = []
    for line in log.splitlines():
        if "music request:" in line:
            match = pattern.fullmatch(line)
            if not match or match.group(2) != match.group(4):
                raise ValueError("failed or incomplete music request: "+line)
            stage, track, reason, _ = match.groups()
            rows.append((int(stage), int(track), reason))
    if not rows:
        raise ValueError("missing music requests")
    return rows


def expected(image, stage, phase, terminal):
    # main @0x25bf4、title_action_dispatch @0x25ebb 的战场主曲。
    # field_town_prepare_execute @0x26152 决定无城镇分支或曲 10。
    # 两条结局经 0x31c49 播 4，片尾标志前停，再播 18。第二参数的淡出另验。
    if not 0 <= stage < 30 or (terminal and (stage not in (26, 29) or phase != "settle")):
        raise ValueError("invalid starting stage")
    if phase in ("restart", "entry"):
        stage += 1
    if stage >= 30:
        raise ValueError("internal stage 30 is not playable")
    primary = image[0x51e63+stage]
    if phase == "entry":
        town = [] if image[0x523e7+stage] else [(stage, 10, "town"), (stage, -1, "town-enter")]
        return town+[(stage, primary, "entry")]
    rows = [(stage, -1, "continue-stop"), (stage, primary, "continue")]
    if phase == "settle":
        rows.append((stage, -1, "victory"))
        if terminal:
            end = 30 if stage == 29 else stage
            rows.extend((end, track, "source") for track in (4, -1, 18))
        elif stage == 29:
            raise ValueError("missing ending")
        elif not image[0x523e7+stage+1]:
            rows.append((stage+1, 10, "town"))
    elif phase not in ("restart", "chest", "defeat"):
        raise ValueError("unknown phase")
    return rows


def check_pair(path, image):
    pair = load_json(path)
    session = checked_session(pair["sdl"], "sdl")
    job, = session["processes"]
    log = Path(job["log"]).resolve(strict=True)
    argv = session["argv"]
    phase = next((kind for arg, kind in (("--box", "chest"), ("--defeat-slot", "defeat"),
                  ("--entry", "restart"), ("--hotel", "entry")) if arg in argv), "settle")
    if (log != (path.parent/"game.log").resolve(strict=True) or "--no-config" not in job["command"] or
            not path.parent.name.startswith(phase+"-") or job["settings_identity"] != "none"):
        raise ValueError(f"wrong log identity: {path.parent.name}")
    stage = 25 if phase == "chest" else pair["source"]["stage"]
    terminal = pair["source"].get("terminal", False)
    if terminal != (pair["sdl"].get("result") == "terminal_wait"):
        raise ValueError("unconfirmed terminal request")
    actual = requests(log.read_text(encoding="utf-8-sig"))
    target = expected(image, stage, phase, terminal)
    if actual != target:
        raise ValueError(f"{path.parent.name}: {actual} vs {target}")
    return dict(run=path.parent.name, phase=phase, pair=sha(path), session=pair["sdl"]["report_sha256"],
                game=session["exe_sha256"], log=sha(log), requests=actual)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", required=True, type=Path)
    parser.add_argument("pairs", type=Path, nargs="+")
    args = parser.parse_args()
    image, fixups = checked_image(ORIGINAL/"FD2.EXE", args.image)
    rows = [check_pair(path, image) for path in args.pairs]
    if len({r["session"] for r in rows}) != len(rows):
        raise ValueError("duplicate music recording")
    print(json.dumps(dict(image=sha(args.image), fixups=fixups, runs=len(rows),
                          candidates=Counter(r["game"] for r in rows),
                          counts=Counter(k for r in rows for _, _, k in r["requests"]), rows=rows,
                          scope="SDL logs only, digests taken at audit, no mixer or original playback"), indent=2))


if __name__ == "__main__":
    main()
