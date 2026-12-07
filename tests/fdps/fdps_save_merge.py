"""Verify preservation and publication through the fdpssdl save command."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import subprocess
import sys
import tempfile

from fdps_save_fixture import SAVE_BYTES, encrypted_save


def run(app, native, build):
    repo = Path(__file__).resolve().parents[2]
    if build.is_relative_to((repo / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    env = dict(os.environ, FDPSSDL_SAVE_PATH="unused-override.sav")
    base = bytearray((i * 11 + 33) % 256 for i in range(SAVE_BYTES))
    source = bytearray((i * 17 + 69) % 256 for i in range(SAVE_BYTES))
    base[0x30C3:0x30C6] = bytes((4, 96, 2))
    base[0x30CC] = 32
    source[0x30C3:0x30C6] = bytes((12, 2, 28))
    source[0x30CC] = 1
    slots = (0x312B, 0x3B53, 0x457B)
    for i, start in enumerate(slots):
        base[start + 0xA00:start + 0xA02] = bytes((i, 1))
        source[start + 0xA00:start + 0xA02] = bytes((i + 26, 32))

    def expected(*regions, initial=base):
        data = bytearray(initial)
        for start, end in regions:
            data[start:end] = source[start:end]
        return encrypted_save(data)[0]

    active_regions = ((0, 0x1343), (0x30A3, 0x30D5))
    slot_regions = tuple((at, at + 0xA0A) for at in slots)
    active = expected(*active_regions)
    manual = [expected(region) for region in slot_regions]
    baseline = encrypted_save(base)[0]
    backup = encrypted_save(source)[0]

    with tempfile.TemporaryDirectory(prefix="fdps-save-merge-", dir=build) as temporary:
        work = Path(temporary).resolve(strict=True)
        assert work.is_relative_to(build)
        for directory in ("install", "disc-one", "disc-two", "original_game"):
            (work / directory).mkdir()
        (work / "disc-one/nested").mkdir()
        files = {}

        def write(name, data):
            (work / name).write_bytes(data)
            files[name] = bytes(data)
            return name

        settings = write("paths.cfg", b"[paths]\ngame_dir=install\ncd1_dir=disc-one\ncd2_dir=disc-two\n"
                                      b"save_path=configured.sav\n")
        base_path = write("现有 存档.sav", baseline)
        source_path = write("存档 备份.sav", backup)

        def invoke(entry, output, base_file=base_path, source_file=source_path):
            return subprocess.run([str(app), "--config", settings, "--merge-save", base_file,
                                   source_file, entry, output], cwd=work, env=env, capture_output=True,
                                  encoding="utf-8", timeout=10)

        def update(entry, output=None, source_file=source_path, use_override=True):
            args = [str(app), "--config", settings, "--update-save", source_file, entry]
            if output is not None:
                args.append(output)
            update_env = env if use_override else dict(env, FDPSSDL_SAVE_PATH="")
            return subprocess.run(args, cwd=work, env=update_env, capture_output=True,
                                  encoding="utf-8", timeout=10)

        def record_update(result, output, data):
            assert result.returncode == 0, result
            assert (work / output).read_bytes() == data, output
            files[output] = data
            files[output + ".lock"] = b""

        def reject_update(entry, output, diagnostic, **inputs):
            result = update(entry, output, **inputs)
            assert result.returncode == 1 and diagnostic in result.stderr, result

        def merge(entry, output, data):
            result = invoke(entry, output)
            assert result.returncode == 0, result
            assert (work / output).read_bytes() == data, output
            files[output] = data
            inspected = subprocess.run([str(app), "--no-config", "--check-save", output], cwd=work,
                                       env=env, capture_output=True, encoding="utf-8", timeout=10)
            assert inspected.returncode == 0, inspected

        merge("active", "活动 恢复.sav", active)
        for index, data in enumerate(manual, 1):
            merge(str(index), f"slot-{index}.sav", data)
        same = invoke("active", "same-content.sav", source_file=base_path)
        assert same.returncode == 0 and (work / "same-content.sav").read_bytes() == baseline, same
        files["same-content.sav"] = baseline

        def reject(entry, output, diagnostic, want=1, **inputs):
            result = invoke(entry, output, **inputs)
            assert result.returncode == want and diagnostic in result.stderr, result
            if output not in files:
                assert not (work / output).exists(), output

        reject("4", "unused.sav", "Select active or manual slot", want=2)
        reject("active", base_path, "Cannot publish new output save")
        reject("1", source_path, "Cannot publish new output save")
        reject("active", "bad.sav", "Base save file not found", base_file="missing.sav")
        truncated = write("truncated.sav", backup[:-1])
        reject("1", "bad.sav", "Source save expected 22987 bytes", source_file=truncated)
        damaged = bytearray(baseline)
        damaged[0x59C7] ^= 1
        corrupt = write("corrupt.sav", damaged)
        reject("active", "bad.sav", "Base save checksum mismatch", base_file=corrupt)
        empty = write("empty.sav", encrypted_save(b"\xff" * SAVE_BYTES)[0])
        reject("active", "bad.sav", "Source save entry is empty", source_file=empty)
        reject("3", "bad.sav", "Source save entry is empty", source_file=empty)
        bad_count = bytearray(source)
        bad_count[0x30C4] = 97
        bad_count[0x4F7C] = 33
        invalid = write("bad-count.sav", encrypted_save(bad_count)[0])
        reject("active", "bad.sav", "Source save entry has an invalid count", source_file=invalid)
        reject("3", "bad.sav", "Source save entry has an invalid count", source_file=invalid)
        for directory in ("install", "disc-one", "disc-two", "original_game"):
            reject("1", directory + "/output.sav", "protected or inaccessible output path")
            reject_update("1", directory + "/output.sav", "protected or inaccessible output path")
        reject_update("1", "DISC-ONE/nested/output.sav", "protected or inaccessible output path")
        alias = work / "disc-alias"
        if os.name == "nt":
            subprocess.run(["cmd", "/d", "/c", "mklink", "/J", alias.name, "disc-one"], cwd=work,
                           capture_output=True, check=True, timeout=10)
        else:
            alias.symlink_to(work / "disc-one", target_is_directory=True)
        try:
            reject("active", "disc-alias/output.sav", "protected or inaccessible output path")
            reject_update("active", "disc-alias/output.sav", "protected or inaccessible output path")
        finally:
            if os.name == "nt":
                alias.rmdir()
            else:
                alias.unlink()

        with ThreadPoolExecutor(max_workers=2) as pool:
            attempts = list(pool.map(lambda part: invoke(part, "shared-output.sav"), ("active", "3")))
        assert sorted(result.returncode for result in attempts) == [0, 1], attempts
        winner = 0 if attempts[0].returncode == 0 else 1
        assert "Cannot publish new output save" in attempts[1 - winner].stderr, attempts
        files["shared-output.sav"] = (active, manual[2])[winner]

        first_active = bytearray(SAVE_BYTES)
        for mark in (0x3B2B, 0x4553, 0x4F7B, 0x59A3):
            first_active[mark] = 0xFF
        unicode_target = "当前 存档.sav"
        record_update(update("active", unicode_target), unicode_target, expected(*active_regions, initial=first_active))
        record_update(update("2", unicode_target), unicode_target,
                      expected(*active_regions, slot_regions[1], initial=first_active))
        first_manual = b"\xff" * SAVE_BYTES
        new_slot2 = expected(slot_regions[1], initial=first_manual)
        record_update(update("1"), env["FDPSSDL_SAVE_PATH"], expected(slot_regions[0], initial=first_manual))
        record_update(update("2", use_override=False), "configured.sav", new_slot2)
        if not (work / "DISC-ONE").exists():
            (work / "DISC-ONE").mkdir()
            distinct = "DISC-ONE/allowed.sav"
            record_update(update("2", distinct), distinct, new_slot2)

        target = write("held-target.sav", baseline)
        record_update(update("active", target), target, active)
        with subprocess.Popen([str(native), "--hold-lock", target + ".lock"], cwd=work,
                              stdin=subprocess.PIPE, stdout=subprocess.PIPE, encoding="utf-8") as owner:
            with ThreadPoolExecutor(max_workers=1) as pool:
                try:
                    assert pool.submit(owner.stdout.readline).result(timeout=5) == "ready\n"
                    reject_update("2", str(work / target), "Cannot lock save for update")
                    assert (work / target).read_bytes() == active
                finally:
                    owner.kill()
                    owner.wait(timeout=5)
        record_update(update("2", target), target, expected(*active_regions, slot_regions[1]))
        record_update(update("3", target), target, expected(*active_regions, *slot_regions[1:]))

        parallel = write("parallel-target.sav", baseline)
        entries = ("active", "2")
        with ThreadPoolExecutor(max_workers=2) as pool:
            attempts = list(pool.map(lambda entry: update(entry, parallel), entries))
        for entry, result in zip(entries, attempts):
            if result.returncode != 0:
                assert result.returncode == 1 and "Cannot lock save for update" in result.stderr, result
                result = update(entry, parallel)
            assert result.returncode == 0, result
        both = expected(*active_regions, slot_regions[1])
        assert (work / parallel).read_bytes() == both
        files[parallel] = both
        files[parallel + ".lock"] = b""

        reject_update("3", corrupt, "checksum mismatch")
        files[corrupt + ".lock"] = b""
        reject_update("active", "invalid-source.sav", "is empty", source_file=empty)
        occupied = write("occupied.sav", baseline)
        write(occupied + ".lock", b"keep this file")
        reject_update("active", occupied, "Cannot lock save for update")
        assert {p.relative_to(work).as_posix(): p.read_bytes() for p in work.rglob("*") if p.is_file()} == files


if __name__ == "__main__":
    run(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
