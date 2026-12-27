"""原版定向游玩。旧录制仅提供输入存档和按键，不使用旧结论。"""

from pathlib import Path
import json
import os
import sys
from guest import ROOT, Game, KEYS
from run import capture, decode_save

ARCHIVE = Path(os.environ.get("FD_DOS_ARCHIVE", ROOT / "build/test-artifacts/dosbox-reference"))
DISPATCH = Path(os.environ.get("FD_DISPATCH", ARCHIVE.parent / "fdps-native-dispatch"))
ENTER = ["enter"]


def scripted(text):
    return [int(t) if t.isdigit() else t for t in text.split()]


def archived(game, directory, *, menu="continue", limit=55, paced=False, save="fixture.sav"):
    p = ARCHIVE / game / directory
    src = p / save
    # 仅这些脚本使用第 27 关第 3 回合的通用档。对两条跨档路线只借用操作，所有响应重新采集。
    if (
        game == "fdps"
        and save == "fixture.sav"
        and directory
        in {
            "field-discard",
            "field-give",
            "field-overview",
            "field-settings",
            "field-unit-inspect",
            "field-ai-round",
            "field-equip",
            "field-information",
        }
    ):
        src = ARCHIVE / game / "event44-cross-disc-turn3/round3.SAV"
    decode_save(src)
    report = next((p / n for n in ("report.json", "comparison.json") if (p / n).is_file()))
    data = json.loads(report.read_bytes())
    events = [e for e in data.get("inputs", data.get("keys", data.get("trace", []))) if e.get("key")]
    keys = [e["key"].lower() for e in events]
    start = (["down"] if menu == "load" else ["up"] if game == "fd2" else ["down", "down"]) + ENTER
    skip = next((i + len(start) for i in range(len(keys)) if keys[i : i + len(start)] == start), None)
    if skip is None:
        raise ValueError(f"no {menu} selection in {report}")
    seq = []
    if paced:
        seq.append(2450 if game == "fdps" else 1100)
    for i, key in enumerate(keys[skip : skip + limit], skip):
        if paced and key == "host_w":
            seq.append(400)
            continue
        if key not in KEYS:
            break
        if i + 1 < len(events):
            interval = events[i + 1]["time"] - events[i]["time"]
        else:
            interval = 2.4
        # 窗口录制的实际间隔含主机截图和存档开销，只用于选择等待长度。
        gap = 300 if key in ("left", "right", "up", "down") else 620
        if interval > 3:
            gap = max(gap, min(34000, int(980 * interval)))
        if paced:
            gap = max(780, min(38000, int(interval * 1030)))
            if menu == "load" and i == skip + (game == "fdps"):
                gap = max(gap, 8200 if game == "fdps" else 3600)
        seq.append((key, 75, gap))
    if not any(isinstance(action, tuple) for action in seq):
        raise ValueError(f"missing input sequence in {report}")
    return dict(
        name=("timed-" if paced else "") + directory.split("/")[-1],
        fixture=src,
        menu=menu,
        route=seq + [2000],
    )


def focused(game):
    if game == "fd2":
        for folder in (
            "church/p4-promote-normal-01",
            "shops/p1-buy-equip-yes",
            "church/p3-revive-01",
            "shops/p2-sell-equipped",
            "shops/give-full-cancel",
            "shops/item-consumable-buy",
            "church/p4-promote-special90-01",
        ):
            yield archived(game, folder, menu="load", paced=True, limit=25)
        for folder in (
            "battle-magic-and-loot/loot-chest-swap",
            "battle-magic-and-loot/loot-callback",
            "battle-magic-and-loot/loot-story",
            "items/use-area2",
            "items/drop-armor",
        ):
            yield archived(game, folder, paced=True, limit=22)
    else:
        for folder in (
            "field-ai-spell13-map",
            "field-ai-revival-combo-durable",
            "field-ai-mode10-ray",
            "field-ai-chest",
            "field-ai-round",
        ):
            yield archived(game, folder, limit=4, paced=True)
        for folder, save in (
            ("church-growth", "GROWTH"),
            ("church-services", "CHURCH"),
            ("shop-equip", "EQUIP"),
            ("shop-trade", "TRADE"),
            ("tavern-bonus", "BONUS"),
        ):
            yield archived(game, "village-" + folder, menu="load", paced=True, save=save + ".SAV", limit=29)
        for folder in (
            "field-overview",
            "field-information",
            "field-unit-inspect",
            "field-settings",
            "field-player-quake",
            "field-special-aim",
            "field-reusable",
            "field-equip",
        ):
            yield archived(game, folder, paced=True, limit=24)


def initial(game, disc):
    if game == "fd2":
        samples = [
            ("battle-and-equipment/physical-full-cap", "z e e e e 11200 e 3200 x", 0),
            ("battle-magic-and-loot/magic-damage", "z z e e l e e e 8000 e 2800 x", 0),
            ("endings/stage29-final", "z e x e e e e e 4500", 80),
        ]
    elif disc == 1:
        samples = [("attack", "e e e e 10050", 40)]
    else:
        samples = [
            ("final-field", "e e e e 9000", 90),
            ("stage26-good", "e e e e 10000", 60),
            ("field-ai-spell13-duel", "e d e e 25000 e e 3500 e", 0),
        ]
    for name, script, count in samples:
        yield dict(
            name=name.split("/")[-1],
            fixture=ARCHIVE / game / name / "fixture.sav",
            route=scripted(script) + ["e"] * count,
        )


def story(game, disc):
    if game == "fd2":
        yield dict(
            name="new-game",
            fixture=ROOT / "original_game/FD2.SAV",
            menu="new",
            route=ENTER * 85 + ["esc", "enter"],
        )
        for folder in (
            "endings/stage0-game-over",
            "endings/stage26-item100-handoff",
            "stage-opcodes/opcode55",
            "stage-opcodes/opcode30-31-linked-chapter9",
            "battle-magic-and-loot/magic-heal",
            "items/give-swap",
            "items/eqt-weapon",
            "items/use-06",
        ):
            yield archived(game, folder)
        for folder in (
            "shops/p1-buy-full",
            "shops/p1-buy-equip-yes",
            "church/p3-revive-01",
            "church/p4-promote-normal-01",
            "church/p4-promote-special90-01",
        ):
            yield archived(game, folder, menu="load")
    elif disc == 1:
        yield dict(
            name="new-game",
            fixture=ARCHIVE / game / "attack/fixture.sav",
            menu="new",
            route=ENTER * 112 + ["esc", "enter"],
        )
        for folder in ("first-victory-and-transition", "village-shops", "village-services"):
            yield archived(game, folder, limit=110)
    else:
        for folder in (
            "stage26-bad-ending",
            "field-ai-revival",
            "field-player-quake",
            "field-spell31",
            "field-mp",
            "field-stat-items",
            "field-damage-a",
            "field-story-a",
            "field-discard",
            "field-give",
            "field-unit-inspect",
            "field-settings",
            "field-overview",
        ):
            yield archived(game, folder, limit=72)


def batch(game, disc, scenarios, cycles=10000):
    failed = []
    with Game(game, disc, cycles) as g:
        for case in scenarios:
            try:
                capture(g, **case)
            except Exception as e:
                print("FAILED", case["name"], repr(e), flush=True)
                failed.append(case["name"])
    return failed


if __name__ == "__main__":
    game, disc = sys.argv[1], int(sys.argv[2])
    group = sys.argv[3] if len(sys.argv) > 3 else "story"
    scenarios = {"focused": focused(game), "story": story(game, disc), "initial": initial(game, disc)}[group]
    raise SystemExit(int(bool(batch(game, disc, scenarios))))
