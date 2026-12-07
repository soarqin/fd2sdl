"""Validate the installed FDPS reference resources and two extracted discs in place."""

from hashlib import sha256
import io
import json
from pathlib import Path
from struct import unpack_from
import subprocess
import sys
import wave


ROOT = Path(__file__).resolve().parents[2]
TOOLS = ROOT / "tools/fdps"
ASSET_SUFFIXES = {".VFS", ".CEL"}
OUTPUT_RATE = 48_000
sys.path.insert(0, str(TOOLS))
from check_saf_indexes import section_records
from index_inputs import iter_resources


def identity(path):
    digest = sha256()
    with path.open("rb") as source:
        for chunk in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(chunk)
        return source.tell(), digest.hexdigest()


def verify(inputs):
    for path, entry in inputs:
        size, digest = identity(path)
        if (size, digest) != (entry["size"], entry["sha256"]):
            raise ValueError(f"{path}: expected {entry['size']} bytes and SHA-256 {entry['sha256']}; "
                             f"found {size} bytes and SHA-256 {digest}")


def output_frames(count, rate):
    return (count * OUTPUT_RATE + rate - 1) // rate


def check_pcm_mix(name, samples, rate, output):
    frames = output_frames(len(samples), rate)
    stereo = memoryview(output).cast("f")
    if len(stereo) != 2 * (frames + 1):
        raise ValueError(f"{name}: expected {frames} stereo frames and one silent frame")
    for frame in range(frames):
        index, remainder = divmod(frame * rate, OUTPUT_RATE)
        first = samples[index]
        second = samples[min(index + 1, len(samples) - 1)]
        expected = (first - 128 + (second - first) * remainder / OUTPUT_RATE) / 128
        left, right = stereo[2 * frame], stereo[2 * frame + 1]
        if left != right or not abs(left - expected) < 1e-6:
            raise ValueError(f"{name}: frame {frame} expected {expected}, found {left}, {right}")
    if stereo[-2] != 0 or stereo[-1] != 0:
        raise ValueError(f"{name}: expected silence after the final sample")
    return frames


def check_wav_mix(wav_tool, media, number, member, data):
    name = f"{media[number]}/{member}"
    parts = member.split("/")
    prefix = ["PACK.VFS", "MISC.VFS"] if number else ["MISC.VFS"]
    parent = [part.upper() for part in parts[:-1]]
    if parent == prefix:
        bank = "misc"
    elif parent == [*prefix, "BASEWAV.VFS"]:
        bank = "base"
    else:
        raise ValueError(f"{name}: unexpected WAV archive")
    with wave.open(io.BytesIO(data), "rb") as source:
        rate, count = source.getframerate(), source.getnframes()
        if (source.getnchannels(), source.getsampwidth()) != (1, 1) or not count:
            raise ValueError(f"{name}: expected nonempty mono 8-bit PCM")
        samples = source.readframes(count)
    if len(samples) != count:
        raise ValueError(f"{name}: truncated PCM")
    output = subprocess.check_output(
        [wav_tool, "--media", *media, str(number), bank, parts[-1], str(output_frames(count, rate) + 1)],
        timeout=30,
    )
    return check_pcm_mix(name, samples, rate, output)


def check_saf_mix(wav_tool, archive):
    parent = ["FIGHT.VFS"] if archive.name.upper() == "FIGHT.VFS" else ["PACK.VFS", "FIGHT.VFS"]
    checked = mixed_frames = 0
    for member, data in iter_resources(archive, ".SAF"):
        if member.upper().split("/")[:-1] != parent:
            continue
        frames = section_records(data, unpack_from("<HII", data, 12))
        samples = tuple(section_records(data, unpack_from("<HII", data, 42)))
        for index, frame in enumerate(frames):
            sample_index = unpack_from("<h", frame)[0]
            if sample_index < 0:
                continue
            name = f"{archive}/{member} frame {index}"
            if sample_index >= len(samples):
                raise ValueError(f"{name}: invalid sample index {sample_index}")
            record = samples[sample_index]
            channels, bits, rate, count = unpack_from("<BBHI", record)
            if (channels, bits) != (1, 8) or rate not in (11025, 22050) or count != len(record) - 8 or not count:
                raise ValueError(f"{name}: unexpected PCM format or length")
            output = subprocess.check_output(
                [wav_tool, "--saf-pcm", str(len(data)), str(index), str(output_frames(count, rate) + 1)],
                input=data, timeout=30,
            )
            mixed_frames += check_pcm_mix(name, record[8:], rate, output)
            checked += 1
    if checked != 123:
        raise ValueError(f"{archive}: expected 123 sound references, found {checked}")
    print(f"Checked {checked} SAF frame references in {archive}, "
          f"{mixed_frames} stereo PCM frames and {checked} silent tails", flush=True)


def run(install, cd1, cd2, vfs_tool, map_tool, cel_tool, saf_tool, wav_tool, app):
    reference = json.loads((ROOT / "docs/fdps/reference-identity.json").read_text(encoding="utf-8"))
    install = install.resolve(strict=True)
    packs = [(disc.resolve(strict=True) / "PACK.VFS", reference["disc"][str(number)]["pack"])
             for number, disc in enumerate((cd1, cd2), 1)]
    resources = {name for name in reference["installation"] if Path(name).suffix in ASSET_SUFFIXES}
    found = {path.name for path in install.iterdir()
             if path.is_file() and path.suffix.upper() in ASSET_SUFFIXES}
    if resources != found:
        raise ValueError(f"{install}: missing {sorted(resources - found)}, "
                         f"unexpected {sorted(found - resources)}")
    inputs = [(install / name, reference["installation"][name])
              for name in sorted(resources | {"FDE.SAV", "FDPS.EXE", "FD.EXE"})] + packs
    verify(inputs)
    print(f"Verified {len(inputs)} reference inputs", flush=True)

    archives = [(path, entry["entries"]) for path, entry in inputs if path.suffix == ".VFS"]
    result = subprocess.check_output([vfs_tool, *(path for path, _ in archives)], encoding="utf-8")
    expected = [f"{path}: {entries} entries" for path, entries in archives]
    if result.splitlines() != expected:
        raise ValueError("VFS entry counts differ from reference\n" + result)
    print(result, end="", flush=True)
    subprocess.run([map_tool, install / "FIELD.VFS"], check=True)
    subprocess.run([app, "--no-config", "--check-save", install / "FDE.SAV"], check=True)
    for name in ("FDPS.EXE", "FD.EXE"):
        subprocess.run([sys.executable, "-B", TOOLS / "check_le.py", install / name], check=True)
    for source in (install, *(path for path, _ in packs)):
        print(f"Checking CEL and SAF in {source}", flush=True)
        subprocess.run([sys.executable, "-B", TOOLS / "check_cel_indexes.py",
                        source, cel_tool, "--frames"], check=True)
        subprocess.run([sys.executable, "-B", TOOLS / "check_saf_indexes.py",
                        source, saf_tool, "--records"], check=True)

    media = (install, *(path.parent for path, _ in packs))
    wav_archives = {path: index for index, path in
                    enumerate((install / "MISC.VFS", *(path for path, _ in packs)))}
    wav_counts = [0] * len(media)
    mixed_frames = 0
    for path, _ in archives:
        for name, data in iter_resources(path, ".WAV"):
            number = wav_archives.get(path)
            if number is None:
                raise ValueError(f"{path}: unexpected WAV entry {name}")
            mixed_frames += check_wav_mix(wav_tool, media, number, name, data)
            wav_counts[number] += 1
    if wav_counts != [12, 12, 12]:
        raise ValueError(f"Expected 12 WAV entries on each medium, found {wav_counts}")
    count = sum(wav_counts)
    print(f"Checked {count} media WAV entries, {mixed_frames} stereo PCM frames and {count} silent tails", flush=True)
    for archive in (install / "FIGHT.VFS", *(path for path, _ in packs)):
        check_saf_mix(wav_tool, archive)
    verify(inputs)
    print(f"All {len(inputs)} reference inputs retain their original SHA-256")


if __name__ == "__main__":
    try:
        run(*map(Path, sys.argv[1:]))
    except (OSError, ValueError, EOFError, wave.Error, subprocess.SubprocessError) as error:
        print(error, file=sys.stderr)
        raise SystemExit(1)
