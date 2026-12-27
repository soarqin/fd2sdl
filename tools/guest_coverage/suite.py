"""在本机补录经原版实测的路线。用 --game 选择游戏，--compact 仅重建上次并集所需的路线。"""

import argparse
from itertools import chain
import json
from pathlib import Path

from battles import extended, victory
from branches import deploy, events, late, idle
from extra import bonus, disc1, disc2
from field import combat, items, original_events
from remaining import fd2, remainder
from routes import initial, story, focused, batch
from special import cases, ps_finish
from transition import objectives, transfers


def groups(game):
    if game == "fd2":
        yield 1, 10000, chain(initial(game, 1), story(game, 1), focused(game))
        yield (
            1,
            8000,
            chain(
                cases("magic")[2],
                extended(game),
                map(victory, range(29)),
                map(deploy, (1, 2, 4, 7, 10, 12, 18, 20, 22, 24, 27, 29)),
                combat(),
                events(),
                fd2(),
                idle(),
                transfers(),
            ),
        )
        return
    for disc, stages in ((1, (1, 3, 4, 6, 8, 11, 12, 13, 15, 16)), (2, (18, 20, 21, 23, 24, 27))):
        yield disc, 10000, chain(initial(game, disc), story(game, disc), focused(game) if disc == 2 else ())
        sections = ("early", "state1") if disc == 1 else ("late", "town", "spells", "state2")
        yield (
            disc,
            8000,
            chain(
                *(cases(group)[2] for group in sections),
                map(ps_finish, stages),
                original_events(disc),
                items(disc),
                disc1() if disc == 1 else extended(game),
            ),
        )
        yield (
            disc,
            9000,
            chain(remainder(disc), late() if disc == 2 else objectives(), disc2() if disc == 2 else ()),
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--game", action="append", choices=("fd2", "fdps"))
    parser.add_argument("--compact", type=Path, help="previous audit directory")
    args = parser.parse_args()
    audit = json.loads((args.compact / "summary.json").read_bytes()) if args.compact else None
    failed = []
    for game in args.game or ("fd2", "fdps"):
        wanted = {key[:-17] for key in audit[game]["compact"]} if audit else None
        for disc, cycles, scenarios in groups(game):
            if wanted is not None:
                scenarios = (s for s in scenarios if game + "-" + s["name"] in wanted)
            failed.extend(batch(game, disc, scenarios, cycles))
        if game == "fdps" and (wanted is None or "fdps-wheel" in wanted):
            bonus()
    return int(bool(failed))


if __name__ == "__main__":
    raise SystemExit(main())
