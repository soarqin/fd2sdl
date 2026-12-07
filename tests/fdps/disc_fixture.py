import io
import os
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory
import wave


HDD_ASSETS = ("BACKGRND.VFS", "FIELD.VFS", "FIELD1.VFS", "FIELD2.VFS", "FIGACT.VFS",
              "FIGHT.VFS", "ICONANI.VFS", "MISC.VFS", "FACE.CEL", "ICON.CEL")


def vfs(entries):
    header = struct.pack("<5sHI", b"VFS\x01\0", 35, len(entries)).ljust(35, b"\0")
    offset = len(header) + 26 * len(entries)
    directory, data = bytearray(), bytearray()
    for name, payload in entries.items():
        directory += struct.pack("<13sIIBI", name.encode("ascii"), len(payload), len(payload), 0, offset)
        data += payload
        offset += len(payload)
    return header + directory + data


def pack(tag):
    return vfs({"ENTRY.DAT": b"x", "PASS.DAT": tag + b"\r\n"})


def wave_clip(value, frames=4):
    data = io.BytesIO()
    with wave.open(data, "wb") as sample:
        sample.setparams((1, 1, 11025, frames, "NONE", "not compressed"))
        sample.writeframes(bytes([value]) * frames)
    return data.getvalue()


def sound_media(work):
    root = work / "sound media"
    root.mkdir()

    def misc(value):
        return vfs({"DIRECT.WAV": wave_clip(192), "BASEWAV.VFS": vfs({
            "CUE.WAV": wave_clip(value), "BROKEN.WAV": b"invalid sample",
        })})

    archives = {root / "MISC.VFS": misc(160)}
    for directory, tag, value in (("CD1", b"1", 64), ("cd2", b"1", 128),
                                  ("replacement CD2", b"2", 192)):
        archives[root / directory / "PACK.VFS"] = vfs({"PASS.DAT": tag, "MISC.VFS": misc(value)})
    archives[root / "without sound" / "PACK.VFS"] = pack(b"1")
    for path, payload in archives.items():
        path.parent.mkdir(exist_ok=True)
        path.write_bytes(payload)
    return archives


def changed(blob, offset, content):
    return blob[:offset] + content + blob[offset + len(content):]


def check_media(media, work, good):
    for name in HDD_ASSETS:
        (work / name).write_bytes(b"present")
    cd1_audio = work / "CD1" / "audio"
    cd1_audio.mkdir()
    (cd1_audio / "track02.ogg").write_bytes(b"presence fixture")
    (cd1_audio / "track03.ogg").touch()
    (work / "CD1" / "FD1.VID").write_bytes(b"presence fixture")
    separate = work / "separate media"
    separate.mkdir()
    (separate / "PACK.VFS").write_bytes(good)
    portable = b"\xef\xbb\xbf[ PATHS ]\r\ncd1_dir =\r\ncd2_dir =\r\nsave_path = portable.SAV\r\n"
    (work / "fdpssdl.cfg").write_bytes(portable)
    alternative = b"[paths]\ngame_dir = absent\ncd1_dir = CD1\ncd2_dir = separate media\nsave_path = alternate.SAV"
    (work / "alternate.cfg").write_bytes(alternative)
    (work / "invalid.cfg").write_bytes(b"[paths]\0\ngame_dir = absent")
    env = {**os.environ, "FD2SDL_CONFIG": "invalid.cfg", "FD2SDL_SAVE_PATH": "fd2-only.sav",
           "FDPSSDL_CONFIG": "", "FDPSSDL_SAVE_PATH": ""}

    def run(*args):
        return subprocess.run([media, *args], cwd=work, env=env, check=False, capture_output=True)

    result = run()
    assert result.returncode == 0, result
    assert b"HDD: 10/10" in result.stdout and b"Save path: portable.SAV" in result.stdout
    assert b"CD1: 1/6 cutscene files present" in result.stdout
    assert b"CD1: 1/21 audio tracks present" in result.stdout
    assert b"CD2: 0/15 audio tracks present" in result.stdout
    env["FDPSSDL_CONFIG"] = "alternate.cfg"
    result = run()
    assert result.returncode == 1, result
    assert b"HDD: 0/10" in result.stdout and b"Save path: alternate.SAV" in result.stdout
    env["FDPSSDL_CONFIG"] = "none"
    env["FDPSSDL_SAVE_PATH"] = "override.SAV"
    result = run("--config", "alternate.cfg", ".")
    assert result.returncode == 0, result
    assert b"Save path: override.SAV" in result.stdout
    assert b"CD2: PACK.VFS verified at separate media" in result.stdout
    env["FDPSSDL_SAVE_PATH"] = ""
    result = run("--config", "alternate.cfg", "--no-config")
    assert result.returncode == 0 and b"Save path: FDE.SAV" in result.stdout, result
    result = run("--config", "invalid.cfg")
    assert result.returncode == 2 and b"unreadable configuration" in result.stderr, result
    (work / "BACKGRND.VFS").write_bytes(b"")
    (work / "FIELD.VFS").unlink()
    (work / "FIELD.VFS").mkdir()
    result = run("--no-config")
    assert result.returncode == 1 and b"HDD: 8/10" in result.stdout, result
    assert b"HDD: missing or empty BACKGRND.VFS" in result.stderr, result
    assert b"HDD: missing or empty FIELD.VFS" in result.stderr, result
    assert (work / "fdpssdl.cfg").read_bytes() == portable
    assert (work / "alternate.cfg").read_bytes() == alternative
    assert (separate / "PACK.VFS").read_bytes() == good
    print("fdps_media_check: independent config, overrides, read-only media and track counts passed")


def run(test, inspect, media, build):
    with TemporaryDirectory(prefix="disc-test-", dir=build) as directory:
        work = Path(directory)
        archives = {"CD1": pack(b"1"), "cd2": pack(b"2"), "wrong": pack(b"1"),
                    "bad": pack(b"2")[:-1]}
        good = archives["cd2"]
        archives["duplicate"] = changed(good, 35, b"pass.dat\0")
        archives["overlap"] = changed(good, 57, struct.pack("<I", 88))
        archives["unsupported"] = changed(good, 56, b"\x01")
        for name, content in archives.items():
            path = work / name
            path.mkdir()
            (path / "PACK.VFS").write_bytes(content)
            (path / "sample.bin").write_bytes(name.encode("ascii"))
        (work / "pack1-only").mkdir()
        for name in ("wrong", "bad", "pack1-only"):
            (work / name / "PACK1.VFS").write_bytes(good)
        (work / "cd2" / "asset.dat").write_bytes(b"disc data")
        (work / "asset.dat").write_bytes(b"installed data")
        alias = work / "alias"
        try:
            alias.symlink_to(work / "cd2", target_is_directory=True)
        except OSError as exc:
            print(f"directory symlink unavailable: {exc}")
        sounds = sound_media(work)
        subprocess.run([test], cwd=work, check=True)
        for path, payload in sounds.items():
            assert path.read_bytes() == payload
        check_media(media, work, good)
        (work / "目录.VFS").write_bytes(good)
        result = subprocess.check_output([inspect, "CD1/PACK.VFS", "cd2/PACK.VFS", "目录.VFS"], cwd=work)
        assert result.count(b"2 entries") == 3
        for name in ("bad", "duplicate", "overlap", "unsupported"):
            result = subprocess.run([inspect, f"{name}/PACK.VFS"], cwd=work,
                                    capture_output=True, check=False)
            assert result.returncode == 1 and b"unsupported VFS directory" in result.stderr
        for name, content in archives.items():
            assert (work / name / "PACK.VFS").read_bytes() == content
        for name in ("wrong", "bad", "pack1-only"):
            assert (work / name / "PACK1.VFS").read_bytes() == good
        assert (work / "cd2" / "asset.dat").read_bytes() == b"disc data"
        assert (work / "asset.dat").read_bytes() == b"installed data"
        assert (work / "saved.bin").read_bytes() == b"x"


if __name__ == "__main__":
    run(*sys.argv[1:])
