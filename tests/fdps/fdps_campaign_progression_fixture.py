"""Play an authored campaign across both discs and two desktop launches."""
import os
import struct
import subprocess

from disc_fixture import HDD_ASSETS, pack
from fd2_app_mix_capture import fact
from fdps_campaign_fixture import make_movie
from fdps_campaign_handoff_fixture import ACTORS, FUNDS, ROSTER, UNIT_SIZE, stage_image, unit
from fdps_resume_fixture import make_target_install
from fdps_save_fixture import encrypted_save


def make_progression(work):
    install = work / "install"
    for disc, colors in ((1, ((0, 0, 63),)), (2, ((63, 0, 0), (0, 63, 0)))):
        directory = install / f"cd{disc}"
        directory.mkdir(parents=True)
        (directory / "PACK.VFS").write_bytes(pack(str(disc).encode()))
        make_movie(directory / "END.VID", directory / "END.AUD", colors, 128 + disc * 16)
    for name in HDD_ASSETS:
        (install / name).write_bytes(b"authored campaign fixture")
    make_target_install(install, with_round_events=True)

    templates = work / "templates"
    templates.mkdir()
    images = {}
    for stage, cell in ((15, (0, 0)), (17, (0, 1)), (18, (1, 0)), (27, (2, 1))):
        first = stage == 15
        actor = unit(7, 2, cell, icon=7 if first else 8, hp=357 if first else 48, mark=stage)
        actor[0x21] = 9 if first else 1
        struct.pack_into("<hhBBxh", actor, 0x37, 30, 20, 3, 35 if first else 0, 25)
        struct.pack_into("<4h", actor, 0x48, 30, 20, 25, 25)
        image = images[stage] = stage_image(stage, 1, cell, (actor,), (actor,), 100 if first else 800)
        (templates / f"{stage}.sav").write_bytes(encrypted_save(image)[0])

    config = work / "campaign.cfg"
    config.write_text(
        "[paths]\ngame_dir = install\nsave_path = played.sav\n"
        "\n[campaign]\nstart_save = templates/15.sav\n"
        "\n[battle.15]\nvictory = reach 0,1\nnext_save = templates/17.sav\ncarry = party\n"
        "\n[cell.15.0.1.1]\nfunds_delta = 17\n"
        "\n[battle.17]\nvictory = reach 0,2\nnext_save = templates/18.sav\ncarry = party\n"
        "\n[cell.17.0.2.1]\nfunds_delta = 31\n"
        "\n[battle.18]\nvictory = reach 2,0\nnext_save = templates/27.sav\ncarry = party\n"
        "\n[cell.18.2.0.1]\nfunds_delta = 43\n"
        "\n[battle.27]\nvictory = reach 2,2\nending = END\n",
        encoding="utf-8",
    )
    save = work / "played.sav"
    save.write_bytes(encrypted_save(images[15])[0])

    expected = {}
    for stage, funds in ((18, 148), (27, 191)):
        target = images[stage]
        # Preserve the unused actor records, unknown header bytes and three manual slots.
        merged = images[15].copy()
        merged[:ACTORS + UNIT_SIZE] = target[:ACTORS + UNIT_SIZE]
        merged[0x30A3:0x30D5] = target[0x30A3:0x30D5]
        for offset in (ROSTER, ACTORS):
            source = images[15]
            for start, stop in ((7, 8), (0x0A, 0x1A), (0x21, 0x22), (0x3C, 0x3D), (0x40, 0x42)):
                merged[offset + start:offset + stop] = source[offset + start:offset + stop]
        struct.pack_into("<I", merged, FUNDS, funds)
        expected[stage] = encrypted_save(merged)[0]

    sources = [config, *sorted(templates.glob("*.sav")), *sorted(path for path in install.rglob("*") if path.is_file())]
    return config, save, expected, sources


def check_progression(app, work, launch, report):
    config, save, expected, sources = make_progression(work)
    initial = save.read_bytes()
    report["sources"] = list(map(fact, sources))
    report["saves"] = {}
    env = {key: value for key, value in os.environ.items() if key not in ("FDPSSDL_CONFIG", "FDPSSDL_SAVE_PATH")}

    def cli(*args, error=None):
        result = subprocess.run([app, "--config", config, *args], cwd=work, env=env, capture_output=True,
                                encoding="utf-8", timeout=10)
        if error:
            assert result.returncode == 1 and error in result.stderr, result
        else:
            assert result.returncode == 0, result
        return result.stdout.splitlines()

    report["preflight"] = cli("--check-campaign")
    assert report["preflight"] == ["stage=15 disc=CD1", "stage=17 disc=CD1", "stage=18 disc=CD2",
                                    "stage=27 disc=CD2 ending=END", "campaign stages=4"]
    # Verify the same write protection for both CLI writers. Use an alias for the existing template.
    cli("--update-save", "templates/15.sav", "active", str(work / "templates/17.sav"),
        error="campaign stage snapshot is read-only")
    cli("--merge-save", "played.sav", "templates/15.sav", "active", "templates/27.sav",
        error="campaign stage snapshot is read-only")
    assert save.read_bytes() == initial

    menu = ((37, 248, "新游戏"), (37, 292, "继续"))
    target = ((44, 282, "目标关卡 18  回合 1"), (44, 314, "需要 CD2"))

    def ready(stage, disc, cell):
        return ((44, 148, f"关卡 {stage}"), (694, 148, f"CD{disc}"), (184, 148, "回合 1"),
                (44, 190, f"光标 ({cell[0]}, {cell[1]})"), (610, 169, "HP 357"),
                (520, 448, "单位 0  SIDE 2  ICON 7"), (305, 482, "路线预览"))

    def move(key, click, expect, stage, direction):
        key("SPACE")
        key(direction)
        expect(f"route-{stage}", (305, 482, "F6 到目标待机"))
        click(352, 486)

    def save_stage(key, click, expect, stage):
        key("ENTER")
        click(207, 489)
        expect(f"saved-{stage}", (44, 148, f"关卡 {stage}"), (44, 350, "已保存活动快照"))
        actual = save.read_bytes()
        assert actual == expected[stage], f"stage {stage} save differs from independent encoding"
        (work / f"saved-{stage}.sav").write_bytes(actual)
        report["saves"][stage] = fact(work / f"saved-{stage}.sav")
        key("ESC")

    with launch("new-game", config, save) as (key, click, expect, _):
        expect("new-game-menu", *menu)
        click(74, 253)
        expect("stage-15", *ready(15, 1, (0, 0)))
        move(key, click, expect, 15, "DOWN")
        expect("stage-17", *ready(17, 1, (0, 1)))
        assert save.read_bytes() == initial
        move(key, click, expect, 17, "DOWN")
        expect("victory-disc-change", (44, 148, "关卡 17"), (694, 148, "CD1"), *target,
               (37, 482, "进入下一关"))
        key("ENTER")
        expect("stage-18", *ready(18, 2, (1, 0)))
        assert save.read_bytes() == initial
        save_stage(key, click, expect, 18)
        key("ESC")
        key("ESC")
        expect("before-exit-menu", *menu)
    assert cli("--check-resume", "played.sav") == ["stage=18 turn=1 units=1 roster=1 disc=CD2"]

    with launch("continue", config, save) as (key, click, expect, capture):
        expect("continue-menu", *menu)
        click(74, 297)
        expect("continue-disc-change", (694, 148, "CD1"), *target, (37, 482, "确认读取"))
        key("ENTER")
        expect("stage-18-restored", *ready(18, 2, (1, 0)))
        assert save.read_bytes() == expected[18]
        move(key, click, expect, 18, "RIGHT")
        expect("stage-27", *ready(27, 2, (2, 1)))
        assert save.read_bytes() == expected[18]
        save_stage(key, click, expect, 27)
        expect("final-stage-ready", *ready(27, 2, (2, 1)))
        with capture("ending"):
            move(key, click, expect, 27, "DOWN")
            expect("ending-first", (37, 482, "Esc 跳过"), pixels=((420, 264, (255, 0, 0)),))
            expect("ending-last", (37, 482, "Esc 跳过"), pixels=((420, 264, (0, 255, 0)),))
        expect("ending-menu", *menu)
        assert save.read_bytes() == expected[27]

    assert cli("--check-resume", "played.sav") == ["stage=27 turn=1 units=1 roster=1 disc=CD2"]
    assert list(map(fact, sources)) == report["sources"]
    print(f"fdps campaign progression: 4 stages, 2 launches, {len(report['checkpoints'])} checkpoints, "
          f"2 x {len(initial)} save bytes match, {len(sources)} inputs unchanged; CD2 ending completed")
