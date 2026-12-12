"""记录从原版战场菜单结束回合到下一次手工保存的完整行动。"""
from hashlib import sha256
from pathlib import Path
import shutil
import sys
import tempfile
import time

from PIL import Image

from launcher_windows_test import ROOT
from fd2_dosbox_snapshot import OwnedRPC
from fd2_g2_battle_oracle import checksum, crypt
from fd2_save_checks import decode_save
from fdps_dosbox_recording import FieldSnapshotUnavailable, read_field_snapshot, record_game
from fdps_window_support import capture_series, reference_entries


def record_round(driver, emulator, install, cue, reference, output, origin, plain, disc, case, check, *, settle_timeout=28):
    actor = 0x12a3
    turn, count, stage = plain[0x30c3:0x30c6]
    saved_name = f"round{turn + 1}.SAV"
    inputs = reference_entries(origin.parent, [origin]) + reference_entries(reference, [reference / "title-wgc.png", reference / "report.json"])
    runs = (ROOT / "build/test-artifacts/runs").resolve(strict=True)
    with tempfile.TemporaryDirectory(prefix="ai-round-input-", dir=runs) as source, OwnedRPC({}) as rpc:
        fixture = Path(source) / "fixture.sav"
        fixture.write_bytes(crypt(checksum(plain)))

        def capture(controls, save, evidence, report):
            shutil.copyfile(fixture, evidence / fixture.name)
            report["fixture"].update(path=str(output / fixture.name), base=str(origin))
            with Image.open(reference / "title-wgc.png") as image:
                title = image.convert("RGB")
            assert controls.wait(title, startup=True, timeout=40).tobytes() == title.tobytes()

            def keys(*names):
                for key in names:
                    controls.key(key)
                    time.sleep(.7)

            def snapshot(label, turn):
                deadline = time.monotonic() + settle_timeout
                for i in range(settle_timeout):
                    try:
                        units, state = read_field_snapshot(rpc, install, controls.artifacts, f"{label}-{i}", stage, count,
                                                           item_result=True)
                        if state["turn"] == turn and (label == "before" or not any(v & 0x80 for v in units[5::80])):
                            return units, state
                    except FieldSnapshotUnavailable:
                        if label != "after":
                            raise
                    except ValueError as error:
                        # 决斗切换段时整次快照作废，下一次重新获取描述符和内存。
                        if "protected DS" not in str(error) and str(error) != "RPC前后protected descriptor改变；不拼接不同视图":
                            raise
                    if time.monotonic() >= deadline:
                        break
                    time.sleep(.6)
                raise AssertionError(("Original field did not reach requested turn", turn))

            keys("DOWN", "DOWN", "ENTER")
            time.sleep(4)
            before, first = snapshot("before", turn)
            assert before == plain[actor:actor+count*80] and first["cursor"] == list(plain[0x30c8:0x30ca])
            keys("ENTER", "DOWN", "ENTER")
            cap = report["captures"]["round"] = {}
            with capture_series(controls, "round", cap, size=(640, 400), interval_ms=28,
                                max_ms=(settle_timeout + 30) * 1000, frame_limit=2000) as folder:
                keys("ENTER")
                assert int(controls.trace[-1]["delivery"]["hwnd"], 16) == int(cap["ready"]["hwnd"], 16)
                time.sleep(7)
                after, second = snapshot("after", turn + 1)
                time.sleep(3)
            (evidence / "AFTER-ACTORS.BIN").write_bytes(after)
            response = check(before, after, first, second)
            player_frame = folder / cap["frames"][-1]["file"]
            with Image.open(player_frame) as image:
                assert image.size == (640, 400)
            shutil.copyfile(player_frame, evidence / "player-field.png")
            occupied = {tuple(after[80*i:80*i+2]) for i in range(count) if not after[80*i+5] & 1}
            _, settled = snapshot("player", turn + 1)
            x, y = settled["cursor"]
            if (x, y) in occupied:
                width, height = settled["map_size"]
                save_key = next(key for key, dx, dy in (("DOWN",0,1),("RIGHT",1,0),("UP",0,-1),("LEFT",-1,0))
                           if 0 <= x+dx < width and 0 <= y+dy < height and (x+dx, y+dy) not in occupied)
                keys(save_key)
            else:
                save_key = None
            keys("ENTER", "ENTER", "LEFT", "ENTER", "ENTER")
            result = decode_save(save)
            assert result[0x30c3] == turn + 1 and list(result[0x30a3:0x30c3]) == settled["map_state"] and result[actor:actor+count*80] == after
            shutil.copyfile(save, evidence / saved_name)
            frames = {}
            dest = evidence / "round"
            dest.mkdir()
            for frame in cap["frames"]:
                path = folder / frame["file"]
                with Image.open(path) as image:
                    assert image.size == (640, 400)
                    key = sha256(image.convert("RGB").tobytes()).hexdigest()
                if key not in frames:
                    shutil.copyfile(path, dest / path.name)
                    frames[key] = "round/" + path.name
            assert len(frames) > 10
            report["rpc"] = rpc.record
            return {"before": first, "after": second, "settled": settled, **response, "save_key": save_key, "frames": frames}

        record_game(driver, emulator, install, cue, reference, output, fixture, inputs, disc=disc, cycles=60000,
                    case=case, capture=capture, saved_evidence=saved_name, rpc=rpc)
