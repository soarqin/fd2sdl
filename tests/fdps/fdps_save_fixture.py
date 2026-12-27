"""Check the fdpssdl read-only save command with synthetic containers."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile


SAVE_BYTES = 0x59CB
CHECKSUM = 0x59C7


def encrypted_save(plain):
    data = bytearray(plain)
    checksum = sum(data[:CHECKSUM])
    data[CHECKSUM:] = checksum.to_bytes(4, "little")
    state = 0x00A5
    for i in range(len(data)):
        state = (state + 0x9014) % 65536
        state = (state * 8) % 65536 + state // 8192
        data[i] ^= state % 256
    return bytes(data), f"checksum=0x{checksum:08x}"


def title_save():
    """只触发 sub_2A2B0 的有档菜单。此用例不会继续游戏或读取战场。"""
    plain = bytearray(SAVE_BYTES)
    plain[0x30C3:0x30C6] = bytes((1, 1, 0))  # 第 0 关、第 1 回合，活动槽非空
    plain[0x30CC] = 1
    for slot in (0x3B2B, 0x4553, 0x4F7B):
        plain[slot] = 0xFF
    return encrypted_save(plain)[0]


def run(app, build):
    repo = Path(__file__).resolve().parents[2]
    if build.is_relative_to((repo / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    env = {key: value for key, value in os.environ.items()
           if key not in ("FDPSSDL_CONFIG", "FDPSSDL_SAVE_PATH")}
    plain = bytearray((i * 13 + 71) % 256 for i in range(SAVE_BYTES))
    plain[0x30C3:0x30C6] = bytes((12, 96, 31))
    plain[0x30CC] = 32
    plain[0x3B2B:0x3B2D] = bytes((0, 32))
    plain[0x4553:0x4555] = bytes((255, 182))
    plain[0x4F7B:0x4F7D] = bytes((29, 0))
    plain[0x59A3:0x59A5] = bytes((8, 255))  # 手工槽后的保留区
    valid, checksum = encrypted_save(plain)
    expected = [checksum, "active valid stage=31 turn=12 units=96 roster=32",
                "slot 1 valid stage=0 roster=32", "slot 2 empty", "slot 3 valid stage=29 roster=0"]

    with tempfile.TemporaryDirectory(prefix="fdps-save-", dir=build) as temporary:
        work = Path(temporary).resolve()
        assert work.is_relative_to(build)
        original = {}

        def write(name, data):
            (work / name).write_bytes(data)
            original[name] = data
            return name

        def check(*args, want=0, diagnostic=None, environment=env):
            result = subprocess.run([str(app), *args], cwd=work, env=environment,
                                    capture_output=True, encoding="utf-8", timeout=10)
            assert result.returncode == want, result
            if diagnostic is not None:
                assert diagnostic in result.stderr, result
            return result.stdout.splitlines()

        filename = write("存档 样本.sav", valid)
        assert check("--no-config", "--check-save", filename) == expected
        empty, empty_checksum = encrypted_save(b"\xff" * SAVE_BYTES)
        empty_file = write("FDE.SAV", empty)
        empty_expected = [empty_checksum, "active empty", "slot 1 empty", "slot 2 empty", "slot 3 empty"]
        assert check("--no-config", "--check-save") == empty_expected

        settings = write("saved.cfg", f"[paths]\nsave_path = {filename}\n".encode("utf-8"))
        overlaid = dict(env, FDPSSDL_SAVE_PATH=empty_file)
        assert check("--config", settings, "--check-save") == expected
        assert check("--config", settings, "--check-save", environment=overlaid) == empty_expected
        assert check("--config", settings, "--check-save", filename, environment=overlaid) == expected

        for name, bad in (("short.sav", valid[:-1]), ("long.sav", valid + b"\xff")):
            assert not check("--no-config", "--check-save", write(name, bad), want=1,
                             diagnostic="expected 22987 bytes")
        damaged = bytearray(valid)
        damaged[0x4FA3] ^= 1  # 保留区也属于完整校验范围
        assert not check("--no-config", "--check-save", write("bad-sum.sav", damaged), want=1,
                         diagnostic="checksum mismatch")
        assert not check("--no-config", "--check-save", "missing.sav", want=1, diagnostic="file not found")
        assert not check("--no-config", "--check-save", filename, "extra", want=2, diagnostic="Usage:")

        broken = bytearray(plain)
        broken[0x30C4] = 97
        broken[0x4F7C] = 33
        data, bad_checksum = encrypted_save(broken)
        lines = check("--no-config", "--check-save", write("bad-count.sav", data), want=1)
        assert lines == [bad_checksum, "active invalid count stage=31 turn=12 units=97 roster=32",
                         expected[2], expected[3], "slot 3 invalid count stage=29 roster=33"]
        broken = bytearray(plain)
        broken[0x30CC] = 33
        data, bad_checksum = encrypted_save(broken)
        assert check("--no-config", "--check-save", write("bad-roster.sav", data), want=1) == [
            bad_checksum, "active invalid count stage=31 turn=12 units=96 roster=33", *expected[2:]]

        assert {path.name: path.read_bytes() for path in work.iterdir()} == original


if __name__ == "__main__":
    run(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
