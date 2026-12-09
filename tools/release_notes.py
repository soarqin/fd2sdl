"""Extract one game's changelog entry for a candidate build or a release tag."""
from __future__ import annotations

import argparse
from pathlib import Path
import re


CHANGELOGS = {"fd2sdl": "CHANGELOG.md", "fdpssdl": "CHANGELOG-fdps.md"}


def release_notes(root: Path, game: str, version: str, tag: str | None = None) -> str:
    if not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version):
        raise ValueError(f"Invalid {game} version: {version}")
    expected = f"{game}-v{version}"
    if tag is not None and tag != expected:
        raise ValueError(f"Expected tag {expected}, got {tag}")

    path = root / CHANGELOGS[game]
    log = path.read_text(encoding="utf-8-sig")
    headings = [rf"\[{re.escape(version)}\] - \d{{4}}-\d{{2}}-\d{{2}}"]
    if tag is None:
        headings.insert(0, r"\[Unreleased\]")
    for heading in headings:
        entry = re.search(rf"^## {heading}\n(.*?)(?=^## |^\[[^\]\n]+\]: |\Z)", log, re.M | re.S)
        if entry and entry[1].strip():
            return entry[1].strip() + "\n"
    raise ValueError(f"Missing {path.name} entry for {expected}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("game", choices=CHANGELOGS)
    parser.add_argument("version")
    parser.add_argument("--tag", help="Require the exact release tag and its dated changelog entry")
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    try:
        notes = release_notes(Path(__file__).resolve().parents[1], args.game, args.version, args.tag)
        args.output.write_bytes(notes.encode("utf-8"))
    except (OSError, ValueError) as error:
        parser.exit(1, f"{error}\n")
