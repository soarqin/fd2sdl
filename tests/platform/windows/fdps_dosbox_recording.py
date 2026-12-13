"""Record a verified original FDPS run in an isolated DOSBox-X copy."""
import json
import os
from pathlib import Path
import shutil
from struct import unpack_from
import sys
import tempfile
import time

from launcher_windows_test import ROOT
from fd2_app_mix_capture import fact
sys.path.insert(0, str(ROOT / "tests/fdps"))
from original_resources import verify
from run_original_comparison import Capture, running


class FieldSnapshotUnavailable(ValueError):
    """当前快照中尚未找到指定关卡的战场数据。"""


def read_field_snapshot(rpc, install, work, name, stage, count, *, reward_icon=None, roster_file=None, terrain_clock=False,
                        item_result=False, item_columns=4):
    from fdps.check_le import read_model
    _, objects, _, raw, _ = read_model((install / "FDPS.EXE").read_bytes())
    ram, capture = rpc.snapshot(work, name, explicit_selectors=True)
    assert capture["view_linear_base"] == 0
    # 原程序会将正在使用的剧本名改成大写。每次按三组同对象的文件名和当前地图定位。
    sites = (0x62200, 0x61ff0, 0x620ec)
    signatures = [bytes(raw[at:at + 64]).lower() for at in sites]
    folded = ram.lower()
    candidates = []
    pos = folded.find(signatures[0])
    while pos >= 0:
        delta = pos - sites[0]
        if all(folded[at + delta:at + delta + len(sig)] == sig for at, sig in zip(sites, signatures, strict=True)):
            if unpack_from("<I", ram, 0x69cf4 + delta)[0] == stage and unpack_from("<I", ram, 0x60150 + delta)[0] == count:
                candidates.append(delta)
        pos = folded.find(signatures[0], pos + 1)
    if not candidates:
        raise FieldSnapshotUnavailable(f"field stage {stage}, {count} actors not present in {name}")
    assert len(candidates) == 1, candidates
    delta = candidates[0]
    start = unpack_from("<I", ram, 0x69cd8 + delta)[0]
    units = ram[start:start + 80 * count]
    assert len(units) == 80 * count
    state = {"data_base": objects[1].relbase + delta, "actor_table": start, "turn": unpack_from("<I", ram, 0x69ce8 + delta)[0],
             "map_state": list(ram[0x640d8 + delta:0x640f8 + delta]), "result": unpack_from("<I", ram, 0x69da0 + delta)[0]}
    if terrain_clock:
        # sub_2EAB0 @0x2eab0 在切换地图时沿用色带位置。记录等键页的相位和上次写入时钟。
        state.update(terrain_phase=unpack_from("<I", ram, 0x69d24 + delta)[0],
                     terrain_clock=unpack_from("<I", ram, 0x69d20 + delta)[0], actors=count)
        # sub_2BEB0 @0x2beb0 在复制视口后更新等待时钟。镜头可停在非整格位置。
        state.update(world_clock=unpack_from("<I", ram, 0x69d10 + delta)[0],
                     camera_px=[unpack_from("<I", ram, at + delta)[0] for at in (0x69ce4, 0x69ce0)],
                     cursor_px=[unpack_from("<I", ram, at + delta)[0] for at in (0x69cd4, 0x69ccc)])
        # sub_2CDA0 @0x2cda0 同一刻只推进一次小像。每 25 次推进才切换下一枚状态标记。
        state.update(game_tick=unpack_from("<I", ram, 0x69d64 + delta)[0],
                     actor_clock=unpack_from("<I", ram, 0x69d18 + delta)[0],
                     actor_pose=unpack_from("<I", ram, 0x69cc8 + delta)[0],
                     status_tick=unpack_from("<I", ram, 0x69d1c + delta)[0],
                     status_index=unpack_from("<I", ram, 0x60168 + delta)[0])
    if item_result:
        assert 4 <= item_columns <= 200 and item_columns % 4 == 0
        # sub_1F510 / sub_1F690 写四列浮字，sub_1F340 播完后只清空计数。
        state.update(cursor=[unpack_from("<I", ram, at + delta)[0] // 24 for at in (0x69cd4, 0x69ccc)],
                     map_size=list(unpack_from("<HH", ram, unpack_from("<I", ram, 0x60144 + delta)[0])),
                     camera=[unpack_from("<I", ram, at + delta)[0] // 24 for at in (0x69ce4, 0x69ce0)],
                     random_state=unpack_from("<I", ram, 0x6039c + delta)[0],
                     glyphs=list(ram[0x642b0 + delta:0x642b0 + delta + item_columns]),
                     targets=list(ram[0x641e8 + delta:0x641e8 + delta + item_columns]))
    if roster_file is not None:
        # sub_23980 @0x23980 以 0x64114 的名册条数遍历 0x64108 指向的 80 字节记录。
        party = unpack_from("<I", ram, 0x64108 + delta)[0]
        members = unpack_from("<I", ram, 0x64114 + delta)[0]
        assert 0 < members <= 32 and 0 < party <= len(ram) - 80 * members
        roster_file.write_bytes(ram[party:party + 80 * members])
        state.update(roster_count=members, roster=roster_file.name, roster_table=party, actors=count)
    if reward_icon is not None:
        from fdps.index_inputs import iter_resources
        tables = dict(iter_resources(install / "MISC.VFS", ".DAT"))
        enemy = unpack_from("<I", ram, 0x63fd4 + delta)[0]
        at = enemy + (reward_icon - 60) * 10 + 9
        enemies = tables["MISC.VFS/ENEMYDAT.DAT"]
        assert 0 < at < enemy and ram[enemy:enemy + len(enemies)] == enemies
        # 原版对友方图标的敌人也从同一基址索引。逐表匹配实机字节，识别相邻数据的真实来源。
        resources = []
        for path, data in tables.items():
            if len(data) < 16:
                continue
            pos = ram.find(data, max(0, at - len(data) + 1), at + len(data))
            if pos >= 0 and pos <= at < pos + len(data):
                resources.append({"path": path, "offset": at - pos, "size": len(data)})
        state["experience_source"] = {"icon": reward_icon, "at": at, "enemy_table": enemy,
                                      "byte": ram[at], "resources": resources}
    dump = Path(capture["path"]).resolve(strict=True)
    assert dump.parent == work and dump.name.casefold() == f"{name}-ram.bin"
    dump.unlink()
    return units, state


def save_from_field(controls, save, fixture):
    initial = fixture.read_bytes()
    assert save.read_bytes() == initial
    for value in ("ENTER", "ENTER", "LEFT", "ENTER", "ENTER"):
        controls.key(value)
        time.sleep(.42)
    deadline = time.monotonic() + 7
    while time.monotonic() < deadline:
        current = save.read_bytes()
        if len(current) == len(initial) and current != initial:
            return
        time.sleep(.05)
    raise AssertionError(("active save did not change", controls.artifacts))


class DuplicateOriginalOutcome(Exception):
    """这次正常游戏结果已有录制，丢弃本次副本后重新取样。"""


def record_game(driver, emulator, install, cue, reference, output, fixture, inputs, *,
                disc, cycles, case, capture, receipt="report.json", next_cue=None, saved_evidence=None, rpc=None,
                guest_date=None, debugger=False):
    root = (ROOT / "build/test-artifacts").resolve(strict=True)
    assert output.is_relative_to((root / "dosbox-reference/fdps").resolve(strict=True)) and not output.exists()
    runs = (root / "runs").resolve(strict=True)
    assert all(not runs.is_relative_to(p) and not output.is_relative_to(p) for p in
               (install, cue.parent, reference, (ROOT / "original_game").resolve()))
    identity = json.loads((ROOT / "docs/fdps/reference-identity.json").read_bytes())
    base = json.loads((reference / receipt).read_bytes())
    program = next(row for row in base["sources"] if Path(row["path"]).name.lower() == "dosbox-x.exe")
    cues = [(disc, cue)] if next_cue is None else [(disc, cue), (3 - disc, next_cue)]
    optical = []
    for number, sheet in cues:
        assert not runs.is_relative_to(sheet.parent) and not output.is_relative_to(sheet.parent)
        for path, kind in ((sheet, "cue"), (sheet.with_suffix(".bin"), "bin")):
            assert path.name.casefold() not in {prior.name.casefold() for prior in optical}
            inputs.append((path, identity["disc"][str(number)][kind]))
            optical.append(path)
    inputs += [(emulator, {"sha256": program["sha256"], "size": emulator.stat().st_size}), (driver, fact(driver))]
    files = [p for p in install.iterdir() if p.is_file() and p.name.upper() != "FDE.SAV"]
    for source in files:
        assert source.resolve(strict=True).parent == install
        entry = identity["installation"].get(source.name, None)
        inputs.append((source, entry if entry is not None else fact(source)))
    verify(inputs)
    initial = fixture.read_bytes() if fixture else None
    work = Path(tempfile.mkdtemp(prefix=f"fdps-native-{case}-", dir=runs)).resolve(strict=True)
    assert work.parent == runs
    game, media, evidence = (work / name for name in ("dos", "media", "evidence"))
    for folder in (game, media, evidence):
        folder.mkdir()
    report = {"case": case, "passed": False, "fixture": fact(fixture) if fixture else None,
              "sources": [dict(path=str(path), sha256=row["sha256"]) for path, row in inputs],
              "keys": [], "processes": [], "captures": {}}
    duplicate = False
    try:
        for path in files:
            shutil.copyfile(path, game / path.name)
        for path in optical:
            shutil.copyfile(path, media / path.name)
        save = game / "FDE.SAV"
        if initial is not None:
            save.write_bytes(initial)
        config = evidence / "dosbox.conf"
        images = " ".join(f'"{media / sheet.name}"' for _, sheet in cues)
        rpc_setting = f"mcp_server={rpc.port}\n" if rpc else ""
        debug_log = f"[log]\nlogfile={work / 'dosbox.log'}\n" if debugger else ""
        date_format = "[config]\ncountry=1\n" if guest_date else ""
        set_date = f"date {guest_date:%m/%d/%Y}\ndate /t > GUEST.TXT\n" if guest_date else ""
        config.write_text(f"""[sdl]
fullscreen=false
output=surface
showmenu=true
autolock=false
waitonerror=false
[dosbox]
machine=svga_s3
memsize=16
quit warning=false
{rpc_setting}[render]
aspect=false
scaler=normal2x
[cpu]
core=normal
cycles=fixed {cycles}
[mixer]
nosound=true
{debug_log}{date_format}[autoexec]
imgmount I {images} -t iso
mount C "{game}"
C:
{set_date}FDPS.EXE
exit
""", encoding="utf-8")
        argv = [str(emulator), "-conf", str(config)]
        if not debugger:
            argv.append("-noconsole")
        with running(argv, work, os.environ.copy(), work / "dosbox.log", driver, report["processes"],
                     hidden_console=debugger) as process:
            if rpc:
                rpc.bind(process)
            controls = Capture(driver, process, work, report["keys"])
            states = capture(controls, save, evidence, report)
            if guest_date:
                actual_date = (game / "GUEST.TXT").read_text(encoding="ascii").strip()
                assert actual_date == guest_date.strftime("%m/%d/%Y"), actual_date
                report["guest_date"] = guest_date.isoformat()
            if saved_evidence:
                assert initial is not None and save.read_bytes() != initial
                assert save.read_bytes() == (evidence / saved_evidence).read_bytes()
                report["saved"] = {**fact(evidence / saved_evidence), "path": str(output / saved_evidence)}
            elif initial is None:
                assert not save.exists()
                report["saved"] = None
            else:
                assert save.read_bytes() == initial
                report["saved"] = fact(save)
        verify(inputs)
        report.update(passed=True, states=states)
        shutil.copyfile(work / "dosbox.log", evidence / "dosbox.log")
        (evidence / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
        sums = [f"{fact(p)['sha256']}  {p.relative_to(evidence).as_posix()}" for p in sorted(evidence.rglob("*")) if p.is_file()]
        (evidence / "SHA256SUMS").write_text("\n".join(sums) + "\n", encoding="ascii")
        evidence.rename(output)
        print(output, flush=True)
    except DuplicateOriginalOutcome:
        duplicate = True
        raise
    finally:
        cleanup_errors = []
        for scratch in (game, media):
            try:
                if scratch.exists():
                    assert scratch.resolve(strict=True).parent == work
                    shutil.rmtree(scratch)
            except Exception as exc:
                cleanup_errors.append(f"{scratch.name}: {exc!r}")
        if cleanup_errors:
            report["cleanup_errors"] = cleanup_errors
        if duplicate or (report["passed"] and output.is_dir() and not cleanup_errors):
            assert work.resolve(strict=True).parent == runs
            shutil.rmtree(work)
        else:
            (work / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
            print("Diagnostic WGC and input receipts:", work, flush=True)
