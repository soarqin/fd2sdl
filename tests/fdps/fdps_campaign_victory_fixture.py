"""Check authored victory graphs with a two-disc synthetic campaign."""
from array import array
from itertools import groupby
import os
from pathlib import Path
from shutil import copyfile
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import time
import wave

from fdps_campaign_handoff_fixture import (
    ACTORS, FINAL_FUNDS, FUNDS, NEXT, PRESET, ROOT, ROSTER, START, UNIT_SIZE, make_handoff_fixture,
)
from fd2_app_mix_capture import fact
from fdps_battle_music_fixture import (
    CD1_BATTLE_TONE, CD2_BATTLE_TONE, LOOP_FRAMES, MENU_TONE, SAMPLE_RATE, WINDOW,
    finish_music_capture, make_battle_tracks,
)
from fdps_campaign_fixture import MOVIE_SECONDS, STAGE17, STAGE18, make_movie
from fdps_resume_fixture import (
    DIALOGUE_INK, DIALOGUE_PANEL, make_phase_saf, make_target_install, spell_learning_tables, text_table,
)
from fdps_save_fixture import encrypted_save

MISSING_CLIP = "Cannot load WINFX.SAF from MISC.VFS"
MISSING_ENDING = "Cannot read CD1 END.VID / END.AUD"
MISSING_SPELL_TABLE = "Missing or invalid MAGICDAT.DAT in MISC.VFS"
RULE_REPAIR = "repair/MISC-with-spells.VFS"
EARLY_AUDIO = "repair/end-cd1.aud"
EARLY_ENDING_LEVEL = 112
VICTORY_CAPTURE_MS = 60000
VICTORY_FUNDS = FINAL_FUNDS + 11 + 22
VICTORY_STEPS = """
[victory.17.1]
funds_delta = 11
next = 2

[victory.17.2]
if_unit_alive = 2
next = 3
otherwise = 4

[victory.17.3]
funds_delta = 999

[victory.17.4]
animation = WINFX.SAF
next = 5
skip = 6

[victory.17.5]
dialogue = ROUND.TXT

[victory.17.6]
award_item = 0, 0
next = 7
otherwise = 8

[victory.17.7]
dialogue = ROUND.TXT
fragment = 1
next = 9

[victory.17.8]
funds_delta = 777

[victory.17.9]
funds_delta = 22

[outro.17]
dialogue = ROUND.TXT

[victory.18.1]
dialogue = ROUND.TXT
fragment = 1
"""


def with_victory_routes(text):
    text = text.replace(f"next_save = ../{NEXT}", "route = victory", 1)
    for step, action, target in ((3, "funds_delta = 999", 11), (5, "dialogue = ROUND.TXT", 11),
                                 (8, "funds_delta = 777", 12), (9, "funds_delta = 22", 10)):
        section = f"[victory.17.{step}]\n{action}\n"
        text = text.replace(section, f"{section}next = {target}\n", 1)
    return text + f"""
[victory.17.10]
next_save = ../{NEXT}

[victory.17.11]
ending = END

[victory.17.12]
next_save = ../presets/../{NEXT}
"""


def make_early_ending(work):
    make_movie(work / "install/cd1/END.VID", work / EARLY_AUDIO, ((0, 0, 63),), EARLY_ENDING_LEVEL)


def make_victory_fixture(work, *, routes=False):
    config, save, handoff = make_handoff_fixture(work)
    preset = work / PRESET
    text = preset.read_text(encoding="utf-8")
    text = text.replace("victory = turn 4", "victory = reach 2,1") + VICTORY_STEPS
    preset.write_text(with_victory_routes(text) if routes else text, encoding="utf-8")
    repair = work / "repair"
    repair.mkdir()
    make_target_install(repair, with_round_events=True, extra_misc={"WINFX.SAF": make_phase_saf()})
    if routes:
        make_early_ending(work)

    # The XOR is symmetric. Recompute the checksum after editing the decoded payload.
    expected = bytearray(encrypted_save(handoff)[0])
    struct.pack_into("<I", expected, FUNDS, VICTORY_FUNDS)
    for unit in (ROSTER + 2 * UNIT_SIZE, ACTORS + 2 * UNIT_SIZE):
        expected[unit + 0x0E:unit + 0x10] = bytes((0, 0))
    return config, save, encrypted_save(expected)[0]


def make_victory_window_fixture(work, ffmpeg):
    config, save, expected = make_victory_fixture(work, routes=True)
    preset = work / PRESET
    text = preset.read_text(encoding="utf-8").replace(
        "[battle.18]\n",
        "[battle.18]\nspell.1 = -1, 0, table, 1, 12\n"
        "dialogue = ARRIVAL.TXT\nnumber = 1\ndigits = 2,1,3,4,5,6,7,8,9,10,11\nspeaker.42 = 2\n",
        1,
    )
    with TemporaryDirectory(dir=work) as folder:
        complete = Path(folder)
        make_target_install(
            complete, with_round_events=True, extra_field={"ARRIVAL.TXT": text_table((-17, 42, -6, -1))},
            extra_misc={"WINFX.SAF": make_phase_saf(), "MAGICDAT.DAT": spell_learning_tables(21)["MAGICDAT.DAT"]},
        )
        copyfile(complete / "MISC.VFS", work / RULE_REPAIR)
        copyfile(complete / "FIELD.VFS", work / "install/FIELD.VFS")
    if ffmpeg:
        make_battle_tracks(ffmpeg, work / "install/cd1", work / "install/cd2")
        for stage in (17, 18):
            section = f"[battle.{stage}]\n"
            text = text.replace(section, section + "track = 3\n", 1)
    preset.write_text(text, encoding="utf-8")
    repaired = work / "install/MISC.VFS"
    sources = sorted(path for path in work.rglob("*") if path.is_file() and path not in (save, repaired))
    return config, save, expected, sources


def check_victory_window(key, click, expect, capture, save, expected, report, *, start_music=None):
    bundle = save.parent
    repair = bundle / "repair/MISC.VFS"
    installed = bundle / "install/MISC.VFS"
    report["missing_clip_archive"] = fact(installed)
    original_save = save.read_bytes()
    start_save = (bundle / START).read_bytes()
    dialogue = (305, 482, "过关对白")
    arrival_dialogue = ((305, 482, "入场对白"), (76, 312, "说话单位 2"))
    fragment0 = ((44, 340, DIALOGUE_INK), (46, 340, DIALOGUE_PANEL))
    fragment1 = ((44, 340, DIALOGUE_PANEL), (46, 340, DIALOGUE_INK))
    menu = ((37, 248, "新游戏"),)
    if start_music:
        menu += ((350, 230, "CD1 02 播放中"),)
    scene = (305, 482, "路线预览")
    animation = (305, 482, "过关演出")
    clip_pixels = ((268, 232, (0, 255, 0)),)
    ending_label = (37, 482, "Esc 跳过")

    def continue_capture():
        if start_music:
            time.sleep(0.55)

    def reach_victory():
        key("SPACE")
        key("DOWN")
        click(352, 486)

    expect("menu", *menu)
    mix = start_music() if start_music else None
    click(74, 253)
    expect("start", *STAGE17, scene)
    reach_victory()
    retry = (*STAGE17, (44, 94, "过关演出暂停"), (44, 114, MISSING_CLIP), (439, 482, "F8 继续过关"))
    expect("missing-clip", *retry)
    click(74, 489)
    expect("save-blocked", *retry)
    assert save.read_bytes() == original_save
    copyfile(repair, installed)
    report["repaired_archive"] = fact(installed)
    assert report["repaired_archive"]["sha256"] == fact(repair)["sha256"]

    with capture("victory-clip", label="过关演出", pixels=clip_pixels):
        click(489, 486)
        expect("clip", *STAGE17, animation, pixels=clip_pixels)
        key("ESC", fast=True)
    expect("reward-dialogue", *STAGE17, dialogue, pixels=fragment1)
    key("ENTER")
    expect("outro", *STAGE17, dialogue, (37, 482, "继续过关"), pixels=fragment0)
    key("ENTER")
    pending = (*STAGE17, (44, 282, "目标关卡 18  回合 1"), (44, 314, "需要 CD2"))
    expect("swap", *pending)
    key("ESC")
    expect("canceled", *STAGE17, (44, 94, "已取消交接"), (439, 482, "F8 继续过关"))
    continue_capture()
    click(489, 486)
    expect("swap-retried", *pending)
    assert save.read_bytes() == original_save
    key("ENTER")
    expect("swap-missing-rule-table", *pending, (44, 350, "无法进入下一关"), (44, 380, MISSING_SPELL_TABLE))
    assert save.read_bytes() == original_save
    key("ESC")
    expect("swap-rule-rejected-canceled", *STAGE17, (44, 94, "已取消交接"), (44, 190, "光标 (0, 1)"),
           (439, 482, "F8 继续过关"))
    copyfile(bundle / RULE_REPAIR, installed)
    report["repaired_rules"] = fact(installed)
    assert report["repaired_rules"]["sha256"] == fact(bundle / RULE_REPAIR)["sha256"]
    click(489, 486)
    expect("swap-rules-repaired", *pending)
    key("ENTER")
    expect("funds", (44, 106, "关卡 18"), (240, 106, "CD2"), (552, 106, f"资金 {VICTORY_FUNDS}"))
    continue_capture()
    key("ESC")
    expect("arrival-bound-dialogue", *STAGE18, *arrival_dialogue, pixels=fragment0)
    key("ENTER")
    expect("arrival", *STAGE18, scene, (44, 190, "光标 (2, 2)"))
    key("ENTER")
    click(207, 489)
    expect("saved", *STAGE18, (44, 350, "已保存活动快照"))
    saved = save.read_bytes()
    assert saved == expected
    report["cd2_written"] = fact(save)

    # 仅替换本用例的可写副本，用正式的战场读档入口切回另一张盘。
    save.write_bytes(start_save)
    click(74, 489)
    reverse = (*STAGE18, (44, 282, "目标关卡 17  回合 3"), (44, 314, "需要 CD1"))
    expect("reload-cd1-pending", *reverse)
    key("ESC")
    expect("reload-cd1-canceled", *STAGE18, (44, 350, "已取消读取"))
    click(74, 489)
    expect("reload-cd1-retried", *reverse)
    key("ENTER")
    expect("restored-cd1", *STAGE17, scene, (44, 190, "光标 (0, 0)"), (610, 169, "HP 357"))
    assert save.read_bytes() == start_save
    continue_capture()
    save.write_bytes(saved)
    copyfile(repair, installed)
    key("ENTER")
    click(74, 489)
    expect("reload-cd2-pending", *pending)
    key("ENTER")
    expect("reload-cd2-missing-rule-table", *pending, (44, 350, "无法读取存档"), (44, 380, MISSING_SPELL_TABLE))
    assert save.read_bytes() == saved
    copyfile(bundle / RULE_REPAIR, installed)
    key("ENTER")
    expect("restored-bound-dialogue", *STAGE18, *arrival_dialogue, pixels=fragment0)
    key("ENTER")
    expect("restored-cd2", *STAGE18, scene, (44, 190, "光标 (2, 2)"))
    assert save.read_bytes() == saved
    continue_capture()

    key("SPACE")
    key("UP")
    click(352, 486)
    expect("last-dialogue", *STAGE18, dialogue, pixels=fragment1)
    with capture("victory-ending"):
        click(207, 489)
        expect("ending-first", ending_label, pixels=((420, 264, (255, 0, 0)),))
        expect("ending-last", ending_label, pixels=((420, 264, (0, 255, 0)),))
    expect("ending-menu", *menu)
    assert save.read_bytes() == saved
    continue_capture()

    click(74, 253)
    expect("early-start", *STAGE17, scene)
    with capture("victory-natural"):
        reach_victory()
        expect("early-clip", *STAGE17, animation, pixels=clip_pixels)
        expect("early-dialogue", *STAGE17, dialogue, pixels=fragment0)
    key("ENTER")
    expect("early-outro", *STAGE17, dialogue, (37, 482, "继续过关"), pixels=fragment0)
    key("ENTER")
    expect("early-ending-missing", *STAGE17, (44, 94, "无法播放过场"), (44, 114, MISSING_ENDING),
           (439, 482, "F8 继续过关"))
    copyfile(bundle / EARLY_AUDIO, bundle / "install/cd1/END.AUD")
    with capture("victory-early-ending"):
        click(489, 486)
        expect("early-ending", ending_label, pixels=((420, 264, (0, 0, 255)),))
        continue_capture()
        key("ESC", fast=True)
    expect("early-ending-menu", *menu)
    assert save.read_bytes() == saved
    report["save"] = fact(save)
    return mix


def check_victory_music(mix, process):
    result = finish_music_capture(
        mix, process, [MENU_TONE, CD1_BATTLE_TONE, 0, CD2_BATTLE_TONE, CD1_BATTLE_TONE,
                       CD2_BATTLE_TONE, 0, MENU_TONE, CD1_BATTLE_TONE, 0, MENU_TONE],
    )
    assert result["tone_runs"][1]["verified_loop_frames"] >= LOOP_FRAMES, result["tone_runs"]
    with wave.open(str(mix.wav), "rb") as wav:
        samples = array("h", wav.readframes(wav.getnframes()))
    if sys.byteorder != "little":
        samples.byteswap()
    cd2, cd1 = (144 - 128) * 256, (EARLY_ENDING_LEVEL - 128) * 256
    centered = (left if left == right and left in (cd2, cd1) else 0
                for left, right in zip(samples[::2], samples[1::2]))
    runs = []
    for level, frames in groupby(centered):
        if level:
            count = sum(1 for _ in frames)
            if count >= WINDOW:
                runs.append((level, count))
    assert [level for level, _ in runs] == [cd2, cd1], runs
    full, skipped = (count for _, count in runs)
    assert abs(full - MOVIE_SECONDS * SAMPLE_RATE) <= 1 and WINDOW <= skipped < full, runs
    result["ending_frames"] = {"cd2_complete": full, "cd1_skipped": skipped}
    return result


def run(app, native, artifacts):
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    with TemporaryDirectory(prefix="fdps-victory-", dir=artifacts) as folder:
        work = Path(folder)
        config, save, _ = make_victory_fixture(work)
        preset = work / PRESET
        authored = {path: path.read_bytes() for path in (config, save, preset, work / START, work / NEXT)}
        env = {key: val for key, val in os.environ.items() if key not in ("FDPSSDL_CONFIG", "FDPSSDL_SAVE_PATH")}

        def check(*args, error=None):
            result = subprocess.run([str(app), "--config", str(config), *(args or ("--check-campaign",))],
                                    cwd=work, env=env, capture_output=True, encoding="utf-8", timeout=10)
            if error is not None:
                assert result.returncode == 1 and error in result.stderr, result
                assert "campaign stages=" not in result.stdout
            else:
                assert result.returncode == 0, result
            return result.stdout.splitlines()

        check(error=MISSING_CLIP)
        copyfile(work / "repair/MISC.VFS", work / "install/MISC.VFS")
        assert check() == ["stage=17 disc=CD1", "stage=18 disc=CD2 ending=END", "campaign stages=2"]
        rules = preset.read_text(encoding="utf-8")
        for edit, error in (
            (rules.replace("[victory.17.5]\ndialogue = ROUND.TXT", "[victory.17.5]\ndialogue = LOST.TXT"),
             "Missing LOST.TXT in FIELD.VFS"),
            (rules.replace("if_unit_alive = 2", "if_unit_alive = 95"), "Unit index 95 is outside the active snapshot"),
            (rules.replace("award_item = 0, 0", "award_item = 1, 0"), "Unit 1 is not a player unit"),
            (rules.replace("award_item = 0, 0", "award_item = 0, 251"), "Invalid [victory.17.6] award_item"),
            (rules.replace("next = 9", "next = 4"), "[victory.17.7] branches must name a later step or 0"),
        ):
            preset.write_text(edit, encoding="utf-8")
            check(error=error)

        routes = with_victory_routes(rules)
        make_early_ending(work)
        preset.write_text(routes, encoding="utf-8")
        check(error=MISSING_ENDING)
        copyfile(work / EARLY_AUDIO, work / "install/cd1/END.AUD")
        connected = ["stage=17 disc=CD1", "stage=18 disc=CD2 ending=END", "stage=17 disc=CD1 step=11 ending=END",
                     "campaign stages=2"]
        assert check() == connected
        check("--update-save", START, "active", NEXT, error="campaign stage snapshot is read-only")
        copyfile(work / NEXT, work / "alternate.sav")
        for edit, error in (
            (routes.replace("route = victory", f"route = victory\nnext_save = ../{NEXT}"),
             "route cannot be combined"),
            (routes.replace("route = victory", f"next_save = ../{NEXT}"), "Invalid [victory.17.10] next_save"),
            (routes.replace("[victory.17.1]", "[unrelated]"), "Missing [victory.17.1]"),
            (routes.replace("next = 2\n\n[victory.17.2]", "next = 0\n\n[victory.17.2]"), "must lead to a destination"),
            (routes.replace("otherwise = 8", "otherwise = 0"), "must lead to a destination"),
            (routes.replace("skip = 6", "skip = 0"), "must lead to a destination"),
            (routes.replace("[victory.17.11]\nending = END", "[victory.17.11]\nending = END\nnext = 12"),
             "destination must end the route"),
            (routes.replace("[victory.17.11]\nending = END", "[victory.17.11]\nending = UNKNOWN"),
             "Invalid [victory.17.11] ending"),
            (routes.replace(f"next_save = ../presets/../{NEXT}", "next_save = ../missing.sav"),
             "missing.sav"),
            (routes.replace(f"next_save = ../presets/../{NEXT}", "next_save = ../alternate.sav"),
             "Campaign stage 18 uses different snapshot paths"),
            (routes.replace("ending = END", f"next_save = ../{START}", 1), "Campaign stage 17 repeats (cycle)"),
        ):
            preset.write_text(edit, encoding="utf-8")
            check(error=error)
        preset.write_text(routes.replace(f"next_save = ../presets/../{NEXT}", "next_save = ../missing.sav"),
                          encoding="utf-8")
        check("--update-save", START, "active", "missing.sav", error="campaign stage snapshot is read-only")
        assert not (work / "missing.sav").exists()
        preset.write_bytes(authored[preset])
        subprocess.run([str(native), "--event-item-award", START], cwd=work, env=env, check=True, timeout=10)
        assert all(path.read_bytes() == data for path, data in authored.items())
        print(" | ".join(connected))
        print("fdps victory graph: branch destinations, convergence, invalid links, missing media and write protection passed")


if __name__ == "__main__":
    run(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
