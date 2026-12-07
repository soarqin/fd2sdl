"""Check a portable campaign preset through the shipped command-line entry points."""
import os
from pathlib import Path
from shutil import copyfile, which
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from fd2_app_mix_capture import fact
from fdps_campaign_fixture import PRESET, campaign_sources, make_campaign_fixture
from fdps_resume_fixture import make_phase_saf
from cdda_vorbis_fixture import encode_track

SCENE_CUES = """
[battle.17]
dialogue = ROUND.TXT
fragment = 1
track = 0

[round.18.2.1]
animation = ROUND.SAF
next = 2
skip = 3

[round.18.2.2]
dialogue = ROUND.TXT

[round.18.2.3]
if_unit_alive = 2

[outro.18]
animation = ROUND.SAF
"""


def run(app, native, artifacts):
    if artifacts.is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    with TemporaryDirectory(prefix="fdps-preset-", dir=artifacts) as folder:
        work = Path(folder).resolve(strict=True)
        bundle = work / "发行 bundle"
        phase_animation = make_phase_saf(half_frames=2)
        config, save = make_campaign_fixture(bundle, external_preset=True, phase_animation=phase_animation)
        preset = bundle / PRESET
        before = campaign_sources(config)
        campaign = preset.read_text(encoding="utf-8")
        launch = work / "unrelated launch folder"
        launch.mkdir()
        relative_config = os.path.relpath(config, launch)
        env = {key: val for key, val in os.environ.items() if key not in ("FDPSSDL_CONFIG", "FDPSSDL_SAVE_PATH")}
        subprocess.run([str(native), "--campaign-config"], cwd=launch, env=env, check=True, timeout=10)

        def invoke(*args, settings=relative_config, error=None, save_override=None):
            effective_env = dict(env, FDPSSDL_SAVE_PATH=str(save_override)) if save_override is not None else env
            result = subprocess.run([str(app), "--config", str(settings), *map(str, args)], cwd=launch,
                                    env=effective_env, capture_output=True, encoding="utf-8", timeout=10)
            if error is None:
                assert result.returncode == 0, (result.stdout, result.stderr)
            else:
                assert result.returncode == 1 and error in result.stderr, (error, result.stdout, result.stderr)
                assert "campaign stages=" not in result.stdout
            return result.stdout.splitlines()

        invoke("--check-campaign", error="Cannot read CD2 END.VID / END.AUD")
        ending = bundle / "install/cd2/END.AUD"
        copyfile(bundle / "ending-source.aud", ending)
        expected = ["stage=17 disc=CD1", "stage=18 disc=CD2 ending=END", "campaign stages=2"]
        assert invoke("--check-campaign") == expected
        initial_save = save.read_bytes()

        bad_preset = preset.with_name("invalid.cfg")
        bad_config = bundle / "invalid.cfg"
        settings = config.read_text(encoding="utf-8").replace(PRESET, "presets/invalid.cfg")
        bad_config.write_text(settings, encoding="utf-8")
        invoke("--check-campaign", settings=bad_config, error="Cannot read campaign preset")
        for text, error in (
            (b"[campaign]\x00\nstart_save=../start.sav\n", "Cannot read campaign preset"),
            (b"[campaign]\npreset=release.cfg\n", "Invalid [campaign] preset"),
            (b"[battle.17]\nstrike=10\n", "Campaign preset requires [campaign] start_save"),
            (campaign.replace("ending = END", "next_save = ../start.sav").encode(), "Campaign stage 17 repeats"),
            (campaign.replace("next_save = ../next.sav", "next_save = ../missing.sav").encode(), "missing.sav"),
            ((campaign + "\n[battle.18]\ntrack = 17\n").encode(), "Invalid [battle.18] track"),
            ((campaign + "\n[battle.17]\nvictory = reach 255,255\n").encode(), "outside the playable map"),
        ):
            bad_preset.write_bytes(text)
            invoke("--check-campaign", settings=bad_config, error=error)
        bad_config.write_text(settings + "\n[campaign]\nstart_save = start.sav\n", encoding="utf-8")
        invoke("--check-campaign", settings=bad_config, error="choose one of start_save or preset")

        ending.write_bytes(b"bad PCM")
        invoke("--check-campaign", error="invalid or unsupported WAV soundtrack")
        copyfile(bundle / "ending-source.aud", ending)

        def check_damaged_media(path, damaged, error):
            valid = path.with_suffix(".valid")
            path.rename(valid)
            try:
                path.write_bytes(damaged)
                before_check = fact(path)
                invoke("--check-campaign", error=error)
                assert fact(path) == before_check
            finally:
                valid.replace(path)

        video = ending.with_suffix(".VID")
        damaged_video = bytearray(video.read_bytes())
        frame_count, = struct.unpack_from("<H", damaged_video, 0xA5)
        assert damaged_video[-8:] == struct.pack("<HHI", 0, 0, 15)
        # Keep the final frame header span intact while its command is missing.
        struct.pack_into("<H", damaged_video, len(damaged_video) - 6, 1)
        check_damaged_media(video, damaged_video, f"CD2 END.VID: invalid AFM frame {frame_count}")

        misc = bundle / "install/MISC.VFS"
        damaged_phase = bytearray(phase_animation)
        second_frame, = struct.unpack_from("<I", damaged_phase, 56)
        # The first frame is valid, but only sample 0 exists.
        struct.pack_into("<h", damaged_phase, second_frame, 1)
        archive = misc.read_bytes()
        assert archive.count(phase_animation) == 1
        check_damaged_media(misc, archive.replace(phase_animation, damaged_phase),
                            "Cannot load PLYPHASE.SAF from MISC.VFS")
        assert invoke("--check-campaign") == expected
        assert campaign_sources(config) == before
        print(f"fdps campaign media: rejected malformed AFM frame {frame_count} and second SAF frame")

        start, next_stage = bundle / "start.sav", bundle / "next.sav"
        save_config = config.with_name("save-path.cfg")
        next_alias = preset.parent / ".." / next_stage.name
        save_config.write_text(config.read_text(encoding="utf-8").replace(
            "[paths]\n", f"[paths]\nsave_path = {next_alias.as_posix()}\n", 1), encoding="utf-8")
        save_config_before = fact(save_config)
        invoke("--check-campaign", settings=save_config, error="campaign stage snapshot is read-only")
        invoke("--check-campaign", save_override=start, error="campaign start snapshot is read-only")
        invoke("--check-campaign", save_override=preset, error="campaign preset is read-only")
        optical_output = bundle / "install/cd2/playing.sav"
        invoke("--check-campaign", save_override=optical_output, error="protected or inaccessible output path")
        fresh_output = launch / "unused.sav"
        assert invoke("--check-campaign", settings=save_config, save_override=fresh_output.name) == expected
        assert not optical_output.exists()
        assert not fresh_output.exists() and not fresh_output.with_suffix(".sav.lock").exists()
        assert fact(save_config) == save_config_before
        print("fdps campaign preflight: rejected protected save outputs and verified a read-only override")

        invoke("--update-save", next_stage, "active", start, error="campaign start snapshot is read-only")
        invoke("--merge-save", save, start, "active", next_stage, error="campaign stage snapshot is read-only")
        invoke("--update-save", start, "active", preset, error="campaign preset is read-only")
        assert save.read_bytes() == initial_save and campaign_sources(config) == before
        invoke("--update-save", next_stage, "active", save)
        assert invoke("--check-resume", save) == ["stage=18 turn=1 units=3 roster=1 disc=CD2"]
        assert campaign_sources(config) == before

        preflight = campaign + SCENE_CUES
        bad_config.write_text(settings, encoding="utf-8")
        bad_preset.write_text(preflight, encoding="utf-8")
        assert invoke("--check-campaign", settings=bad_config) == expected
        for old, new, error in (
            ("[battle.17]\ndialogue = ROUND.TXT", "[battle.17]\ndialogue = ABSENT.TXT", "Missing ABSENT.TXT"),
            ("tavern_dialogue = TAVERN.TXT", "tavern_dialogue = ABSENT.TXT", "Missing ABSENT.TXT"),
            ("spell_animation.2 = ROUND.SAF", "spell_animation.2 = ABSENT.SAF", "Cannot load ABSENT.SAF"),
            ("[outro.18]\nanimation = ROUND.SAF", "[outro.18]\nanimation = ABSENT.SAF", "Cannot load ABSENT.SAF"),
            ("[round.18.2.1]", "[round.18.02.1]", "Invalid event trigger [round.18.02.1]"),
            ("[round.18.2.1]", "[round.18.2.4]", "Missing [round.18.2.1]"),
            ("[round.18.2.3]\nif_unit_alive = 2", "[round.18.2.3]\naward_item = 95, 0",
             "Unit index 95 is outside the active snapshot"),
            ("[round.18.2.2]\ndialogue = ROUND.TXT", "[round.18.2.2]\ndialogue = ABSENT.TXT", "Missing ABSENT.TXT"),
            ("[cell.17.0.1.", "[cell.17.255.1.", "Event cell (255,1) is outside the playable map"),
            ("[cell.17.0.1.2]\ndialogue = ROUND.TXT", "[cell.17.0.1.2]\ndialogue = ABSENT.TXT", "Missing ABSENT.TXT"),
            ("track = 0", "track = 2", "CD1 track02.ogg missing or invalid"),
        ):
            assert old in preflight, old
            bad_preset.write_text(preflight.replace(old, new), encoding="utf-8")
            invoke("--check-campaign", settings=bad_config, error=error)
        assert campaign_sources(config) == before

        ffmpeg = which("ffmpeg")
        if ffmpeg:
            cd1, cd2 = (bundle / f"install/cd{number}/audio/track02.ogg" for number in (1, 2))
            for path in (cd1, cd2):
                path.parent.mkdir()
            with_music = preflight.replace("track = 0", "track = 2") + "\n[battle.18]\nenemy_track = 2\n"
            bad_preset.write_text(with_music, encoding="utf-8")
            encode_track(ffmpeg, cd1)
            invoke("--check-campaign", settings=bad_config, error="CD2 track02.ogg missing or invalid")
            cd2.write_bytes(b"invalid Vorbis")
            invoke("--check-campaign", settings=bad_config, error="CD2 track02.ogg missing or invalid")
            cd2.unlink()
            encode_track(ffmpeg, cd2, alternate=True)
            with_audio_inputs = campaign_sources(config)
            assert invoke("--check-campaign", settings=bad_config) == expected
            assert campaign_sources(config) == with_audio_inputs
            print("fdps campaign preflight: both authored tracks decoded on their own discs")
        else:
            print("fdps campaign preflight: valid authored track check skipped (ffmpeg unavailable)")
        print(" | ".join(expected))
        print(f"fdps campaign preset: external paths, preflight for all scene cues, save protection; {len(before)} inputs read-only")


if __name__ == "__main__":
    run(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
