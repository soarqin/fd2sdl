"""Drive a synthetic two-disc campaign through the production desktop menu."""
from array import array
from itertools import groupby
from shutil import copyfile
import struct
import sys
import wave

from disc_fixture import HDD_ASSETS, pack
from fd2_app_mix_capture import fact
from fdps_resume_fixture import (
    DIALOGUE_INK, DIALOGUE_PANEL, make_target_install, spell_learning_tables, text_table,
    victory_plain, victory_save, victory_stage_plain,
)
from fdps_save_fixture import encrypted_save

CAPTURE_MS = 85000
MOVIE_SECONDS = 4
ENDING_LEVEL = 176
ENDING_RETRY = (439, 482, "F8 继续过关")
STAGE17 = ((44, 148, "关卡 17"), (694, 148, "CD1"))
STAGE18 = ((44, 148, "关卡 18"), (694, 148, "CD2"))
SPELL_CUE = ((305, 482, "法术演出"), (171, 482, "Esc 完成"))
SPELL_FIRST_PIXELS = ((268, 232, (0, 255, 0)),)
SPELL_BLEND_POINT = (401, 284)
AREA_MARKER = (128, 199, 169)
TARGET_MARKER = (238, 195, 118)
MISSING_SPELL_CONFIG = "missing-spell.cfg"
TAVERN_ONLY_CONFIG = "tavern-only.cfg"
TAVERN_START_SAVE = "tavern-start.sav"
TAVERN_SAVE = "tavern-played.sav"
PRESET = "presets/release.cfg"
TAVERN_LABEL = (305, 482, "酒馆对白")
TAVERN_FIRST_PIXELS = ((44, 216, DIALOGUE_INK), (46, 216, DIALOGUE_PANEL))
TAVERN_LAST_PIXELS = ((44, 216, DIALOGUE_PANEL), (46, 216, DIALOGUE_INK))


def make_movie(video, audio, colors, level):
    pixels = bytes(x // 5 for x in range(320)) * 200
    header = bytearray(0xAD)
    name = b"AFM - Animation File Manager Version 1.00"
    header[:len(name)] = name
    frames_per_color = 15 * MOVIE_SECONDS // len(colors)
    struct.pack_into("<4H", header, 0xA5, frames_per_color * len(colors), 320, 200, len(pixels))
    with video.open("xb") as out:
        out.write(header)
        for index, rgb in enumerate(colors):
            palette = bytearray(channel * shade // 63 for shade in range(64) for channel in rgb)
            palette[32 * 3:33 * 3] = bytes(rgb)
            palette.extend(bytes(768 - len(palette)))
            commands = b"\x01" + palette + (b"\x05" + pixels if not index else b"")
            out.write(struct.pack("<HHI", len(commands), 1 if index else 2, 15))
            out.write(commands)
            out.write(struct.pack("<HHI", 0, 0, 15) * (frames_per_color - 1))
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


def tavern_status_plain():
    plain = campaign_start_plain()
    caster = 0x12A3
    plain[caster + 0x1A:caster + 0x1F] = bytes((7, 0, 0, 0, 0))
    plain[caster + 0x3C] = 40
    plain[0x12A3 + 0x22:0x12A3 + 0x25] = bytes((0, 0x81, 0))
    struct.pack_into("<H", plain, 0x12A3 + 0x44, 6)
    struct.pack_into("<4h", plain, 0x12A3 + 0x48, 284, 156, 6, -5)
    enemy = 0x12F3
    plain[enemy + 0x22:enemy + 0x25] = bytes((7, 2, 0))
    struct.pack_into("<2h", plain, enemy + 0x37, 116, 30)
    struct.pack_into("<h", plain, enemy + 0x3E, 5)
    struct.pack_into("<4h", plain, enemy + 0x48, 133, 34, 5, 5)
    plain[0x1343:0x1345] = bytes((2, 2))
    plain[0x1343 + 0x22:0x1343 + 0x25] = bytes(3)
    fallen = 0x13E3
    plain[fallen + 5:fallen + 7] = bytes((0x41, 2))
    plain[fallen + 0x21], plain[fallen + 0x3C] = 8, 0
    struct.pack_into("<4H4h", plain, fallen + 0x40, 0, 42, 7, 8, 64, 36, 5, 4)
    return plain


def make_campaign_fixture(work, *, external_preset=False, phase_animation=None):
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
    if phase_animation is not None:
        tables["PLYPHASE.SAF"] = phase_animation
    make_target_install(install, with_round_events=True, extra_field={"TAVERN.TXT": tavern},
                        extra_misc=tables)
    make_movie(cd1 / "END.VID", cd1 / "END.AUD", ((0, 0, 63),), 96)
    make_movie(cd2 / "END.VID", work / "ending-source.aud", ((63, 0, 0), (0, 63, 0)), ENDING_LEVEL)

    config = work / "campaign.cfg"
    media_paths = f"[paths]\ngame_dir = {install.as_posix()}\n"
    paths = media_paths + f"\n[campaign]\nstart_save = {work.name}/start.sav\n"
    stage17_spells = (
        "spell.8 = -1, 0, heal 8, 3, 60\n"
        "spell.1 = 0, 20, hinder 3, 3\n"
        "spell.4 = 3, 2, recover 4, 3, 0, 2\n"
        "spell.2 = 3, 1, drain 4, table, 60, 2\n"
        "spell_animation.2 = ROUND.SAF\n"
    )
    settings = paths + (
        f"\n[battle.17]\nvictory = reach 0,1\nnext_save = {work.name}/next.sav\n"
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
    if external_preset:
        preset = work / PRESET
        preset.parent.mkdir()
        rules = (settings + preparation).removeprefix(media_paths)
        rules = rules.replace(f"start_save = {work.name}/", "start_save = ../", 1)
        rules = rules.replace(f"next_save = {work.name}/", "next_save = ../", 1)
        preset.write_text(rules, encoding="utf-8")
        config.write_text(media_paths + f"\n[campaign]\npreset = {PRESET}\n"
                          "\n[battle.17]\nstrike = ignored\n", encoding="utf-8")
    else:
        config.write_text(settings + preparation, encoding="utf-8")
    config.with_name(MISSING_SPELL_CONFIG).write_text(
        settings.replace(stage17_spells, "spell = recover 4, 3, 0, 2\nspell_animation = MISSING.SAF\n", 1) +
        "\n[battle.17]\nheal_service = 200, 100, 8\n", encoding="utf-8"
    )
    config.with_name(TAVERN_ONLY_CONFIG).write_text(
        paths.replace(f"{work.name}/start.sav", f"{work.name}/{TAVERN_START_SAVE}", 1) +
        "\n[battle.17]\ntavern_dialogue = MISSING.TXT\nenemy = guard\nstrike = 24\n"
        "experience = 20\nspell_source = learned\n"
        "spell.1 = -1, 0, hinder 3, table\nspell_hit_chance.1 = 100\n"
        "spell.2 = -1, 0, boost 1, 3, 7\nspell.3 = -1, 0, dispel 1, 3, 5\n"
        "spell.4 = -1, 0, revive table, table, 70\n"
        "spell.40 = -1, 21, 1, 4, 25\nspell_hit_chance.40 = table\n",
        encoding="utf-8"
    )
    tavern_save = encrypted_save(tavern_status_plain())[0]
    (work / TAVERN_START_SAVE).write_bytes(tavern_save)
    (work / TAVERN_SAVE).write_bytes(tavern_save)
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
    preset = work / PRESET
    if preset.exists():
        fixture_files.append(preset)
    return [fact(path) for path in (config, config.with_name(MISSING_SPELL_CONFIG), config.with_name(TAVERN_ONLY_CONFIG),
                                    work / "start.sav", work / TAVERN_START_SAVE,
                                    work / "next.sav", work / "ending-source.aud", *fixture_files)]


def check_preparation(key, click, expect, save):
    original = save.read_bytes()
    shop = ((44, 106, "关卡 17"), (240, 106, "CD1"))
    funds = (552, 106, "资金 150")
    offer = (44, 154, "物品 7")
    last_slot = (620, 321, "8  --")
    buy = (44, 392, "确认买入 7   交易后资金 105")
    expect("shop-entry", *shop, funds, (44, 154, "物品 1"), (290, 192, "卖出 5"), (44, 252, "单位 1   HP 600"))
    key("S")
    expect("shop-equipped-refused", *shop, funds, (44, 392, "无法交易"),
           (44, 420, "The unit has no unequipped copy of this item"))
    key("RIGHT", "B")
    expect("shop-buy-preview", *shop, funds, offer, buy, last_slot)
    key("LEFT", "TAB", "ESC")
    expect("shop-canceled", *shop, funds, offer, last_slot, (37, 482, "B 买入"))
    assert save.read_bytes() == original
    click(89, 490)
    expect("shop-buy-retry", *shop, funds, offer, buy, last_slot)
    click(89, 490)
    expect("shop-bought", *shop, (552, 106, "资金 105"), (44, 392, "已买入"), (620, 321, "8  物品 7"))
    key("B")
    expect("shop-full-refused", *shop, (552, 106, "资金 105"), (44, 420, "The unit has no empty item slot"))
    key("S")
    expect("shop-sell-preview", *shop, (44, 392, "确认卖出 7   交易后资金 117"), (620, 321, "8  物品 7"))
    key("ENTER", "ENTER")
    expect("shop-sold", *shop, (552, 106, "资金 117"), (44, 392, "已卖出"), (428, 321, "7  物品 7"), last_slot)
    before_recovery = ((552, 106, "资金 117"), (44, 252, "单位 1   HP 600 / 620   MP 5 / 8"))
    restored = (44, 252, "单位 1   HP 620 / 620   MP 6 / 8")
    key("H")
    expect("recovery-preview", *shop, *before_recovery, (552, 192, "回复费用 30"),
           (44, 392, "确认回复   HP +20   MP +1   交易后资金 87"))
    key("TAB", "B", "T", "ESC")
    expect("recovery-canceled", *shop, *before_recovery, (305, 482, "H 回复"), last_slot)
    assert save.read_bytes() == original
    key("H", "ENTER", "ENTER")
    expect("recovery-confirmed", *shop, (552, 106, "资金 87"), restored, (44, 392, "已回复"), last_slot)
    after_recovery = (*shop, (552, 106, "资金 87"))
    click(470, 490)
    expect("tavern-first", *after_recovery, TAVERN_LABEL, (37, 482, "下一页"), (76, 188, "说话单位 0"),
           pixels=TAVERN_FIRST_PIXELS)
    key("T", "B", "H", "TAB", "F11")
    click(89, 490)
    expect("tavern-last", *after_recovery, TAVERN_LABEL, (37, 482, "返回"), (76, 188, "说话单位 2"),
           pixels=TAVERN_LAST_PIXELS)
    key("ENTER")
    expect("tavern-return", *after_recovery, restored, offer, last_slot, (439, 482, "T 酒馆"))
    base = (44, 354, "等级 20   职业 0   MOV 3")
    base_stats = (384, 354, "基础   攻击 260   防御 125   命中 -3")
    promoted_stats = "基础   攻击 268   防御 132   命中 3"
    base_combat = (384, 444, "实战 攻击326 防御156 命中21 回避10")
    promoted_combat = "实战 攻击343 防御146 命中22 回避24"
    preview = (44, 392, "确认转职   职业 3   MOV 5   HP +10   MP +0")
    held_item = (428, 321, "7  物品 7")
    key("P")
    expect("promotion-preview", *after_recovery, restored, base, base_stats, preview, (44, 420, "卸下装备 1 件"),
           (384, 420, "基础   攻击 +8   防御 +7   命中 +6"), (384, 444, promoted_combat),
           (44, 444, "消耗 1 件物品 7"), held_item)
    key("TAB", "H", "ESC")
    expect("promotion-canceled", *after_recovery, restored, base, base_stats, base_combat, (573, 482, "P 转职"),
           (44, 444, "转职道具  物品 7"), held_item)
    assert save.read_bytes() == original
    click(614, 490)
    click(89, 490)
    expect("promotion-confirmed", *after_recovery, (44, 392, "已转职"),
           (44, 252, "单位 1   HP 630 / 630   MP 6 / 8"), (44, 354, "等级 1   职业 3   MOV 5"),
           (384, 354, promoted_stats), (384, 444, promoted_combat), (428, 321, "7  --"))
    key("ESC")
    assert save.read_bytes() == original
    expect("shop-entered-battle", *STAGE17, (305, 482, "路线预览"))
    key("ENTER", "TAB", "ENTER")
    expect("shop-saved", *STAGE17, (44, 350, "已保存活动快照"))
    plain = campaign_start_plain()
    struct.pack_into("<I", plain, 0x30CD, 87)
    plain[0x12B9:0x12BD] = bytes((0x80, 7, 0x80, 7))
    plain[0x08B9:0x08BD] = bytes((0x80, 91, 0x80, 91))
    for offset in (0x08A3, 0x12A3):
        plain[offset + 7] = 12
        plain[offset + 0x0C] &= ~0x40
        plain[offset + 0x20:offset + 0x22] = bytes((3, 1))
        struct.pack_into("<2h", plain, offset + 0x37, 268, 132)
        plain[offset + 0x3B] = 5
        struct.pack_into("<h", plain, offset + 0x3E, 3)
        struct.pack_into("<HH", plain, offset + 0x40, 610 if offset == 0x08A3 else 630, 630)
        struct.pack_into("<4h", plain, offset + 0x48, 343, 146, 22, 24)
    struct.pack_into("<H", plain, 0x12E7, 6)
    saved = encrypted_save(plain)[0]
    assert save.read_bytes() == saved
    copyfile(save, save.with_name("preparation.sav"))
    key("ESC", "ENTER", "ENTER", "ENTER")
    expect("shop-load-direct", *STAGE17, (305, 482, "路线预览"), (610, 169, "HP 630"), (610, 190, "MP 6"),
           (520, 448, "单位 0  SIDE 2  ICON 12"), (44, 207, promoted_stats), (44, 169, promoted_combat))
    assert save.read_bytes() == saved
    return saved


def check_campaign(key, click, expect, save, start_mix):
    work = save.parent
    original = save.read_bytes()
    next_save = (work / "next.sav").read_bytes()
    movie_label = (37, 482, "Esc 跳过")

    key("DOWN", "DOWN", "ENTER")
    original = check_preparation(key, click, expect, save)
    expect("campaign-start", *STAGE17, (44, 190, "光标 (0, 0)"), (305, 482, "路线预览"))
    assert save.read_bytes() == original
    start_mix()
    key("SPACE", "DOWN", "F10")
    expect("campaign-mp-item-preview", *STAGE17, (44, 102, "物品 5   MP +2"), (707, 482, "F10 确认使用"))
    key("ESC")
    landing = (44, 190, "光标 (0, 1)")
    expect("campaign-mp-item-canceled", *STAGE17, landing, (305, 482, "F6 到目标待机"))
    key("F9")
    spell_menu = ((205, 230, "法术列表 1/2"), (205, 260, "法术 2   吸收   MP 4   本格射程 2"),
                  (205, 288, "法术 8   回复   MP 8   射程 3"))
    expect("campaign-spell-list", *STAGE17, *spell_menu, landing, (610, 190, "MP 6"), (573, 482, "F9 预览"))
    key("F6", "F10")
    click(255, 292)
    key("ENTER")
    expect("campaign-spell-list-low-mp", *STAGE17, (205, 230, "法术列表 2/2"),
           (44, 114, "Not enough MP for the spell"), landing, (610, 190, "MP 6"))
    key("ESC")
    expect("campaign-spell-list-canceled", *STAGE17, landing, (305, 482, "F6 到目标待机"))
    key("F9", "F9")
    key("F6", "F7", "RIGHT", "TAB")
    drain = (44, 102, "本格施法   影响 2   合计   HP -84   MP -3")
    expect("campaign-drain-preview", *STAGE17, drain, landing, (610, 190, "MP 6"), (573, 482, "F9 施法"),
           pixels=((92, 265, AREA_MARKER), (70, 287, AREA_MARKER)))
    key("ESC")
    expect("campaign-spell-target-canceled", *STAGE17, *spell_menu, landing, (610, 190, "MP 6"))
    assert save.read_bytes() == original
    key("TAB", "UP", "ENTER", "F9")
    expect("campaign-spell-before-swap", *STAGE17, *SPELL_CUE, (610, 190, "MP 5"), pixels=SPELL_FIRST_PIXELS)
    key("ENTER", "F9")
    expect("campaign-spell-blocked-input", *STAGE17, *SPELL_CUE, (610, 190, "MP 5"), (44, 94, "已施法"))
    assert save.read_bytes() == original
    key("ESC")
    expect("campaign-spell-landing", *STAGE17, (44, 190, "光标 (0, 1)"), (305, 482, "行动对白"), (610, 190, "MP 5"))
    key("ENTER")
    pending = ((694, 148, "CD1"), (44, 282, "目标关卡 18  回合 1"), (44, 314, "需要 CD2"))
    expect("campaign-swap", *pending)
    key("ESC")
    expect("campaign-canceled", *STAGE17, (44, 94, "已取消交接"), ENDING_RETRY)
    assert save.read_bytes() == original
    key("PAGEDOWN", "PAGEDOWN")
    expect("campaign-drain-applied", *STAGE17, (44, 190, "光标 (2, 1)"), (610, 169, "HP 300"),
           (610, 190, "MP 0"), (520, 448, "单位 1  SIDE 0  ICON 8"))
    key("F8")
    expect("campaign-retry", *pending)
    key("ENTER")
    shop = ((44, 106, "关卡 18"), (240, 106, "CD2"))
    funds = (552, 106, "资金 150")
    expect("shop-after-swap", *shop, funds, (44, 252, "单位 1   HP 574"), (44, 192, "买入 100"))
    key("TAB", "B")
    expect("shop-cd2-ally-preview", *shop, funds, (44, 252, "单位 3   HP 420"),
           (44, 392, "确认买入 7   交易后资金 50"))
    key("ESC", "H")
    expect("recovery-cd2-ally-preview", *shop, funds, (44, 252, "单位 3   HP 420 / 510   MP 0 / 4"),
           (44, 392, "确认回复   HP +60   MP +4   交易后资金 60"))
    key("ESC", "T")
    expect("tavern-cd2", *shop, funds, TAVERN_LABEL, (37, 482, "返回"), pixels=TAVERN_LAST_PIXELS)
    key("ESC")
    expect("tavern-cd2-skipped", *shop, funds, (44, 252, "单位 3   HP 420 / 510   MP 0 / 4"), (439, 482, "T 酒馆"))
    assert save.read_bytes() == original
    key("ESC")
    print("fdps preparation: CD1 trade and paid recovery saved, tavern completed on CD1 and skipped on CD2")
    round1 = (*STAGE18, (184, 148, "回合 1"))
    expect("campaign-chapter", *round1, (305, 482, "路线预览"))
    assert save.read_bytes() == original
    key("ENTER", "TAB", "ENTER")
    expect("campaign-chapter-saved", *round1, (44, 350, "已保存活动快照"))
    assert save.read_bytes() == next_save
    key("ESC")

    key("SPACE", "F9")
    expect("campaign-area-list", *round1, (205, 260, "法术 7   回复   MP 4   射程 4   区域 4"), (610, 190, "MP 4"))
    key("F9", "TAB")
    healing = ((44, 102, "法术目标 2   影响 2   HP +45~60   MP +1"), (44, 190, "光标 (0, 0)"), (610, 169, "HP 420"),
               (520, 448, "单位 2  SIDE 2  ICON 11"), (573, 482, "F9 施法"))
    expect("campaign-spell-preview", *round1, *healing, pixels=((48, 243, AREA_MARKER), (92, 287, AREA_MARKER)))
    key("ESC", "ESC")
    expect("campaign-spell-canceled", *round1, (44, 190, "光标 (2, 2)"), (610, 169, "HP 574"),
           (610, 190, "MP 4"), (520, 207, "等级 20   EXP 90"), (44, 207, "基础   攻击 260   防御 125   命中 -3"),
           (573, 482, "F9 选法术"))
    assert save.read_bytes() == next_save
    key("F9", "F9", "TAB")
    expect("campaign-heal-spell-reopened", *round1, *healing)
    key("F9")
    expect("campaign-spell-first-frame", *round1, *SPELL_CUE, (610, 190, "MP 3"),
           pixels=(*SPELL_FIRST_PIXELS, (*SPELL_BLEND_POINT, (0, 0, 255))))
    # 在关卡 18 的蓝色底图上叠加半透明黄色，量化结果为调色板第 0 项。
    expect("campaign-spell-later-frame", *round1, *SPELL_CUE, (610, 190, "MP 3"),
           pixels=((268, 232, (16, 32, 48)), (*SPELL_BLEND_POINT, (16, 32, 48))))
    grown = (520, 207, "等级 21   EXP 10")
    grown_stats = (44, 207, "基础   攻击 263   防御 129   命中 3")
    grown_combat = (44, 169, "实战 攻击319 防御163 命中19 回避16")
    expect("campaign-spell-applied", *round1, (44, 94, "已施法"), (610, 169, "HP 605"), (610, 190, "MP 3"),
           grown, grown_stats, grown_combat, (439, 482, "F8 下一回合"))
    key("F8")
    round2 = (*STAGE18, (184, 148, "回合 2"))
    expect("campaign-pursuit-damage", *round2, (44, 190, "光标 (2, 2)"), (610, 169, "HP 581"), grown)
    key("ENTER", "TAB", "ENTER")
    expect("campaign-spell-variance-saved", *round2, (44, 350, "已保存活动快照"))
    varied_save = save.read_bytes()
    settled = finale_plain(campaign_start_plain())
    settled[0x30C3] = 2
    settled[0x12F3:0x12F5] = bytes((1, 1))
    settled[0x12A3 + 0x21] = 21
    settled[0x12A3 + 0x3C] = 10
    struct.pack_into("<2h", settled, 0x12A3 + 0x37, 263, 129)
    struct.pack_into("<h", settled, 0x12A3 + 0x3E, 3)
    struct.pack_into("<4H", settled, 0x12A3 + 0x40, 581, 605, 3, 10)
    struct.pack_into("<4h", settled, 0x12A3 + 0x48, 319, 163, 19, 16)
    hp_offset = 0x1343 + 0x40
    mask = encrypted_save(bytes(len(settled)))[0]
    ally_hp = struct.unpack_from("<H", varied_save, hp_offset)[0] ^ struct.unpack_from("<H", mask, hp_offset)[0]
    assert 465 <= ally_hp <= 480, ally_hp
    struct.pack_into("<4H", settled, hp_offset, ally_hp, 510, 1, 4)
    assert varied_save == encrypted_save(settled)[0]
    save.with_name("varied-heal.sav").write_bytes(varied_save)
    ally = ((44, 190, "光标 (0, 0)"), (520, 448, "单位 2  SIDE 2  ICON 11"))
    key("ESC", "PAGEDOWN")
    expect("campaign-heal-spell-applied", *round2, *ally, (610, 169, f"HP {ally_hp}"), (610, 190, "MP 1"))
    key("PAGEUP")
    key("UP", "LEFT")
    expect("campaign-pursuit-landing", *round2, (44, 190, "光标 (1, 1)"), (610, 169, "HP 360"),
           (520, 448, "单位 1  SIDE 0  ICON 9"))
    key("RIGHT", "DOWN", "SPACE", "F10")
    expect("campaign-item-preview", *round2, (44, 102, "物品 5   HP +24   MP +1"), (707, 482, "F10 确认使用"),
           pixels=((48, 226, TARGET_MARKER), (92, 270, TARGET_MARKER)))
    key("TAB", "ENTER", "F9")
    expect("campaign-item-ally-preview", *round2, *ally, (44, 102, f"物品 5   HP +{510 - ally_hp}   MP +1"),
           (610, 169, f"HP {ally_hp}"), (610, 190, "MP 1"), (707, 482, "F10 确认使用"))
    key("ESC")
    expect("campaign-item-canceled", *round2, (44, 190, "光标 (2, 2)"), (610, 169, "HP 581"), (610, 190, "MP 3"),
           (707, 482, "F10 物品"))
    assert save.read_bytes() == varied_save
    key("F10")
    click(55, 235)
    key("F10")
    expect("campaign-item-applied", *round2, (44, 94, "已使用物品"), (44, 190, "光标 (2, 2)"),
           (610, 169, "HP 581"), (610, 190, "MP 3"), grown)
    ally_recovered = (*ally, (610, 169, "HP 510"), (610, 190, "MP 2"))
    key("PAGEDOWN")
    expect("campaign-item-ally-applied", *round2, *ally_recovered)
    key("PAGEUP", "F8")
    round3 = (*STAGE18, (184, 148, "回合 3"))
    expect("campaign-item-next-turn", *round3, (610, 169, "HP 557"))
    key("ENTER", "TAB", "ENTER")
    expect("campaign-item-saved", *round3, (44, 350, "已保存活动快照"))
    pursued = settled[:]
    pursued[0x30C3] = 3
    pursued[0x12AD:0x12BD] = bytes((0x40, 1, 0x40, 0, 0, 6, 0x80, 222, 0x80, 223, 0x80, 224, 0x80, 231, 0x80, 231))
    struct.pack_into("<H", pursued, 0x12A3 + 0x40, 557)
    struct.pack_into("<4H", pursued, 0x1343 + 0x40, 510, 510, 2, 4)
    saved_round = encrypted_save(pursued)[0]
    assert save.read_bytes() == saved_round
    key("ESC")

    round4 = (*STAGE18, (184, 148, "回合 4"))

    def advance_final_round(name):
        expect(name + "-ready", *round3, (439, 482, "F8 下一回合"))
        key("F8")
        expect(name + "-round4", *round4, (610, 169, "HP 533"))

    def win_final_chapter(name):
        key("SPACE", "F6", "F8")
        expect(name + "-dialogue", *STAGE18, (184, 148, "回合 5"), (305, 482, "过关对白"), (610, 169, "HP 509"))
        key("ENTER")

    key("SPACE", "F6")
    advance_final_round("campaign-won")
    win_final_chapter("campaign-won")
    expect("campaign-missing-ending", *STAGE18, (44, 94, "无法播放过场"),
           (44, 114, "Cannot read CD2 END.VID / END.AUD"), ENDING_RETRY)
    assert save.read_bytes() == saved_round
    soundtrack = work / "install/cd2/END.AUD"
    copyfile(work / "ending-source.aud", soundtrack)
    key("F8")
    expect("campaign-ending-first", movie_label, pixels=((420, 264, (255, 0, 0)),))
    expect("campaign-ending-last", movie_label, pixels=((420, 264, (0, 255, 0)),))
    expect("campaign-ending-return", (37, 248, "新游戏"), (37, 292, "继续"))
    assert save.read_bytes() == saved_round

    key("DOWN", "ENTER")
    expect("campaign-continue-swap", pending[0], (44, 282, "目标关卡 18  回合 3"), pending[2], (37, 482, "确认读取"))
    key("ENTER")
    expect("campaign-saved-chapter", *round3, (610, 169, "HP 557"), (610, 190, "MP 3"), grown, grown_stats,
           (305, 482, "路线预览"))
    key("PAGEDOWN")
    expect("campaign-ally-item-restored", *round3, *ally_recovered)
    key("PAGEUP", "SPACE", "F9", "F9")
    expect("campaign-spell-mp-rejected", *round3, (44, 94, "无法选择法术目标"), (205, 230, "法术列表 1/1"),
           (44, 114, "Not enough MP for the spell"), (610, 190, "MP 3"))
    key("ESC", "F10")
    expect("campaign-item-spent", *round3, (44, 94, "无法选择物品"),
           (44, 114, "The unit has no matching unequipped item"), (610, 169, "HP 557"))

    key("F11", "F10", "ENTER")
    expect("campaign-give-preview", *round3, *ally_recovered, (44, 102, "物品 6   交接"), (707, 510, "F11 确认交接"),
           pixels=((48, 226, TARGET_MARKER),))
    key("ESC")
    expect("campaign-give-canceled", *round3, (44, 190, "光标 (2, 2)"), (707, 510, "F11 交接"))
    assert save.read_bytes() == saved_round
    click(759, 518)
    key("F11")
    expect("campaign-give-applied", *round3, (44, 94, "已交接物品"), (44, 190, "光标 (2, 2)"),
           (610, 169, "HP 557"), (610, 190, "MP 3"))
    key("ENTER", "TAB", "ENTER")
    expect("campaign-give-save-disabled", *round3, (44, 231, "单位已行动，暂无法保存"))
    assert save.read_bytes() == saved_round
    key("ESC")
    advance_final_round("campaign-won-again")
    key("ENTER", "TAB", "ENTER")
    expect("campaign-give-saved", *round4, (44, 350, "已保存活动快照"))
    gifted = bytearray(pursued)
    gifted[0x30C3] = 4
    struct.pack_into("<H", gifted, 0x12A3 + 0x40, 533)
    gifted[0x12B1:0x12BD] = bytes((0x80, 222, 0x80, 223, 0x80, 224, 0x80, 231, 0x80, 231, 0x80, 231))
    gifted[0x1351:0x1353] = bytes((0, 6))
    saved_gift = encrypted_save(gifted)[0]
    assert save.read_bytes() == saved_gift
    key("ESC")
    win_final_chapter("campaign-won-again")
    expect("campaign-skip-first", movie_label, pixels=((420, 264, (255, 0, 0)),))
    key("ESC")
    expect("campaign-skip-return", (37, 248, "新游戏"), (37, 292, "继续"))
    assert save.read_bytes() == saved_gift
    assert soundtrack.read_bytes() == (work / "ending-source.aud").read_bytes()


def check_campaign_start_alias(key, expect, start):
    original = start.read_bytes()
    key("DOWN", "DOWN", "ENTER")
    expect("recovery-only", (44, 154, "回复服务"), (44, 192, "回复费用 200"), (37, 482, "H 回复"))
    key("LEFT", "B", "H")
    expect("recovery-insufficient", (552, 106, "资金 150"), (44, 252, "单位 1   HP 600 / 620   MP 5 / 8"),
           (44, 392, "无法回复"), (44, 420, "Funds change is out of range"))
    key("ESC")
    expect("campaign-alias-start", *STAGE17, (305, 482, "路线预览"))
    key("ENTER", "TAB", "ENTER")
    expect("campaign-alias-rejected", *STAGE17, (44, 350, "无法保存存档"),
           (44, 380, "The campaign start snapshot is read-only"))
    assert start.read_bytes() == original
    key("ESC", "SPACE", "F9")
    expect("campaign-mp-spell-preview", *STAGE17, (44, 102, "法术目标 1   MP +2"), (610, 190, "MP 5"),
           (573, 482, "F9 施法"))
    key("F9")
    spell_error = ((44, 94, "无法播放法术演出"), (44, 114, "Cannot load MISSING.SAF from MISC.VFS"),
                   (520, 169, "已行动"), (610, 169, "HP 600"), (610, 190, "MP 3"))
    expect("campaign-spell-missing-saf", *STAGE17, *spell_error)
    key("F9")
    expect("campaign-spell-missing-no-replay", *STAGE17, *spell_error)
    assert start.read_bytes() == original
    key("ESC", "ESC")
    expect("campaign-alias-return", (37, 248, "新游戏"))


def check_tavern_only(key, click, expect, save):
    start = save.with_name(TAVERN_START_SAVE)
    original = start.read_bytes()
    preparation = ((44, 106, "关卡 17"), (240, 106, "CD1"), (552, 106, "资金 150"), (37, 482, "T 酒馆"))
    key("DOWN", "DOWN", "ENTER")
    expect("tavern-only", *preparation)
    for tag in ("missing", "retry"):
        key("T")
        expect("tavern-only-" + tag, *preparation, (44, 392, "无法显示酒馆对白"),
               (44, 420, "Missing MISSING.TXT in FIELD.VFS"))
    key("ESC")
    expect("tavern-only-battle", *STAGE17, (305, 482, "路线预览"))
    key("SPACE", "RIGHT", "RIGHT", "F9")
    expect("campaign-line-list", *STAGE17, (205, 260, "法术 1   限制   MP 3   单向 2 格"))
    key("F9")
    preview = (44, 102, "法术目标 1   影响 2   本回合无法行动   命中 100%")
    affected = ((92, 265, AREA_MARKER), (92, 287, AREA_MARKER))
    expect("campaign-hinder-preview", *STAGE17, preview, pixels=affected)
    key("ESC")
    expect("campaign-line-canceled", *STAGE17, (44, 190, "光标 (2, 0)"), (610, 190, "MP 6"))
    assert save.read_bytes() == original
    key("F9")
    expect("campaign-line-reselected", *STAGE17, preview, pixels=affected)
    key("F9")
    expect("campaign-hinder-blocked", *STAGE17, (44, 94, "已施法"), (610, 190, "MP 3"), (439, 482, "F8 下一回合"))
    key("F8")
    round6 = (*STAGE17, (184, 148, "回合 6"))
    round7 = (*STAGE17, (184, 148, "回合 7"))
    round8 = (*STAGE17, (184, 148, "回合 8"))
    expect("campaign-hinder-next-round", *round6, (610, 169, "HP 600"), (610, 190, "MP 3"))
    key("SPACE", "LEFT", "LEFT", "F9", "TAB", "ENTER")
    expect("campaign-status-boost-preview", *round6, (44, 102, "法术目标 1   强化 攻击 命中/回避"),
           (44, 169, "实战 攻击284 防御156 命中6 回避-5"), (610, 190, "MP 3"))
    key("F9")
    boosted = (44, 169, "实战 攻击326 防御156 命中21 回避10")
    expect("campaign-status-boost-applied", *round6, (44, 94, "已施法"), boosted, (610, 190, "MP 2"))
    key("F8")
    expect("campaign-status-next-round", *round7, boosted, (610, 190, "MP 2"))
    key("SPACE", "F9")
    expect("campaign-learning-before", *round7, (205, 230, "法术列表 1/3"), (520, 207, "等级 20   EXP 80"))
    key("DOWN", "DOWN", "F9")
    expect("campaign-status-dispel-preview", *round7, (44, 102, "法术目标 1   解除 攻击"),
           (44, 169, "实战 攻击133 防御34 命中5 回避5"))
    key("F9")
    expect("campaign-learning-gained", *round7, (520, 207, "等级 21   EXP 0"), (610, 190, "MP 3"))
    click(96, 252)
    dispelled = (44, 169, "实战 攻击116 防御34 命中5 回避5")
    enemy = (44, 190, "光标 (2, 1)")
    expect("campaign-status-dispel-applied", *round7, enemy, dispelled)
    key("F8")
    expect("campaign-status-save-ready", *round8, enemy, dispelled)
    assert save.read_bytes() == original
    key("ENTER", "TAB", "ENTER")
    expect("campaign-status-saved", *round8, (44, 350, "已保存活动快照"))
    plain = tavern_status_plain()
    plain[0x30C3] = 8
    plain[0x30C8:0x30CA] = bytes((2, 1))
    caster = 0x12A3
    plain[caster + 0x1A:caster + 0x1F] = bytes((15, 0, 0, 0, 0x80))
    plain[caster + 0x21:caster + 0x25] = bytes((21, 1, 0x81, 1))
    plain[caster + 0x3C] = 0
    struct.pack_into("<2h", plain, caster + 0x37, 263, 129)
    struct.pack_into("<h", plain, caster + 0x3E, 3)
    struct.pack_into("<4H4h", plain, caster + 0x40, 605, 625, 3, 10, 330, 161, 27, 16)
    plain[0x12F3 + 0x22] = 0
    struct.pack_into("<4h", plain, 0x12F3 + 0x48, 116, 34, 5, 5)
    # 从 (2, 2) 发起的两次守卫攻击均可打到 (1, 1) 的中立单位。
    struct.pack_into("<H", plain, 0x1393 + 0x40, 420 - 2 * 24)
    saved = encrypted_save(plain)[0]
    assert save.read_bytes() == saved
    key("ESC", "ENTER", "ENTER", "ENTER")
    expect("campaign-status-reloaded", *round8, enemy, dispelled)
    assert save.read_bytes() == saved

    key("UP", "LEFT", "LEFT", "SPACE", "DOWN", "DOWN", "F9", "DOWN", "DOWN", "DOWN", "ENTER")
    expect("campaign-revive-blocked", *round8, (44, 94, "无法选择法术目标"),
           (44, 114, "No targets in the spell range"), (205, 344, "法术 4   复活   MP 2   射程 2"))
    key("ESC", "UP", "UP", "F9", "DOWN", "DOWN", "DOWN", "ENTER")
    ally_cell = (44, 190, "光标 (0, 2)")
    ally_label = (520, 448, "单位 4  SIDE 2  ICON 11")
    expect("campaign-revive-preview", *round8, ally_cell, ally_label, (610, 169, "HP 0"),
           (44, 102, "法术目标 1   复活   HP +42"), pixels=((48, 271, TARGET_MARKER),))
    key("ESC")
    expect("campaign-revive-canceled", *round8, (44, 190, "光标 (0, 0)"),
           (205, 230, "法术列表 4/5"), (610, 190, "MP 3"))
    assert save.read_bytes() == saved
    key("F9", "F9", "DOWN", "DOWN")
    revived = (610, 169, "HP 42")
    expect("campaign-revive-applied", *round8, ally_cell, ally_label, revived, (610, 190, "MP 7"),
           (520, 169, "已行动"), pixels=((48, 285, AREA_MARKER),))
    key("F8")
    round9 = (*STAGE17, (184, 148, "回合 9"))
    expect("campaign-revive-next-round", *round9, ally_cell, ally_label, revived)
    key("ENTER", "TAB", "ENTER")
    expect("campaign-revive-saved", *round9, (44, 350, "已保存活动快照"))
    plain[0x30C3] = 9
    plain[0x30C8:0x30CA] = bytes((0, 2))
    plain[caster + 0x3C] = 20
    struct.pack_into("<H", plain, caster + 0x44, 1)
    struct.pack_into("<H", plain, 0x1393 + 0x40, 420 - 3 * 24)
    plain[0x13E3 + 5] = 0x40
    struct.pack_into("<H", plain, 0x13E3 + 0x40, 42)
    saved = encrypted_save(plain)[0]
    assert save.read_bytes() == saved
    key("ESC", "ENTER", "ENTER", "ENTER", "SPACE")
    expect("campaign-revive-reloaded", *round9, ally_cell, ally_label, revived,
           (305, 482, "F6 待机"), pixels=((48, 285, AREA_MARKER),))
    assert save.read_bytes() == saved
    key("ESC", "UP", "UP", "SPACE", "F9", "UP", "ENTER")
    expect("campaign-miss-preview", *round9, (44, 102, "法术目标 2   命中 0%"), (610, 190, "MP 1"))
    key("F9", "F9")
    expect("campaign-miss-committed", *round9, (44, 94, "法术未命中"), (520, 169, "已行动"), (610, 190, "MP 0"))
    click(96, 252)
    expect("campaign-miss-target", *round9, enemy, (610, 169, "HP 360"))
    assert save.read_bytes() == saved
    assert start.read_bytes() == original
    key("ESC", "ESC")
    expect("tavern-only-return", (37, 248, "新游戏"))


def check_campaign_pcm(path):
    with wave.open(str(path), "rb") as wav:
        assert (wav.getnchannels(), wav.getsampwidth(), wav.getframerate()) == (2, 2, 48000)
        data = array("h", wav.readframes(wav.getnframes()))
    if sys.byteorder != "little":
        data.byteswap()
    left = data[::2]
    assert left == data[1::2] and not any(left[-256:])
    runs = [(level, sum(1 for _ in samples)) for level, samples in groupby(left) if level]
    level = (ENDING_LEVEL - 128) * 256
    attack_level = (192 - 128) * 256
    spell_level = (160 - 128) * 256
    assert [value for value, _ in runs] == [spell_level] * 2 + [attack_level] * 4 + [level, attack_level, attack_level, level], runs
    spell_frames = [count for value, count in runs if value == spell_level]
    assert 0 < spell_frames[0] < 96000 and 91200 < spell_frames[1] < 105600, runs
    full, skipped = [count for value, count in runs if value == level]
    attack_frames = [count for value, count in runs if value == attack_level]
    assert all(48000 * .9 < count < 48000 * 1.5 for count in attack_frames), runs
    assert abs(full - MOVIE_SECONDS * 48000) <= 1 and 0 < skipped < full, runs
    return {"complete_frames": full, "skipped_frames": skipped, "level_s16": level,
            "spell_frames": spell_frames, "attack_frames": attack_frames}
