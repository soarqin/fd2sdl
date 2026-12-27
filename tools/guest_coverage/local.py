"""无录制时的局部对照。输入由原版模板生成，不能代替依赖窗口、音频或特定回合的旧实录。"""

import json
from pathlib import Path
from collections.abc import Mapping
import re
import sys
import tempfile

from recover import ROOT, META, UNITS, STRIDE, crypt, inputs, recipe_path, save_bytes
from original_trace import digest, original


def fd2_dispatch(probe, home, temp, generated):
    from verify_fd2_callbacks import callbacks, replay, decode_save

    image, _ = original("fd2", home / "FD2.EXE")
    field = (home / "FDFIELD.DAT").read_bytes()
    shapes = (home / "FDSHAP.DAT").read_bytes()
    names = {int(m[1]): name for name in generated if (m := re.fullmatch(r"event-opcode(\d+)(?:-.*)?", name))}
    names.update({i: f"schedule-{i:02}" for i in (0, 1, 2, 3, 6, 31, 63, 74)})
    names.update(
        {
            4: "timed-loot-callback",
            28: names[27],
            30: "opcode30-31-linked-chapter9",
            72: "event-chapter29-commander-72",
            73: "drop-73",
            75: "event-chapter29-cell-75-notice",
            78: "drop-78",
            81: "event-stage29-81-82-state2",
        }
    )
    # 各回调的行动者、掉落单位和临近回合偏移，与原版触发方向保持一致。
    targets = {
        12: 24,
        19: 12,
        23: 8,
        24: 33,
        29: 10,
        30: 11,
        34: 11,
        37: 15,
        39: 74,
        41: 16,
        51: 16,
        53: 18,
        64: 26,
        67: 34,
        71: 20,
        72: 34,
        73: 84,
        78: 86,
        81: 23,
        83: 20,
    }
    links = {26: 25, 65: 66, 67: 68, 69: 70}
    seen = set()
    errors = []
    for code, name in sorted(names.items()):
        if code in (1, 2, 3, 55, 58, 82):
            continue
        who = 4 if code in (12, 19, 23, 24, 29, 30, 34, 37) else 3 if code in (69, 78) else 0
        calls = [(code, who, targets.get(code, 255), int(code in (20, 21, 22, 44, 45, 50)))]
        if code == 0:
            calls.extend((i, 0, 255, 1) for i in (1, 2, 3))
        if code in links:
            calls.append((links[code], who, 255, 0))
        if code == 73:
            calls.extend(((77, 1, 85, 0), (79, 0, 255, 0)))
        if code == 74:
            calls.append((76, 0, 255, 1))
        path = generated[name]
        if code == 9:
            # 在原图的排程回合调用，保留该槽的原触发侧。
            plain = bytearray(decode_save(path))
            plain[META] = plain[3]
            path = temp / "turn9.sav"
            plain[-4:] = sum(plain[:-4]).to_bytes(4, "little")
            path.write_bytes(crypt(plain))
        state = decode_save(path)
        for action, _, target, _ in calls:
            if target != 255:
                at = UNITS + target * STRIDE + 49
                assert state[at : at + 3] == bytes((2, action, 0)), (name, target, action)
        try:
            receipts = replay(probe, path, calls)
            rows = callbacks(image, field, shapes, state, calls, receipts)
        except (ValueError, AssertionError) as exc:
            errors.append((name, str(exc)[:175]))
            print("FAILED", name, str(exc)[:175], flush=True)
            continue
        print(json.dumps(dict(route=name, calls=calls, entries=[r["entry"] for r in rows])), flush=True)
        seen.update(c[0] for c in calls)
    assert not errors and seen == set(range(85)) - {55, 58, 82}, sorted(set(range(85)) - seen)


def fdps_dispatch(probe, home, temp, generated):
    from verify_fdps_callbacks import verify

    selected = {}
    for stage, key in (
        (0, "first-victory-and-transition"),
        (26, "stage26-good"),
        (26, "stage26-bad-ending"),
        (29, "final-field"),
    ):
        path = generated[key]
        selected[stage, "bad-ending" in key] = (path.name, digest(path))
    verify(home, temp, probe, generated=selected)


def fdps_fallen(probe, home, temp, generated):
    from verify_fdps_fallen import verify

    selected = {}
    for stage, target in ((5, 12), (7, 14), (12, 37), (14, 16), (25, 86), (26, 16), (29, 12)):
        prefix = "settled" if stage in (5, 26, 29) else "state"
        path = generated[f"{prefix}-{stage:02}"]
        selected[stage] = (path.name, [target], digest(path))
    verify(home, temp, probe, generated=selected)


def main(kind, probe, home, spec):
    handlers = {"fd2-dispatch": fd2_dispatch, "fdps-dispatch": fdps_dispatch, "fdps-fallen": fdps_fallen}
    game = kind.split("-")[0]
    if spec != recipe_path(game):
        raise ValueError("wrong scenario list")
    parent = ROOT / "build/test-artifacts/runs"
    if parent.resolve() != parent or parent.is_relative_to(home.resolve()):
        raise ValueError("unsafe scratch directory")
    resources, routes = inputs(game, home)
    with tempfile.TemporaryDirectory(dir=parent, prefix="from-media-") as folder:
        temp = Path(folder)

        class Saves(Mapping):
            def __getitem__(self, name):
                data = save_bytes(resources, routes[name])
                path = temp / f"{name}.sav"
                if path.resolve().parent != temp:
                    raise ValueError("bad fixture path")
                if not path.exists():
                    path.write_bytes(data)
                elif path.read_bytes() != data:
                    raise ValueError("test modified a generated fixture")
                return path

            def __iter__(self):
                return iter(routes)

            def __len__(self):
                return len(routes)

        handlers[kind](probe, home, temp, Saves())


if __name__ == "__main__":
    main(sys.argv[1], *(Path(s).resolve(strict=True) for s in sys.argv[2:]))
