"""Exercise configured battle cues through the released desktop executable."""
import time

from disc_fixture import HDD_ASSETS, pack
from fd2_app_mix_capture import fact
from fdps_battle_music_fixture import LOOP_SECONDS, make_battle_tracks
from fdps_resume_fixture import (
    DIALOGUE_CONTINUED_PIXELS, DIALOGUE_FIRST_PIXELS, DIALOGUE_INK, DIALOGUE_LAST_PIXELS, DIALOGUE_PANEL,
    DIALOGUE_WRAP_PIXELS,
    make_target_install, victory_plain, victory_save, victory_stage_plain,
)
from fdps_save_fixture import encrypted_save

FUNDS_OFFSET = 0x30CD
CELL_REWARD = 275
LANDING_DAMAGE = 8
ENEMY_HP_AFTER_LANDING = 24 - LANDING_DAMAGE


def entry_battle_plain():
    plain = victory_plain(17)
    plain[0x1343 + 0x40:0x1343 + 0x42] = (48).to_bytes(2, "little")
    return plain


def entry_round_plain():
    plain = entry_battle_plain()
    plain[0x30C3] = 6
    plain[0x30C8:0x30CA] = plain[0x12A3:0x12A5] = bytes((0, 1))
    plain[0x12A3 + 0x40:0x12A3 + 0x42] = (576).to_bytes(2, "little")
    plain[0x1343 + 0x40:0x1343 + 0x42] = ENEMY_HP_AFTER_LANDING.to_bytes(2, "little")
    funds = int.from_bytes(plain[FUNDS_OFFSET:FUNDS_OFFSET + 4], "little")
    plain[FUNDS_OFFSET:FUNDS_OFFSET + 4] = (funds + CELL_REWARD).to_bytes(4, "little")
    return plain


def entry_cd2_round_plain():
    plain = victory_stage_plain(entry_round_plain(), 18, actor_count=3)
    plain[0x30C3] = 2
    plain[0x1343 + 5] |= 1
    plain[0x1343 + 0x40:0x1343 + 0x42] = bytes(2)
    return plain


def make_entry_fixture(work, ffmpeg):
    install = work / "install"
    cd1, cd2 = install / "cd1", install / "cd2"
    for root, number in ((cd1, b"1"), (cd2, b"2")):
        root.mkdir(parents=True)
        (root / "PACK.VFS").write_bytes(pack(number))
    for name in HDD_ASSETS:
        (install / name).write_bytes(b"entry fixture")
    make_target_install(install, with_outro=True, with_round_events=True)
    if ffmpeg:
        make_battle_tracks(ffmpeg, cd1, cd2)

    config = work / "entry.cfg"
    dialogue = ("dialogue = OUTRO.TXT\nfragment = 1\ncommon1 = 1\ncommon2 = 2\n"
                "number = -15\ndigits = 3, 4,5,6,7,8,9,10,11,12,13\nspeaker.65532 = 0\n")
    config.write_text("\ufeff[paths]\ngame_dir = " + install.as_posix() + "\n"
                      "\n[Battle.17]\nTrack = 3\nenemy_track = 4\nenemy = guard\nstrike = 24\nvictory = reach 0,2\n"
                      f"next_save = {work.name}/next.sav\n" + dialogue +
                      "\n[outro.17]\nanimation = OUTRO.SAF\n" + dialogue +
                      "\n[battle.18]\ntrack = 4\ndialogue = MISSING.TXT\nenemy = wait\nvictory = turn 2\n"
                      f"next_save = {work.name}/next-round-stage.sav\n"
                      "\n[round.17.5.1]\ndialogue = ROUND.TXT\n"
                      "\n[round.17.6.1]\nanimation = ROUND.SAF\nnext = 2\nskip = 3\n"
                      "\n[round.17.6.2]\ndialogue = ROUND.TXT\n"
                      "\n[round.17.6.3]\ndialogue = ROUND.TXT\nfragment = 1\nnext = 4\n"
                      "\n[round.17.6.4]\ndialogue = LOST.TXT\n"
                      "\n[round.18.2.1]\nanimation = ROUND.SAF\nnext = 2\n"
                      f"\n[round.18.2.2]\nunit_damage = 2, {ENEMY_HP_AFTER_LANDING}\nnext = 3\n"
                      "\n[round.18.2.3]\nif_unit_alive = 2\nnext = 4\notherwise = 5\n"
                      "\n[round.18.2.4]\ndialogue = LOST.TXT\n"
                      "\n[round.18.2.5]\ndialogue = ROUND.TXT\n"
                      "\n[cell.17.0.1.1]\ndialogue = ROUND.TXT\nnext = 2\nskip = 0\n"
                      f"\n[cell.17.0.1.2]\nfunds_delta = {CELL_REWARD}\nnext = 3\n"
                      f"\n[cell.17.0.1.3]\nunit_damage = 2, {LANDING_DAMAGE}\nnext = 4\n"
                      "\n[cell.17.0.1.4]\nif_unit_alive = 2\nnext = 5\notherwise = 6\n"
                      "\n[cell.17.0.1.5]\ndialogue = ROUND.TXT\nfragment = 1\n"
                      "\n[cell.17.0.1.6]\ndialogue = LOST.TXT\n"
                      "\n[cell.17.0.2.1]\ndialogue = ROUND.TXT\nfragment = 1\n"
                      "\n[cell.18.2.2.1]\ndialogue = ROUND.TXT\n"
                      "\n[battle.27]\ntrack = 17", encoding="utf-8")
    save = work / "entry.sav"
    plain = entry_battle_plain()
    save.write_bytes(encrypted_save(plain)[0])
    (work / "next.sav").write_bytes(victory_save(plain, 17))
    (work / "next-round-stage.sav").write_bytes(victory_save(plain, 18))
    (work / "stage27.sav").write_bytes(victory_save(plain, 27))
    return config, save


def entry_source_facts(config):
    install = config.parent / "install"
    # CD2 的 PACK.VFS 由换盘用例替换并单独核对内容。
    files = sorted(path for path in install.rglob("*") if path.is_file() and path != install / "cd2/PACK.VFS")
    return [fact(path) for path in (config, config.with_name("stage27.sav"), *files)]


def check_dialogue_pages(key, expect, scene, *, name, label, finish):
    dialogue = (*scene, (305, 482, label), (171, 482, "跳过"))
    same_speaker = (*dialogue, (37, 482, "下一页"), (76, 312, "说话单位 0"))
    for page, pixels in (("first", DIALOGUE_FIRST_PIXELS), ("wrap", DIALOGUE_WRAP_PIXELS),
                         ("continued", DIALOGUE_CONTINUED_PIXELS)):
        expect(name + "-" + page, *same_speaker, pixels=pixels)
        key("ENTER")
    expect(name + "-last", *dialogue, (37, 482, finish), (76, 312, "说话单位 3"), pixels=DIALOGUE_LAST_PIXELS)
    key("ENTER")


def check_entry_cues(key, expect, save, with_music):
    scene17 = ((44, 148, "关卡 17"), (694, 148, "CD1"))
    scene18 = ((44, 148, "关卡 18"), (694, 148, "CD2"))
    original = save.read_bytes()
    next_save = save.with_name("next.sav")
    next_round_stage = save.with_name("next-round-stage.sav")
    stage27_path = save.with_name("stage27.sav")
    same_stage = next_save.read_bytes()
    same_round_stage = next_round_stage.read_bytes()
    cd2 = save.parent / "install/cd2/PACK.VFS"
    cd2_pack = cd2.read_bytes()
    key("DOWN", "DOWN", "ENTER")
    check_dialogue_pages(key, expect, scene17, name="entry", label="入场对白", finish="继续")
    expect("entry-battle", *scene17, (37, 482, "存档"))
    assert save.read_bytes() == original

    key("SPACE", "DOWN", "F7")
    expect("entry-attack-target", *scene17, (439, 482, "F7 攻击"), (610, 169, "HP 48"))
    key("F7")
    expect("entry-attack", *scene17, (305, 482, "攻击"))
    key("ESC")
    expect("entry-attack-landing", *scene17, (44, 190, "光标 (0, 1)"), (305, 482, "行动对白"),
           pixels=((44, 340, DIALOGUE_INK), (46, 340, DIALOGUE_PANEL)))
    assert save.read_bytes() == original
    key("ENTER")
    expect("entry-landing-unit-alive", *scene17, (305, 482, "行动对白"),
           pixels=((44, 340, DIALOGUE_PANEL), (46, 340, DIALOGUE_INK)))
    key("ENTER")
    expect("entry-landing-reward", *scene17, (44, 190, "光标 (0, 1)"), (37, 482, "存档"), (520, 169, "已行动"))
    key("RIGHT", "DOWN")
    enemy_hp = (610, 169, f"HP {ENEMY_HP_AFTER_LANDING}")
    expect("entry-enemy-survives", *scene17, (44, 190, "光标 (1, 2)"), enemy_hp, (37, 482, "存档"))
    assert next_save.read_bytes() == same_stage
    assert save.read_bytes() == original

    expect("entry-enemy-phase-ready", *scene17, (184, 148, "回合 5"), (439, 482, "F8 下一回合"))
    key("F8")
    expect("entry-guard-attack", *scene17, (184, 148, "回合 5"), (305, 482, "攻击"))
    round6 = (*scene17, (184, 148, "回合 6"))
    expect("entry-round-animation", *round6, (305, 482, "回合演出"), pixels=((268, 232, (0, 255, 0)),))
    key("ESC")
    expect("entry-round-skip-branch", *round6, (305, 482, "回合对白"), (37, 482, "继续"),
           pixels=((44, 340, DIALOGUE_PANEL), (46, 340, DIALOGUE_INK)))
    assert save.read_bytes() == original
    key("ENTER")
    expect("entry-round-missing-step", *round6, (44, 94, "无法播放回合演出"),
           (44, 114, "Missing LOST.TXT in FIELD.VFS"), (44, 190, "光标 (1, 2)"), enemy_hp)
    key("LEFT", "UP")
    expect("entry-guard-damage", *scene17, (44, 190, "光标 (0, 1)"), (610, 169, "HP 576"))
    assert save.read_bytes() == original
    key("ENTER", "TAB", "ENTER")
    expect("entry-round-saved", *scene17, (184, 148, "回合 6"), (44, 350, "已保存活动快照"))
    original = save.read_bytes()
    assert original == encrypted_save(entry_round_plain())[0]
    save.with_name("next-round-saved.sav").write_bytes(original)
    key("ESC", "SPACE", "DOWN")
    expect("entry-goal-preview", *scene17, (44, 190, "光标 (0, 2)"), (305, 482, "F6 到目标待机"))
    key("ESC")
    expect("entry-goal-preview-canceled", *scene17, (44, 190, "光标 (0, 1)"), (610, 169, "HP 576"))
    assert save.read_bytes() == original
    key("SPACE", "DOWN", "F6")
    expect("entry-goal-landing", *round6, (44, 190, "光标 (0, 2)"), (305, 482, "行动对白"),
           pixels=((44, 340, DIALOGUE_PANEL), (46, 340, DIALOGUE_INK)))
    assert next_save.read_bytes() == same_stage and save.read_bytes() == original
    key("ESC")
    expect("entry-candidate-rejected", *scene17, (44, 94, "无法进入下一关"),
           (44, 114, "The next stage must differ from the current stage"),
           (44, 190, "光标 (0, 2)"), (439, 482, "F8 继续过关"))
    assert next_save.read_bytes() == same_stage
    assert save.read_bytes() == original

    cd2_candidate = victory_save(entry_round_plain(), 18, actor_count=3)
    next_save.write_bytes(cd2_candidate)
    cd2.write_bytes(pack(b"1"))
    key("F8")
    expect("entry-outro-animation", *scene17, (305, 482, "过关演出"))
    check_dialogue_pages(key, expect, scene17, name="outro", label="过关对白", finish="继续过关")
    pending = (*scene17, (44, 282, "目标关卡 18  回合 1"), (44, 314, "需要 CD2"), (37, 482, "进入下一关"))
    expect("entry-pending", *pending)
    key("ENTER")
    expect("entry-wrong-disc", *pending, (44, 350, "无法进入下一关"),
           (44, 380, "CD2 PACK.VFS disc number does not match"))
    if with_music:
        time.sleep(2 * LOOP_SECONDS)
    key("ESC")
    expect("entry-canceled", *scene17, (44, 94, "已取消交接"), (520, 169, "已行动"), (439, 482, "F8 继续过关"))
    assert save.read_bytes() == original
    assert next_save.read_bytes() == cd2_candidate
    cd2.write_bytes(cd2_pack)
    key("F8")
    expect("entry-retry", *pending)
    key("ENTER")
    expect("entry-missing-dialogue", *scene18, (44, 94, "无法显示入场对白"),
           (44, 114, "Missing MISSING.TXT in FIELD.VFS"), (37, 482, "存档"))
    assert save.read_bytes() == original
    assert next_save.read_bytes() == cd2_candidate
    key("ENTER", "TAB", "ENTER")
    expect("entry-next-saved", *scene18, (44, 350, "已保存活动快照"))
    saved = save.read_bytes()
    assert saved == cd2_candidate
    save.with_name("next-stage-saved.sav").write_bytes(saved)
    key("ESC")
    key("LEFT")
    expect("entry-missing-dialogue-keeps-scene", *scene18, (44, 190, "光标 (1, 2)"), enemy_hp)
    assert save.read_bytes() == cd2_candidate
    if with_music:
        time.sleep(2 * LOOP_SECONDS)
    key("RIGHT", "SPACE", "F6")
    expect("entry-round-goal-not-ready", *scene18, (184, 148, "回合 1"), (439, 482, "F8 下一回合"))
    assert save.read_bytes() == cd2_candidate
    key("F8")
    round2 = (*scene18, (184, 148, "回合 2"))
    expect("entry-round-finish-animation", *round2, (305, 482, "回合演出"), pixels=((268, 232, (0, 255, 0)),))
    expect("entry-round-before-victory", *round2, (305, 482, "回合对白"), (37, 482, "继续"),
           pixels=((44, 340, DIALOGUE_INK), (46, 340, DIALOGUE_PANEL)))
    assert save.read_bytes() == cd2_candidate
    key("ENTER")
    expect("entry-round-goal-rejected", *round2, (44, 94, "无法进入下一关"),
           (44, 114, "The next stage must differ from the current stage"), (439, 482, "F8 继续过关"))
    assert next_round_stage.read_bytes() == same_round_stage
    assert save.read_bytes() == cd2_candidate
    key("ENTER", "TAB", "ENTER")
    expect("entry-unit-absent-saved", *round2, (44, 350, "已保存活动快照"))
    after_damage = encrypted_save(entry_cd2_round_plain())[0]
    assert save.read_bytes() == after_damage
    save.with_name("round-unit-effect-saved.sav").write_bytes(after_damage)
    stage27_candidate = stage27_path.read_bytes()
    next_round_stage.write_bytes(stage27_candidate)
    key("ESC", "F8")
    scene27 = ((44, 148, "关卡 27"), (694, 148, "CD2"))
    expect("entry-invalid-track", *scene27, (44, 94, "无法读取战场配置"),
           (44, 114, "Invalid [battle.27] track"), (37, 482, "存档"))
    assert save.read_bytes() == after_damage
    key("ENTER", "TAB", "ENTER")
    expect("entry-round-goal-saved", *scene27, (44, 350, "已保存活动快照"))
    # 下一关覆盖头部计入的活动记录。超出该范围的字节来自当前存档。
    merged_plain = entry_battle_plain()
    merged_plain[0x12F3:0x30A3] = entry_cd2_round_plain()[0x12F3:0x30A3]
    merged = victory_save(merged_plain, 27)
    assert merged != stage27_candidate
    assert next_round_stage.read_bytes() == stage27_candidate and stage27_path.read_bytes() == stage27_candidate
    assert save.read_bytes() == merged
    save.with_name("round-goal-saved.sav").write_bytes(merged)
    key("ESC", "ESC", "ESC")
    expect("entry-menu-restored", (37, 248, "继续"),
           (350, 230, "CD1 02 播放中" if with_music else "音轨缺失或无效"))
    assert next_save.read_bytes() == cd2_candidate
    assert cd2.read_bytes() == cd2_pack
