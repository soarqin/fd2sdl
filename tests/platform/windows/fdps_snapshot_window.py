"""Check scene saves, cross-disc loads and manual slots with owned input and WGC."""
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import sys
import tempfile
import time

from PIL import Image

from fdps_intro_window import expect_desktop
from launcher_windows_test import ROOT, check_glyphs, select_path, setup_glyphs
from fd2_app_mix_capture import fact
from run_original_battle_animation import OwnedHelper, wait_ready
from run_original_comparison import Capture, driver_call, running

sys.path.insert(0, str(ROOT / "tests/fdps"))
from disc_fixture import pack
from fdps_resume_fixture import (
    PHASE_BLEND_PIXELS, PHASE_NORMAL_PIXELS, active_bytes, make_install, make_phase_saf, manual_save,
)
from fdps_save_fixture import encrypted_save


@contextmanager
def capture_series(controls, name, record, *, size=(840, 532), interval_ms=16, max_ms=8000, frame_limit=600):
    series = controls.artifacts / (name + "-series")
    helper = OwnedHelper(controls.driver,
                         [controls.driver, "capture-series", controls.process.pid, series, max_ms, interval_ms, frame_limit],
                         controls.artifacts, name + "-capture", record, max_ms=max_ms)
    try:
        child = helper.start()
        ready = wait_ready(series / "ready.json", child, controls.process)
        record["ready"] = ready
        assert ready["pid"] == controls.process.pid and ready["hwnd"]
        assert (ready["client_width"], ready["client_height"]) == size
        yield series
    finally:
        try:
            if series.is_dir():
                (series / "stop").write_text("stop\n", encoding="utf-8")
        finally:
            summary = helper.finish()

    assert summary["ok"] and summary["stop_reason"] == "stop" and summary["backend"] == "WGC-HWND-session", summary
    assert summary["pid"] == ready["pid"] and summary["hwnd"] == ready["hwnd"]
    frames = [json.loads(line) for line in (series / "frames.jsonl").read_text(encoding="utf-8").splitlines()]
    assert len(frames) == summary["frames"] and frames[0]["wgc_timestamp_100ns"] == ready["wgc_timestamp_100ns"]
    timestamps = [frame["wgc_timestamp_100ns"] for frame in frames]
    assert timestamps == sorted(set(timestamps))
    for index, frame in enumerate(frames):
        assert frame["file"] == f"frame{index:05d}.png" and frame["index"] == index
        assert frame["pid"] == ready["pid"] and frame["hwnd"] == ready["hwnd"]
    record["frames"] = frames


def wait_for_wgc_frame(directory, expected, timeout, *, after_ms=0, additional=(), stop=None):
    pixels = {image.tobytes() for image in (expected, *additional)}
    deadline = time.monotonic() + timeout
    # WGC 完成 PNG 写入后才追加索引。
    with (directory / "frames.jsonl").open("rb") as index:
        while time.monotonic() < deadline:
            if stop is not None and stop():
                return None
            offset = index.tell()
            row = index.readline()
            if not row.endswith(b"\n"):
                index.seek(offset)
                time.sleep(.02)
                continue
            frame = json.loads(row)
            if frame["arrival_tick_ms"] < after_ms:
                continue
            with Image.open(directory / frame["file"]) as shot:
                assert shot.size == expected.size, shot.size
                if shot.convert("RGB").tobytes() in pixels:
                    return frame
    return None


def verify_wait_movement(controls, font, record):
    with capture_series(controls, "movement", record) as series:
        controls.key("F6")
        delivery = controls.trace[-1]["delivery"]
        record["delivery"] = delivery
        assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
    positions = []
    record["marker_rows"] = positions
    for index, frame in enumerate(record["frames"]):
        with Image.open(series / frame["file"]) as image:
            assert image.size == (840, 532)
            # 预览的路线下沿也使用相同颜色，先核对预览文字和起点标记。
            marker = [y for y in range(240, 265) if image.getpixel((92, y))[:3] == (128, 199, 169)]
            if index == 0 or len(marker) != 3:
                check_glyphs(font, image, 44, 102, "距离 1 格")
                assert marker[:3] == [240, 241, 242], marker
                positions.append(240)
                continue
            assert marker == list(range(marker[0], marker[0] + 3)), (frame, marker)
            positions.append(marker[0])
            art = [y for y in range(224, 268) if image.getpixel((104, y))[:3] == (255, 255, 0)]
            assert art == list(range(marker[0] - 14, marker[0] + 3)), (frame, art)
            if 240 < marker[0] < 262:
                assert frame["arrival_tick_ms"] >= delivery["down_tick_ms"]
                check_glyphs(font, image, 44, 94, "行动中")
    assert positions[0] == 240 and positions[-1] == 262 and positions == sorted(positions), positions
    assert len(set(positions) - {240, 262}) >= 2, positions


def verify_phase_playback(controls, font, record):
    with capture_series(controls, "phase", record) as series:
        delivery = json.loads(driver_call(controls.driver, "click", controls.process, (74, 253)))
        record["delivery"] = delivery
        assert delivery["pid"] == controls.process.pid and (delivery["x"], delivery["y"]) == (74, 253)
        assert all(delivery[key] for key in ("move", "down", "up", "background"))
        assert int(delivery["hwnd"], 16) == int(record["ready"]["hwnd"], 16)
        time.sleep(2.5)
    frames = record["frames"]
    for sample, label, x, y in ((frames[0], "继续", 37, 248), (frames[-1], "返回", 171, 482)):
        with Image.open(series / sample["file"]) as image:
            assert image.size == (840, 532)
            check_glyphs(font, image, x, y, label)
    normal_frames, blend_frames = [], []
    for frame in frames[1:-1]:
        with Image.open(series / frame["file"]) as image:
            assert image.size == (840, 532)
            for pixels, matches in ((PHASE_NORMAL_PIXELS, normal_frames), (PHASE_BLEND_PIXELS, blend_frames)):
                if all(image.getpixel((x, y))[:3] == color for x, y, color in pixels):
                    check_glyphs(font, image, 171, 482, "Esc 完成")
                    matches.append(frame["index"])
    assert normal_frames and blend_frames and normal_frames[-1] < blend_frames[0], (normal_frames, blend_frames)
    record.update(normal_frames=normal_frames, blend_frames=blend_frames)


def run(app, driver, artifacts):
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="snapshot-", dir=artifacts)).resolve(strict=True)
    assert work.parent == artifacts
    install, cd1, cd2 = (work / name for name in ("install", "cd1", "cd2"))
    for directory in (install, cd1, cd2):
        directory.mkdir()
    make_install(install, stage18_detail=(52, 16), movement_costs=True)
    cd1_path = cd1 / "PACK.VFS"
    cd1_pack = pack(b"1")
    cd1_path.write_bytes(cd1_pack)
    pending_pack = cd2 / "PACK.VFS"
    pending_pack.write_bytes(cd1_pack)
    cd2_pack = pack(b"2")
    replacement = work / "replacement CD2"
    replacement.mkdir()
    (replacement / "PACK.VFS").write_bytes(cd2_pack)

    manual_start, slot_size, slot_written = 0x312B, 0xA28, 0xA0A
    manual = manual_save(((17, 1), (18, 2), (0xFF, 0xFF)))

    def snapshot(stage, units, cursor):
        plain = active_bytes(stage, units, 1)
        plain[0x30C8:0x30CA] = bytes(cursor)
        plain[manual_start:0x59C7] = manual[manual_start:0x59C7]
        deployed = ((4, 1, 0, 2, 7), (1, 0, 0, 0, 9), (2, 0, 0, 2, 10), (1, 1, 0, 0, 11)) if stage == 17 else (
            (22, 9, 0, 2, 12), (2, 2, 0, 0, 13), (46, 12, 1, 0, 31), (51, 15, 0, 0, 36))
        for index in range(units):
            start = 0x12A3 + index * 0x50
            if index < len(deployed):
                x, y, flags, side, icon = deployed[index]
                plain[start:start + 2] = bytes((x, y))
                plain[start + 5:start + 8] = bytes((flags, side, icon))
                plain[start + 0x20] = 0
                plain[start + 0x26] = 0
                plain[start + 0x3B] = 3 if stage == 17 else 6
            else:
                plain[start:start + 2] = b"\xff\xff"
                plain[start + 5] |= 1
        return plain

    stage17 = encrypted_save(snapshot(17, 4, (4, 1)))[0]
    moved17 = encrypted_save(snapshot(17, 4, (3, 2)))[0]
    acted17_plain = snapshot(17, 4, (4, 1))
    acted17_plain[0x12A3 + 5] |= 0x80
    acted17 = encrypted_save(acted17_plain)[0]
    stage18_plain = snapshot(18, 67, (22, 9))
    stage18_plain[0x30C3] = 6
    stage18 = encrypted_save(stage18_plain)[0]
    stage18_route_origin = bytearray(stage18_plain)
    stage18_route_origin[0x30C8:0x30CA] = bytes((2, 2))
    stage18_route_origin = encrypted_save(stage18_route_origin)[0]
    modified = bytearray(stage18_plain)
    modified[manual_start + 0xA00] = 18
    modified[manual_start + 7] = 29
    changed_slot1 = encrypted_save(modified)[0]
    third_slot = manual_start + 2 * slot_size
    modified[third_slot:third_slot + slot_written] = stage18_plain[manual_start:manual_start + slot_written]
    copied_slot3 = encrypted_save(modified)[0]
    save = work / "working.sav"
    save.write_bytes(stage17)
    config = work / "snapshot.cfg"
    config.write_text("[paths]\ngame_dir=install\ncd1_dir=cd1\ncd2_dir=cd2\nsave_path=unused.sav\n", encoding="utf-8")

    def sources():
        paths = [config, *install.glob("*"), cd1_path, pending_pack, replacement / "PACK.VFS"]
        return {path.relative_to(work).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest() for path in paths}

    before = sources()
    report = {"exe": fact(app), "sources": before, "processes": [], "checkpoints": [],
              "picker_input": [], "grid_input": [], "passed": False}
    env = {key: value for key, value in os.environ.items() if not key.startswith("FDPSSDL_APP_PCM_CAPTURE_")}
    env.update(FDPSSDL_SAVE_PATH=str(save), SDL_AUDIO_DRIVER="dummy", FDPSSDL_TEST_AUDIO_QUIET="1",
               SDL_PREFERRED_LOCALES="zh_CN")
    font = setup_glyphs()
    try:
        with running([str(app), "--config", str(config)], work, env, work / "fdpssdl.log",
                     driver, report["processes"]) as process:
            controls = Capture(driver, process, work, startup_skip=False)

            def click(x, y):
                delivery = json.loads(driver_call(driver, "click", process, (x, y)))
                report["grid_input"].append(delivery)
                assert delivery["pid"] == process.pid and (delivery["x"], delivery["y"]) == (x, y)
                assert all(delivery[key] for key in ("hwnd", "move", "down", "up", "background"))

            def expect(name, *labels, grid_cursor=None, markers=(), bars=(), preview=None, grid_art=(), edges=()):
                frame = work / f"{name}.bmp"
                expect_desktop(driver, process, frame, font, report["checkpoints"], *labels)
                if grid_cursor is not None or markers or bars or preview is not None or grid_art or edges:
                    with Image.open(frame) as image:
                        if grid_cursor is not None:
                            column, row = grid_cursor
                            assert image.getpixel((45 + column * 22, 232 + row * 22))[:3] == (238, 195, 118)
                        for column, row, color in markers:
                            assert image.getpixel((48 + column * 22, 241 + row * 22))[:3] == color
                        for column, row, color in bars:
                            assert image.getpixel((55 + column * 22, 227 + row * 22))[:3] == color
                        for column, row, color in edges:
                            actual = image.getpixel((55 + column * 22, 244 + row * 22))[:3]
                            assert actual == color, (name, column, row, actual, color)
                        if preview is not None:
                            pixels = tuple(image.getpixel((x, 164))[:3] for x in (466, 482, 498))
                            assert pixels == preview, (name, pixels, preview)
                        for column, row, left, right in grid_art:
                            pixels = tuple(image.getpixel((x + column * 22, 233 + row * 22))[:3]
                                           for x in (48, 60))
                            assert pixels == (left, right), (name, column, row, pixels, left, right)
                report["checkpoints"][-1].update(grid_cursor=grid_cursor, markers=markers, bars=bars,
                                                preview=preview, grid_art=grid_art, edges=edges)

            mint, alert, empty = (128, 199, 169), (246, 169, 128), (49, 66, 70)
            muted = (174, 187, 180)
            panel, opaque_zero = (35, 44, 51), (16, 32, 48)
            gold, yellow, cyan = (238, 195, 118), (255, 255, 0), (0, 255, 255)
            red_tile = (opaque_zero, panel, (255, 0, 0))
            blue_tile = (opaque_zero, panel, (0, 0, 255))
            green_tile = (opaque_zero, panel, (0, 255, 0))
            blank_tile = (panel,) * 3

            initial = ((44, 148, "尚未读取存档"), (694, 148, "CD1"))
            stage17_view = ((44, 148, "关卡 17"), (184, 148, "回合 5"), (324, 148, "单位 4"), (694, 148, "CD1"))
            old_state = (*stage17_view, (44, 190, "光标 (3, 2)"))

            expect("menu", (37, 204, "存档"), (37, 248, "继续"))
            click(74, 253)
            expect("continue-cd1", *stage17_view, (44, 190, "光标 (4, 1)"), (37, 482, "存档"), grid_cursor=(4, 1))
            assert save.read_bytes() == stage17
            controls.key("ESC")
            controls.key("ESC")
            controls.key("ENTER")
            expect("unloaded", *initial, (37, 426, "0 活动快照"), (171, 426, "1 手工槽"),
                   (305, 426, "2 手工槽"), (439, 426, "3 手工槽"))
            controls.key("ENTER")
            expect("initial-confirm", *initial, (44, 282, "目标关卡 17  回合 5"), (44, 314, "需要 CD1"),
                   (37, 482, "确认读取"))
            controls.key("ENTER")
            expect("loaded-cd1", *stage17_view, (44, 190, "光标 (4, 1)"), (44, 350, "已读取活动快照"))
            controls.key("RIGHT")
            expect("cursor-bound", *stage17_view, (44, 190, "光标 (4, 1)"), (439, 482, "F4 战场状态"))
            controls.key("F4")
            expect("scene-opened", *stage17_view, (44, 190, "光标 (4, 1)"), (37, 482, "存档"),
                   (324, 190, "DTL 5 x 4  (0, 0)"), (694, 190, "0x00"),
                   (520, 448, "单位 0  SIDE 2  ICON 7"), grid_cursor=(4, 1), markers=((4, 1, mint), (1, 0, alert)),
                   grid_art=((0, 0, opaque_zero, red_tile[2]), (1, 0, opaque_zero, cyan), (4, 1, gold, cyan)))
            controls.key("PAGEDOWN")
            expect("next-actor-wrap", (44, 190, "光标 (1, 0)"), (44, 448, "MPL 0=0"), (694, 169, "ATR 0x00"),
                   (520, 448, "单位 1  SIDE 0  ICON 9"), grid_cursor=(1, 0), markers=((1, 0, alert),), preview=red_tile)
            click(306, 490)
            expect("route-origin", (44, 102, "距离 0 格   MOV 0/3"), (44, 190, "光标 (1, 0)"), (171, 482, "取消预览"),
                   grid_cursor=(1, 0), bars=((1, 0, mint),),
                   edges=((1, 0, mint), (2, 2, mint), (2, 0, empty), (3, 0, empty), (0, 3, empty),
                          (0, 2, empty), (1, 1, muted), (2, 1, alert)))
            controls.key("RIGHT")
            controls.key("F6")
            expect("route-blocked", (44, 102, "无可用路线"), (44, 190, "光标 (2, 0)"),
                   (520, 448, "单位 2  SIDE 2  ICON 10"), grid_cursor=(2, 0), bars=((1, 0, empty),),
                   edges=((1, 0, mint), (2, 0, gold)))
            controls.key("RIGHT")
            expect("route-outside", (44, 102, "请选择战场内目标"), (44, 190, "光标 (3, 0)"), grid_cursor=(3, 0),
                   bars=((3, 0, gold),), edges=((1, 0, mint), (3, 0, gold)),
                   preview=blank_tile, grid_art=((0, 0, opaque_zero, red_tile[2]), (3, 0, gold, gold)))
            click(77, 257)
            expect("route-transit-only", (44, 102, "仅可经过"), (44, 190, "光标 (1, 1)"), grid_cursor=(1, 1),
                   bars=((1, 0, empty),), edges=((1, 1, muted), (2, 1, alert)))
            click(99, 257)
            expect("route-control-stop", (44, 102, "距离 2 格   MOV 3/3   须停留"),
                   (44, 190, "光标 (2, 1)"), grid_cursor=(2, 1),
                   bars=((1, 0, mint), (1, 1, mint), (2, 1, mint), (2, 0, empty)), edges=((2, 1, alert),))
            click(55, 279)
            expect("route-over-budget", (44, 102, "无可用路线"), (44, 190, "光标 (0, 2)"), grid_cursor=(0, 2),
                   edges=((0, 2, gold), (1, 2, mint)))
            controls.key("ESC")
            expect("route-canceled", (44, 190, "光标 (1, 0)"), (305, 482, "路线预览"),
                   (520, 448, "单位 1  SIDE 0  ICON 9"), grid_cursor=(1, 0), bars=((3, 0, empty),), preview=red_tile,
                   edges=((1, 0, gold), (2, 2, empty)))
            click(99, 235)
            controls.key("SPACE")
            controls.key("DOWN")
            expect("wait-target", (44, 102, "距离 1 格   MOV 2/3   须停留"),
                   (305, 482, "F6 到目标待机"), grid_cursor=(2, 1), markers=((2, 0, mint),))
            report["wait_movement"] = {}
            verify_wait_movement(controls, font, report["wait_movement"])
            acted_state = (*stage17_view, (44, 190, "光标 (2, 1)"))
            expect("wait-committed", *acted_state, (44, 94, "已待机"), (520, 169, "已行动"),
                   (520, 448, "单位 2  SIDE 2  ICON 10"), grid_cursor=(2, 1), markers=((2, 1, mint),))
            controls.key("ENTER")
            expect("wait-save-disabled", *acted_state, (44, 231, "单位已行动，暂无法保存"))
            click(207, 489)
            assert save.read_bytes() == stage17
            click(74, 489)
            controls.key("ENTER")
            expect("wait-reloaded", (44, 190, "光标 (4, 1)"), (44, 94, "已读取活动快照"),
                   grid_cursor=(4, 1), markers=((2, 0, mint),))
            click(121, 279)
            expect("cursor-moved", *old_state, (37, 482, "存档"), grid_cursor=(3, 2))
            click(65, 235)
            expect("grid-gap-ignored", *old_state, grid_cursor=(3, 2))
            assert save.read_bytes() == stage17

            controls.key("ENTER")
            expect("scene-save-opened", *old_state, (37, 482, "读取"), (171, 482, "保存"))
            controls.key("1")
            controls.key("LEFT")
            controls.key("TAB")
            controls.key("ENTER")
            expect("saved", *old_state, (44, 350, "已保存活动快照"))
            assert save.read_bytes() == moved17
            assert save.with_suffix(".sav.lock").read_bytes() == b""

            save.write_bytes(b"truncated test save")
            controls.key("ENTER")
            expect("save-rejected", *old_state, (44, 350, "无法保存存档"), (44, 380, "FDE.SAV expected 22987 bytes"))
            assert save.read_bytes() == b"truncated test save"
            controls.key("TAB")
            controls.key("TAB")
            controls.key("ENTER")
            expect("load-rejected", *old_state, (44, 350, "无法读取存档"))

            save.write_bytes(acted17)
            for key in ("ENTER", "ENTER"):
                controls.key(key)
            expect("acted-unit", *stage17_view, (44, 190, "光标 (4, 1)"), (520, 169, "已行动"))
            for key in ("PAGEDOWN", "SPACE"):
                controls.key(key)
            click(99, 257)
            controls.key("ENTER")
            route_save_state = (*stage17_view, (44, 190, "光标 (1, 0)"))
            expect("acted-save-disabled", *route_save_state, (44, 231, "单位已行动，暂无法保存"))
            click(207, 489)
            assert save.read_bytes() == acted17
            controls.key("TAB")
            controls.key("TAB")

            save.write_bytes(stage18)
            controls.key("ENTER")
            target18 = (44, 282, "目标关卡 18  回合 6")
            expect("switch-pending", *route_save_state, target18, (44, 314, "需要 CD2"))
            controls.key("ESC")
            expect("switch-canceled", *route_save_state, (44, 231, "单位已行动，暂无法保存"),
                   (44, 350, "已取消读取"))
            assert save.read_bytes() == stage18
            controls.key("ESC")
            stage17_route = (*stage17_view, (44, 102, "距离 2 格   MOV 3/3   须停留"),
                             (44, 190, "光标 (2, 1)"), (171, 482, "取消预览"))
            expect("scene-after-cancel", *stage17_route, grid_cursor=(2, 1),
                   bars=((1, 0, mint), (1, 1, mint), (2, 1, mint)))

            controls.key("ENTER")
            controls.key("ENTER")
            controls.key("ENTER")
            expect("wrong-disc", *route_save_state, target18, (44, 314, "需要 CD2"), (44, 350, "无法读取存档"),
                   (44, 380, "CD2 PACK.VFS disc number does not match"), (439, 482, "F5 选盘目录"))
            for key in ("ESC", "ESC"):
                controls.key(key)
            expect("scene-after-failed-load", *stage17_route, grid_cursor=(2, 1), edges=((2, 1, alert),))
            for key in ("ENTER", "ENTER", "ENTER"):
                controls.key(key)
            controls.key("F5")
            select_path(process, report["picker_input"])
            expect("picker-canceled", *route_save_state, target18, (44, 314, "需要 CD2"), (37, 482, "确认读取"))
            controls.key("F5")
            select_path(process, report["picker_input"], cd1)
            expect("picked-wrong-disc", *route_save_state, target18, (44, 314, "需要 CD2"),
                   (44, 380, "CD2 PACK.VFS disc number does not match"))
            controls.key("F5")
            select_path(process, report["picker_input"], replacement)
            cd2_active = ((44, 148, "关卡 18"), (324, 148, "单位 67"), (44, 190, "光标 (22, 9)"), (694, 148, "CD2"))
            expect("scene-after-load", *cd2_active, (44, 94, "已读取活动快照"), (184, 148, "回合 6"),
                   (37, 482, "存档"), (324, 190, "DTL 52 x 16  (5, 4)"),
                   (520, 448, "单位 0  SIDE 2  ICON 12"), grid_cursor=(17, 5), markers=((17, 5, mint),),
                   preview=blank_tile, grid_art=((0, 0, empty, empty), (17, 5, gold, yellow)))
            assert save.read_bytes() == stage18
            controls.key("SPACE")
            expect("cd2-outside-origin", *cd2_active, (171, 482, "返回"), edges=((17, 5, gold),))
            controls.key("PAGEUP")
            controls.key("SPACE")
            expect("cd2-route-origin", (44, 190, "光标 (2, 2)"), (44, 102, "距离 0 格   MOV 0/6"),
                   edges=((2, 2, mint), (0, 0, mint), (3, 0, empty), (0, 3, empty)))
            click(781, 433)
            expect("cd2-route-target", (44, 102, "请选择战场内目标"), (44, 190, "光标 (33, 9)"),
                   (324, 190, "DTL 52 x 16  (16, 4)"), grid_cursor=(17, 5), edges=((17, 5, gold),))
            controls.key("ENTER")
            expect("cd2-route-paused-before-save", (44, 190, "光标 (2, 2)"), (171, 482, "保存"))
            controls.key("TAB")
            controls.key("ENTER")
            expect("cd2-route-saved-origin", (44, 190, "光标 (2, 2)"), (44, 350, "已保存活动快照"))
            assert save.read_bytes() == stage18_route_origin
            controls.key("ESC")
            expect("cd2-route-after-saving", (44, 102, "请选择战场内目标"), (44, 190, "光标 (33, 9)"),
                   (171, 482, "取消预览"), grid_cursor=(17, 5))
            controls.key("ESC")
            controls.key("PAGEDOWN")
            controls.key("ENTER")
            controls.key("TAB")
            controls.key("ENTER")
            expect("cd2-route-save", *cd2_active, (44, 350, "已保存活动快照"))
            assert save.read_bytes() == stage18
            controls.key("ESC")
            controls.key("RIGHT")
            controls.key("DOWN")
            expect("scroll-grid", (44, 190, "光标 (23, 10)"), (324, 190, "DTL 52 x 16  (6, 5)"), grid_cursor=(17, 5))
            controls.key("LEFT")
            controls.key("UP")
            expect("return-grid", *cd2_active, (324, 190, "DTL 52 x 16  (5, 4)"), grid_cursor=(17, 5))
            controls.key("PAGEDOWN")
            expect("next-actor-scroll", (44, 190, "光标 (51, 15)"), (324, 190, "DTL 52 x 16  (18, 6)"),
                   (694, 190, "0x37"), (520, 448, "单位 3  SIDE 0  ICON 36"),
                   grid_cursor=(33, 9), markers=((33, 9, alert), (28, 6, empty)),
                   grid_art=((33, 9, gold, yellow), (28, 6, empty, empty)))
            controls.key("PAGEUP")
            expect("previous-actor", *cd2_active, (520, 448, "单位 0  SIDE 2  ICON 12"))
            controls.key("PAGEUP")
            expect("restored-tile", (44, 190, "光标 (2, 2)"), (694, 169, "ATR 0x40"), (694, 190, "0x00"),
                   (44, 448, "MPL 0=2"),
                   (520, 448, "单位 1  SIDE 0  ICON 13"), grid_cursor=(2, 2), markers=((2, 2, alert),),
                   preview=green_tile, grid_art=((2, 2, opaque_zero, cyan),))
            click(55, 235)
            expect("tile-layers", (44, 190, "光标 (0, 0)"), (694, 190, "0xFF"), (44, 448, "MPL 0=0 1=0"),
                   grid_cursor=(0, 0), preview=blue_tile, grid_art=((0, 0, opaque_zero, blue_tile[2]),))
            controls.key("PAGEDOWN")
            controls.key("PAGEDOWN")
            controls.key("ESC")
            expect("load-page-after-scene", *cd2_active, (171, 426, "1 手工槽"))
            assert save.read_bytes() == stage18

            controls.key("1")
            controls.key("TAB")
            controls.key("ENTER")
            assert save.read_bytes() == stage18
            controls.key("1")
            controls.key("ENTER")
            expect("manual-pending", *cd2_active, (44, 314, "需要 CD1"))
            controls.key("ESC")
            expect("manual-canceled", *cd2_active, (44, 350, "已取消读取"))

            controls.key("ENTER")
            controls.key("2")
            save.write_bytes(changed_slot1)
            cd1_path.write_bytes(cd2_pack)
            controls.key("ENTER")
            expect("manual-wrong-disc", *cd2_active, (44, 314, "需要 CD1"),
                   (44, 380, "CD1 PACK.VFS disc number does not match"))
            cd1_path.write_bytes(cd1_pack)
            controls.key("F5")
            select_path(process, report["picker_input"], cd1)
            cd1_manual = ((44, 148, "关卡 17"), (184, 148, "角色 1"), (694, 148, "CD1"))
            first_slot = (*cd1_manual, (44, 190, "来源手工槽 1"))
            expect("manual-retried", *first_slot, (44, 350, "已读取手工槽"))
            assert save.read_bytes() == changed_slot1

            controls.key("3")
            controls.key("ENTER")
            expect("empty-slot", *first_slot, (44, 380, "Manual slot 3 is empty"))
            controls.key("TAB")
            controls.key("ENTER")
            expect("copied-slot", *first_slot, (44, 350, "已保存手工槽"))
            assert save.read_bytes() == copied_slot3
            controls.key("0")
            controls.key("TAB")
            controls.key("ENTER")
            assert save.read_bytes() == copied_slot3

            controls.key("3")
            controls.key("ENTER")
            controls.key("ENTER")
            expect("copied-slot-readback", *cd1_manual, (44, 190, "来源手工槽 3"))
            controls.key("2")
            controls.key("ENTER")
            controls.key("ENTER")
            expect("second-slot", (44, 148, "关卡 18"), (184, 148, "角色 2"), (694, 148, "CD2"),
                   (44, 190, "来源手工槽 2"))
            assert save.read_bytes() == copied_slot3
            controls.key("ESC")
            expect("return-to-menu", (37, 204, "存档"), (478, 198, "PACK.VFS 已验证"))
            controls.key("ENTER")
            expect("reopened", *initial)
            controls.key("ESC")

            preserved = save.with_name("saved-copy.sav")
            save.rename(preserved)
            controls.key("DOWN")
            controls.key("ENTER")
            expect("continue-missing", *initial, (44, 350, "无法读取存档"), (37, 482, "读取"), (171, 482, "返回"))
            assert not save.exists()
            controls.key("TAB")
            controls.key("ENTER")
            expect("continue-returned", (37, 248, "继续"), (478, 198, "PACK.VFS 已验证"))

            save.write_bytes(stage18)
            controls.key("ENTER")
            expect("continue-pending", *initial, (44, 314, "需要 CD2"), (37, 482, "确认读取"), (171, 482, "取消"))
            controls.key("ESC")
            expect("continue-canceled", (37, 248, "继续"), (478, 198, "PACK.VFS 已验证"))
            assert save.read_bytes() == stage18

            controls.key("ENTER")
            controls.key("ENTER")
            expect("continue-wrong-disc", *initial, (44, 314, "需要 CD2"),
                   (44, 380, "CD2 PACK.VFS disc number does not match"), (439, 482, "F5 选盘目录"))
            controls.key("F5")
            select_path(process, report["picker_input"], replacement)
            expect("continue-cd2", *cd2_active, (44, 94, "已读取活动快照"), (37, 482, "存档"), grid_cursor=(17, 5))
            assert save.read_bytes() == stage18 and preserved.read_bytes() == copied_slot3

            controls.key("ESC")
            controls.key("ESC")
            controls.key("DOWN")
            controls.key("ENTER")
            expect("continue-configured-disc", *initial, (44, 314, "需要 CD2"))
            controls.key("ESC")
            click(70, 300)
            assert process.wait(timeout=5) == 0
            assert sources() == before
            assert not (work / "unused.sav").exists()
            report["saved_sha256"] = hashlib.sha256(moved17).hexdigest()
            report["copied_slot_sha256"] = hashlib.sha256(copied_slot3).hexdigest()

        phase_config = work / "phase.cfg"
        phase_config.write_text(config.read_text(encoding="utf-8").replace("game_dir=install", "game_dir=phase"),
                                encoding="utf-8")
        phase_install = work / "phase"
        phase_install.mkdir()
        make_install(phase_install, extra_misc={"PLYPHASE.SAF": make_phase_saf()})
        phase_archive = phase_install / "MISC.VFS"
        report["phase_archive"] = fact(phase_archive)
        save.write_bytes(stage17)
        with running([str(app), "--config", str(phase_config)], work, env, work / "phase.log",
                     driver, report["processes"]) as process:
            controls = Capture(driver, process, work, startup_skip=False)
            expect_desktop(driver, process, work / "phase-menu.png", font, report["checkpoints"], (37, 248, "继续"))
            report["phase"] = {}
            verify_phase_playback(controls, font, report["phase"])
            expect_desktop(driver, process, work / "phase-scene.png", font, report["checkpoints"],
                           (44, 148, "关卡 17"), (44, 190, "光标 (4, 1)"), (171, 482, "返回"))
            controls.key("ESC")
            controls.key("ESC")
            controls.key("ESC")
            assert process.wait(timeout=5) == 0
        assert save.read_bytes() == stage17 and fact(phase_archive) == report["phase_archive"]
        report["passed"] = True
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
