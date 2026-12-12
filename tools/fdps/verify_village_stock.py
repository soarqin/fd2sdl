"""逐格比较游戏营业清单和原版 SHOPxx.DAT、ITEM.DAT。"""
from pathlib import Path
from hashlib import sha256
import json
from struct import unpack_from
import subprocess
import sys

from index_inputs import iter_resources


def verify(app, install, disc):
    identity = json.loads((Path(__file__).resolve().parents[2] / "docs/fdps/reference-identity.json").read_bytes())["installation"]
    for name in ("FIELD.VFS","MISC.VFS"):
        assert sha256((install / name).read_bytes()).hexdigest() == identity[name]["sha256"], name
    rows = subprocess.run([app, install, disc, "--village-stock"], capture_output=True, text=True, check=True).stdout.splitlines()
    assert len(rows) == 90, len(rows)
    field = dict(iter_resources(install / "FIELD.VFS", ".DAT"))
    items = dict(iter_resources(install / "MISC.VFS", ".DAT"))["MISC.VFS/ITEM.DAT"]
    assert len(items) == 251 * 23
    total = 0
    for stage in range(30):
        offers = field[f"FIELD.VFS/SHOP{stage:02d}.DAT"]
        assert len(offers) == 36
        for group in range(3):
            ids = [i for i in offers[group*12:group*12+12] if i != 255]
            expected = [f"{i}/{items[23*i]}/{unpack_from('<H', items, 23*i+19)[0]}" for i in ids]
            current = rows[3*stage+group].split()
            assert current == [str(stage), str(group), *expected], (stage, group, expected, current)
            total += len(ids)
    print(f"30 chapters, 90 shop lists, {total} item IDs, types and prices match original archives.")


if __name__ == "__main__":
    verify(*(Path(s).resolve(strict=True) for s in sys.argv[1:]))
