import subprocess
import sys
from shutil import copyfile
from pathlib import Path
from tempfile import TemporaryDirectory
from disc_fixture import pack
from game_zip_fixture import members, write_zip


def encode_track(ffmpeg, output, *, seconds=0.1, alternate=False, frequencies=(440, 660)):
    left = "-0.3" if alternate else "0.3"
    left_frequency, right_frequency = frequencies
    subprocess.run([ffmpeg, "-nostdin", "-v", "error", "-f", "lavfi", "-i",
                    f"aevalsrc={left}*sin(2*PI*{left_frequency}*t)|0.2*sin(2*PI*{right_frequency}*t):s=44100:d={seconds}",
                    "-c:a", "libvorbis", output.name], cwd=output.parent, check=True)


def run(ffmpeg, test, build):
    with TemporaryDirectory(prefix="cdda-test-", dir=build) as directory:
        work = Path(directory)
        for disc in ("cd1", "cd2", "replacement CD2"):
            (work / disc / "audio").mkdir(parents=True)
            (work / disc / "PACK.VFS").write_bytes(pack(b"2" if disc == "replacement CD2" else b"1"))
        encode_track(ffmpeg, work / "测试.ogg")
        copyfile(work / "测试.ogg", work / "cd1/audio/track02.ogg")
        encode_track(ffmpeg, work / "replacement CD2/audio/track02.ogg", alternate=True)
        corrupt = b"invalid Vorbis stream"
        (work / "corrupt.ogg").write_bytes(corrupt)
        (work / "replacement CD2/audio/track04.ogg").write_bytes(corrupt)
        write_zip(work / "media.zip", members((work / "测试.ogg").read_bytes(),
                                              (work / "replacement CD2/audio/track02.ogg").read_bytes()))
        result = subprocess.run([test], cwd=work, capture_output=True)
        print(result.stdout.decode("utf-8"), end="")
        print(result.stderr.decode("utf-8"), end="")
        result.check_returncode()
        assert result.stderr.count(b"CD2 track03.ogg missing or invalid") == 1
        assert result.stderr.count(b"CD2 track04.ogg missing or invalid") == 1


if __name__ == "__main__":
    run(*sys.argv[1:])
