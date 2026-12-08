"""Check authored victory graphs with a two-disc synthetic campaign."""
import os
from pathlib import Path
from shutil import copyfile
import subprocess
import sys
from tempfile import TemporaryDirectory

from fdps_campaign_handoff_fixture import NEXT, PRESET, ROOT, START, make_handoff_fixture
from fdps_campaign_fixture import make_movie
from fdps_resume_fixture import make_phase_saf, make_target_install

MISSING_CLIP = "Cannot load WINFX.SAF from MISC.VFS"
MISSING_ENDING = "Cannot read CD1 END.VID / END.AUD"
EARLY_AUDIO = "repair/end-cd1.aud"
EARLY_ENDING_LEVEL = 112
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
    make_movie(work / "install/cd1/END.VID", work / EARLY_AUDIO, EARLY_ENDING_LEVEL)


def make_victory_fixture(work):
    config, save, _ = make_handoff_fixture(work)
    preset = work / PRESET
    text = preset.read_text(encoding="utf-8")
    text = text.replace("victory = turn 4", "victory = reach 2,1") + VICTORY_STEPS
    preset.write_text(text, encoding="utf-8")
    repair = work / "repair"
    repair.mkdir()
    make_target_install(repair, with_round_events=True, extra_misc={"WINFX.SAF": make_phase_saf()})
    return config, save


def run(app, native, artifacts):
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    with TemporaryDirectory(prefix="fdps-victory-", dir=artifacts) as folder:
        work = Path(folder)
        config, save = make_victory_fixture(work)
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
