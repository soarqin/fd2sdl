"""按 FDPS.EXE 原始 LE 页独立核对有地址依据的默认冷表。"""
import argparse
import hashlib
import json
from pathlib import Path
from struct import unpack_from

from check_le import read_model

ROOT = Path(__file__).resolve().parents[2]


def verify(executable, tables):
    data = executable.read_bytes()
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    if hashlib.sha256(data).hexdigest() != identity["installation"]["FDPS.EXE"]["sha256"]:
        raise ValueError("FDPS.EXE reference SHA-256 mismatch")
    raw = read_model(data)[3]

    def read(name):
        return json.loads((tables / (name + ".json")).read_bytes())

    terrain = read("attack_terrain")["terrain"]
    scene = read("fdps_scene")
    village = read("fdps_village")
    shops = read("fdps_village_scene")["shops"]
    scan_codes = {"RIGHT": 77, "DOWN": 80, "LEFT": 75, "UP": 72, "A": 30}
    # 0x60058 既是攻击列最后一个 DWORD，也是防御列第一个 DWORD。
    fields = [
        (0x60040, "7i", "terrain attack", [t["attack_percent"] for t in terrain]),
        (0x60058, "7i", "terrain defense", [t["defense_percent"] for t in terrain]),
        (0x1C280, "13i", "turn number x", scene["turn_number_x"]),
        (0x1C2B4, "25B", "field number height", scene["field_number_height"]),
        (0x39DA0, "26I", "revival prices", village["revival_prices"]),
        (0x3107F, "25B", "church glow", village["church_glow_by_class"]),
        (0x310C0, "4B", "village keys", [scan_codes[k] for k in read("fdps_interface")["secret_keys"]]),
        (0x31180, "5I", "item shop commands", shops[0]["command_frames"]),
        (0x311B4, "5I", "weapon shop commands", shops[1]["command_frames"]),
        (0x311C8, "6I", "hidden shop commands", shops[2]["command_frames"]),
        (0x31194, "4I", "church commands", shops[3]["command_frames"]),
    ]
    for address, fmt, label, values in fields:
        original = list(unpack_from("<" + fmt, raw, address))
        if original != values:
            raise ValueError(f"{label} at LE VA {address:#x}: expected {original}, found {values}")
    return len(fields)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--tables-dir", type=Path, default=ROOT / "data/static/fdps/tables")
    args = parser.parse_args()
    try:
        count = verify(args.executable, args.tables_dir)
    except (OSError, KeyError, ValueError) as error:
        parser.exit(1, f"FDPS reference check failed: {error}\n")
    print(f"FDPS.EXE: {count} original table projections match")


if __name__ == "__main__":
    main()
