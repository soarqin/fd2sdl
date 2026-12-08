"""Build media and saves for the command-line campaign preflight tests."""
import struct
import wave

from disc_fixture import HDD_ASSETS, pack
from fd2_app_mix_capture import fact
from fdps_resume_fixture import (
    make_target_install, spell_learning_tables, text_table,
    victory_plain, victory_save, victory_stage_plain,
)
from fdps_save_fixture import encrypted_save

MOVIE_SECONDS = 4
PRESET = "presets/release.cfg"


def make_movie(video, audio, level):
    pixels = bytes(320 * 200)
    header = bytearray(0xAD)
    name = b"AFM - Animation File Manager Version 1.00"
    header[:len(name)] = name
    frames = 15 * MOVIE_SECONDS
    struct.pack_into("<4H", header, 0xA5, frames, 320, 200, len(pixels))
    commands = b"\x01" + bytes(768) + b"\x05" + pixels
    with video.open("xb") as out:
        out.write(header)
        out.write(struct.pack("<HHI", len(commands), 2, 15))
        out.write(commands)
        out.write(struct.pack("<HHI", 0, 0, 15) * (frames - 1))
    with wave.open(str(audio), "wb") as wav:
        wav.setparams((1, 1, 11025, 0, "NONE", "not compressed"))
        wav.writeframes(bytes([level]) * (11025 * MOVIE_SECONDS))


def campaign_start_plain():
    plain = victory_plain(17)
    plain[0x12F3 + 5] &= ~1
    plain[0x12AD:0x12AF] = bytes((0, 5))
    plain[0x12B9:0x12BD] = bytes((4, 7, 0x80, 91))
    struct.pack_into("<I", plain, 0x30CD, 150)
    struct.pack_into("<4H", plain, 0x12A3 + 0x40, 600, 620, 5, 8)
    struct.pack_into("<2H", plain, 0x12F3 + 0x44, 1, 4)
    struct.pack_into("<2H", plain, 0x1343 + 0x44, 3, 6)
    plain[0x12A3 + 8] = 7
    plain[0x12A3 + 0x21] = 20
    plain[0x08A3:0x08F3] = plain[0x12A3:0x12F3]
    plain[0x08A3 + 0x21] = 19
    return plain


def finale_plain(start):
    plain = victory_stage_plain(start, 18, actor_count=3)
    plain[0x12AD:0x12BD] = bytes((0x40, 1, 0x40, 0, 0, 5, 0, 6, 0x80, 222, 0x80, 223, 0x80, 224, 0x80, 231))
    plain[0x12A3 + 0x3C] = 90
    struct.pack_into("<4H", plain, 0x12A3 + 0x40, 574, 600, 4, 8)
    struct.pack_into("<4h", plain, 0x12A3 + 0x48, 316, 158, 13, 10)
    plain[0x12F3:0x12F5] = bytes((0, 1))
    plain[0x12F8:0x12FB] = bytes((0x20, 0, 9))
    plain[0x12F3 + 0x3B] = 1
    plain[0x1343:0x1345] = bytes((0, 0))
    plain[0x1348:0x134B] = bytes((0, 2, 11))
    plain[0x1343 + 0x26] = 1
    plain[0x1351:0x1353] = bytes((0x80, 231))
    struct.pack_into("<4H", plain, 0x1343 + 0x40, 420, 510, 0, 4)
    return plain


def make_campaign_fixture(work, *, phase_animation):
    install = work / "install"
    cd1, cd2 = install / "cd1", install / "cd2"
    for directory, number in ((cd1, b"1"), (cd2, b"2")):
        directory.mkdir(parents=True)
        (directory / "PACK.VFS").write_bytes(pack(number))
    for name in HDD_ASSETS:
        (install / name).write_bytes(b"campaign fixture")
    tavern = text_table((2, -1), (-17, -4, 1, -3, -18, 2, 2, -1))
    tables = spell_learning_tables(21)
    tables["MAGICDAT.DAT"][3] = 18
    tables["MAGICDAT.DAT"][7 + 4] = 2
    struct.pack_into("<h", tables["MAGICDAT.DAT"], 6 * 7, 60)
    tables["MAGICDAT.DAT"][6 * 7 + 3:7 * 7] = bytes((4, 4, 4, 3))
    tables["PLYPHASE.SAF"] = phase_animation
    make_target_install(install, with_round_events=True, extra_field={"TAVERN.TXT": tavern},
                        extra_misc=tables)
    make_movie(cd1 / "END.VID", cd1 / "END.AUD", 96)
    make_movie(cd2 / "END.VID", work / "ending-source.aud", 176)

    config = work / "campaign.cfg"
    media_paths = f"[paths]\ngame_dir = {install.as_posix()}\n"
    stage17_spells = (
        "spell.8 = -1, 0, heal 8, 3, 60\n"
        "spell.1 = 0, 20, hinder 3, 3\n"
        "spell.4 = 3, 2, recover 4, 3, 0, 2\n"
        "spell.2 = 3, 1, drain 4, table, 60, 2\n"
        "spell_animation.2 = ROUND.SAF\n"
    )
    settings = (
        "[campaign]\nstart_save = ../start.sav\n"
        "\n[battle.17]\nvictory = reach 0,1\nnext_save = ../next.sav\n"
        f"{stage17_spells}heal_item = 5, 0, 4\n"
        "\n[cell.17.0.1.1]\nif_unit_alive = 2\notherwise = 2\n"
        "\n[cell.17.0.1.2]\ndialogue = ROUND.TXT\n"
        "\n[battle.18]\nvictory = turn 5\nenemy = pursue\nstrike = 24\nspell_hp_variance.7 = 75, 100\n"
        "spell.7 = -1, 0, recover table, table, table, 1, table\n"
        "spell_animation.7 = ROUND.SAF\nexperience = 20\nheal_item = 5, 80, 1, 4\ngive_item = 6, 4\nending = END\n"
        "\n[outro.18]\ndialogue = ROUND.TXT\n"
    )
    preparation = ("\n[battle.17]\nshop.1 = 0, 5\nshop.7 = 45, 12\nheal_service = 30, 100, 1\n"
                   "tavern_dialogue = TAVERN.TXT\ntavern_fragment = 1\nspeaker.65532 = 0\npromotion = 0, 20, 7\n"
                   "\n[battle.18]\nshop.7 = 100, 12\nheal_service = 90, 60, 8\ntavern_dialogue = TAVERN.TXT\n")
    preset = work / PRESET
    preset.parent.mkdir()
    preset.write_text(settings + preparation, encoding="utf-8")
    config.write_text(media_paths + f"\n[campaign]\npreset = {PRESET}\n"
                      "\n[battle.17]\nstrike = ignored\n", encoding="utf-8")
    start = campaign_start_plain()
    (work / "start.sav").write_bytes(encrypted_save(start)[0])
    (work / "next.sav").write_bytes(encrypted_save(finale_plain(start))[0])
    save = work / "working.sav"
    save.write_bytes(victory_save(start, 27))
    return config, save


def campaign_sources(config):
    work = config.parent
    fixture_files = sorted(path for path in (work / "install").rglob("*") if path.is_file()
                           and path != work / "install/cd2/END.AUD")
    return [fact(path) for path in (config, work / PRESET, work / "start.sav",
                                    work / "next.sav", work / "ending-source.aud", *fixture_files)]
