#!/usr/bin/env python3
"""Prepare a playable FDPS directory and optional ZIP from two CUE/BIN discs, or export Ogg tracks."""

from __future__ import annotations

import argparse
from contextlib import ExitStack
from dataclasses import dataclass
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile


SECTOR_BYTES = 2352
SECTORS_PER_SECOND = 75
CHUNK_BYTES = 256 * SECTOR_BYTES
ISO_BLOCK_BYTES = 2048
MODE1_SYNC = b"\0" + b"\xff" * 10 + b"\0"
CD_FILES = ("PACK.VFS", "FD1.VID", "FD1.AUD", "FD2.VID", "FD2.AUD", "END.VID", "END.AUD")
# INSTALL.BAT 从 CD1 根目录复制这些安装资源，盘内 PACK.VFS 有不同版本。
INSTALL_FILES = ("BACKGRND.VFS", "FIELD.VFS", "FIELD1.VFS", "FIELD2.VFS", "FIGACT.VFS",
                 "FIGHT.VFS", "ICONANI.VFS", "MISC.VFS", "FACE.CEL", "ICON.CEL", "FDPS.EXE")
ZIP_LIMIT = 512 * 1024 * 1024


@dataclass(frozen=True)
class Track:
    number: int
    start_lba: int
    end_lba: int

    @property
    def filename(self) -> str:
        return f"track{self.number:02d}.ogg"


@dataclass(frozen=True)
class Disc:
    cue: Path
    cue_sha256: str
    image: Path
    image_stat: os.stat_result
    protected_dirs: tuple[Path, ...]
    tracks: tuple[Track, ...]
    data_track: Track | None


def load_cue(path: Path) -> Disc:
    cue = path.resolve(strict=True)
    if not cue.is_file():
        raise ValueError(f"{cue}: expected a CUE file")
    raw = cue.read_bytes()
    image_path: Path | None = None
    track_list: list[tuple[int, bool, dict[int, int]]] = []
    for line_number, line in enumerate(raw.decode("utf-8-sig").splitlines(), 1):
        tokens = line.split(maxsplit=1)
        if not tokens or tokens[0].upper() in {"REM", "TITLE", "PERFORMER", "SONGWRITER", "CATALOG", "ISRC"}:
            continue
        command = tokens[0].upper()
        value = tokens[1].strip() if len(tokens) == 2 else ""
        context = f"{cue}:{line_number}"
        if command == "FILE":
            match = re.fullmatch(r'"([^"\r\n]+)"\s+BINARY|(\S+)\s+BINARY', value, re.IGNORECASE)
            if image_path is not None or not match:
                raise ValueError(f"{context}: expected one BINARY FILE")
            image_path = cue.parent / (match[1] or match[2])
        elif command == "TRACK":
            match = re.fullmatch(r"([0-9]{2})\s+(AUDIO|MODE1/2352)", value, re.IGNORECASE)
            if image_path is None or not match:
                raise ValueError(f"{context}: expected a TRACK after FILE (AUDIO or MODE1/2352)")
            number, audio = int(match[1]), match[2].upper() == "AUDIO"
            if number == 0 or (track_list and (number <= track_list[-1][0] or not audio)):
                raise ValueError(f"{context}: invalid track number or data track position")
            track_list.append((number, audio, {}))
        elif command == "INDEX":
            match = re.fullmatch(r"(00|01)\s+([0-9]{2,}):([0-9]{2}):([0-9]{2})", value)
            if not track_list or not match:
                raise ValueError(f"{context}: expected INDEX 00 or 01 within a TRACK")
            index, minutes, seconds, frames = map(int, match.groups())
            indexes = track_list[-1][2]
            if seconds >= 60 or frames >= SECTORS_PER_SECOND or index in indexes or 1 in indexes:
                raise ValueError(f"{context}: invalid or out-of-order INDEX")
            indexes[index] = (minutes * 60 + seconds) * SECTORS_PER_SECOND + frames
        else:
            raise ValueError(f"{context}: unsupported CUE command {command}")

    if image_path is None:
        raise ValueError(f"{cue}: missing BIN file")
    image = image_path.resolve(strict=True)
    if not image.is_file():
        raise ValueError(f"{image}: expected a BIN file")
    image_stat = image.stat()
    sectors, remainder = divmod(image_stat.st_size, SECTOR_BYTES)
    if remainder:
        raise ValueError(f"{image}: BIN size is not a multiple of {SECTOR_BYTES}")

    for number, _, indexes in track_list:
        start = indexes.get(1)
        if start is None or not indexes.get(0, start) <= start < sectors:
            raise ValueError(f"{cue}: track {number:02d} has missing or out-of-range INDEX")

    tracks = []
    data_track = None
    for position, (number, audio, indexes) in enumerate(track_list):
        start = indexes[1]
        end = sectors
        if position + 1 < len(track_list):
            following = track_list[position + 1][2]
            end = following.get(0, following[1])
        if end <= start:
            raise ValueError(f"{cue}: track {number:02d} has empty or overlapping sectors")
        if audio:
            tracks.append(Track(number, start, end))
        else:
            data_track = Track(number, start, end)
    if not tracks:
        raise ValueError(f"{cue}: no AUDIO tracks")
    return Disc(cue, hashlib.sha256(raw).hexdigest(), image, image_stat,
                (path.parent.resolve(), cue.parent, image_path.parent.resolve(), image.parent),
                tuple(tracks), data_track)


def iso_blocks(size: int) -> int:
    return (size + ISO_BLOCK_BYTES - 1) // ISO_BLOCK_BYTES


def read_mode1(source, lba: int, size: int):
    source.seek(lba * SECTOR_BYTES)
    while size:
        sectors = min(CHUNK_BYTES // SECTOR_BYTES, iso_blocks(size))
        raw = source.read(sectors * SECTOR_BYTES)
        if len(raw) != sectors * SECTOR_BYTES:
            raise ValueError(f"BIN ended in MODE1/2352 extent at sector {lba}")
        payload = bytearray()
        for at in range(0, len(raw), SECTOR_BYTES):
            if raw[at:at + 12] != MODE1_SYNC or raw[at + 15] != 1:
                raise ValueError(f"invalid MODE1/2352 framing at sector {lba + at // SECTOR_BYTES}")
            payload.extend(raw[at + 16:at + 16 + ISO_BLOCK_BYTES])
        yield bytes(payload)[:size]
        lba += sectors
        size -= min(size, len(payload))


def iso_number(field: bytes) -> int:
    half = len(field) // 2
    value = int.from_bytes(field[:half], "little")
    if value != int.from_bytes(field[half:], "big"):
        raise ValueError("inconsistent ISO 9660 number")
    return value


def iso_extent(record: bytes, blocks: int) -> tuple[int, int]:
    if record[1] or record[25] & 0x84 or record[26:28] != b"\0\0" or iso_number(record[28:32]) != 1:
        raise ValueError("unsupported extended, associated, interleaved or multi-extent ISO 9660 record")
    lba = iso_number(record[2:10])
    size = iso_number(record[10:18])
    if not size or lba + iso_blocks(size) > blocks:
        raise ValueError("ISO 9660 extent outside the volume or empty")
    return lba, size


def iso_files(source, track: Track, required=CD_FILES) -> dict[str, tuple[int, int]]:
    # ECMA-119 volume descriptors and records, using the primary ISO 9660 directory.
    primary = None
    for lba in range(track.start_lba + 16, track.end_lba):
        descriptor = next(read_mode1(source, lba, ISO_BLOCK_BYTES))
        if descriptor[1:7] != b"CD001\x01":
            raise ValueError("invalid ISO 9660 volume descriptor")
        if descriptor[0] == 1 and primary is None:
            primary = descriptor
        if descriptor[0] == 255:
            break
    else:
        raise ValueError("missing ISO 9660 volume descriptor terminator")
    if primary is None or iso_number(primary[128:132]) != ISO_BLOCK_BYTES:
        raise ValueError("expected an ISO 9660 primary volume with 2048-byte logical blocks")
    blocks = iso_number(primary[80:88])
    if not lba - track.start_lba < blocks <= track.end_lba - track.start_lba:
        raise ValueError("ISO 9660 volume extends outside the MODE1/2352 track")
    root = primary[156:190]
    if root[0] != len(root) or not root[25] & 2 or root[32:] != b"\x01\0":
        raise ValueError("invalid ISO 9660 root directory record")
    first, size = iso_extent(root, blocks)
    supported = {name.encode("ascii"): name for name in required}
    files = {}
    for block in range(iso_blocks(size)):
        data = next(read_mode1(source, track.start_lba + first + block,
                              min(ISO_BLOCK_BYTES, size - block * ISO_BLOCK_BYTES)))
        cursor = 0
        while cursor < len(data) and data[cursor]:
            length = data[cursor]
            record = data[cursor:cursor + length]
            if len(record) != length or length < 34 or not 0 < record[32] <= length - 33:
                raise ValueError("invalid ISO 9660 directory record")
            cursor += length
            name = supported.get(record[33:33 + record[32]].split(b";", 1)[0].upper())
            if name is None:
                continue
            if name in files or record[25] & 2:
                raise ValueError(f"ambiguous ISO 9660 file {name}")
            start, size_bytes = iso_extent(record, blocks)
            files[name] = track.start_lba + start, size_bytes
    for name in required:
        if name not in files:
            raise ValueError(f"ISO 9660 directory is missing {name}")
    return {name: files[name] for name in required}


def verify_pack_disc(path: Path, number: int) -> None:
    # The runtime identifies the disc by the first byte of the top-level PASS.DAT.
    entry = struct.Struct("<13sIIBI")
    with path.open("rb") as source:
        header = source.read(11)
        if len(header) != 11 or header[:5] != b"VFS\x01\0":
            raise ValueError("invalid PACK.VFS header")
        directory, count = struct.unpack_from("<HI", header, 5)
        content = directory + count * entry.size
        total = os.fstat(source.fileno()).st_size
        if not 11 <= directory <= content <= total:
            raise ValueError("invalid PACK.VFS directory")
        source.seek(directory)
        marker = None
        for _ in range(count):
            name, plain, size, flags, offset = entry.unpack(source.read(entry.size))
            if name.split(b"\0", 1)[0].upper() != b"PASS.DAT":
                continue
            if marker is not None or flags or plain != size or not size or not content <= offset <= total - size:
                raise ValueError("invalid PACK.VFS PASS.DAT entry")
            marker = offset
        if marker is None:
            raise ValueError("PACK.VFS is missing PASS.DAT")
        source.seek(marker)
        if source.read(1) != str(number).encode("ascii"):
            raise ValueError(f"PACK.VFS PASS.DAT does not identify CD{number}")


def pipe_pcm(source, sink, track: Track) -> str:
    digest = hashlib.sha256()
    source.seek(track.start_lba * SECTOR_BYTES)
    remaining = (track.end_lba - track.start_lba) * SECTOR_BYTES
    while remaining:
        block = source.read(min(CHUNK_BYTES, remaining))
        if not block:
            raise ValueError(f"BIN ended while reading track {track.number:02d}")
        sink.write(block)
        digest.update(block)
        remaining -= len(block)
    return digest.hexdigest()


def encode_track(source, track: Track, target: Path, encoder: str, executable: str,
                 quality: float) -> str:
    if encoder == "ffmpeg":
        args = [executable, "-hide_banner", "-loglevel", "error", "-n", "-f", "s16le",
                "-ar", "44100", "-ac", "2", "-i", "pipe:0", "-vn", "-c:a", "libvorbis",
                "-q:a", str(quality), str(target)]
    else:
        args = [executable, "-r", "-B", "16", "-C", "2", "-R", "44100", "-q", str(quality),
                "-o", str(target), "-"]
    with subprocess.Popen(args, stdin=subprocess.PIPE) as process:
        try:
            with process.stdin:
                digest = pipe_pcm(source, process.stdin, track)
        except BrokenPipeError as exc:
            raise ValueError(f"{encoder} stopped accepting PCM for track {track.number:02d}") from exc
        except KeyboardInterrupt:
            process.terminate()
            process.wait()
            raise
    if process.returncode != 0 or not target.is_file() or target.stat().st_size == 0:
        raise ValueError(f"{encoder} failed to encode track {track.number:02d} (exit {process.returncode})")
    return digest


def prepare_disc(disc: Disc, stage: Path, audio_dir: Path, encoder: str, executable: str,
                 quality: float, manifest: bool, files: dict[str, tuple[int, int]], number: int) -> None:
    with disc.image.open("rb") as source:
        if not os.path.samestat(disc.image_stat, os.fstat(source.fileno())):
            raise ValueError(f"{disc.image}: BIN replaced after parsing CUE")
        for name, (start, size) in files.items():
            target = stage / name
            with target.open("xb") as sink:
                for payload in read_mode1(source, start, size):
                    sink.write(payload)
            if name == "PACK.VFS":
                verify_pack_disc(target, number)
        tracks = []
        for track in disc.tracks:
            pcm_sha256 = encode_track(source, track, audio_dir / track.filename, encoder, executable, quality)
            tracks.append({"track": track.number, "start_lba": track.start_lba, "end_lba": track.end_lba,
                           "seconds": (track.end_lba - track.start_lba) / SECTORS_PER_SECOND,
                           "file": track.filename, "pcm_sha256": pcm_sha256})
        if manifest:
            digest = hashlib.sha256()
            source.seek(0)
            for block in iter(lambda: source.read(CHUNK_BYTES), b""):
                digest.update(block)
        after = disc.image.stat()
        if (not os.path.samestat(disc.image_stat, after) or
                (disc.image_stat.st_size, disc.image_stat.st_mtime_ns) != (after.st_size, after.st_mtime_ns)):
            raise ValueError(f"{disc.image}: BIN changed after parsing CUE")
    if manifest:
        record = {"cue": {"file": disc.cue.name, "sha256": disc.cue_sha256},
                  "bin": {"file": disc.image.name, "size": after.st_size, "sha256": digest.hexdigest()},
                  "encoder": encoder, "quality": quality, "tracks": tracks}
        (audio_dir / "tracks.json").write_text(json.dumps(record, ensure_ascii=False, indent=2) + "\n",
                                               encoding="utf-8")


def find_encoder(encoder: str) -> str:
    if encoder == "ffmpeg":
        # 启动脚本只在缺少本地编码器时为隔离环境安装此依赖。
        try:
            import imageio_ffmpeg
        except ModuleNotFoundError:
            pass
        else:
            return imageio_ffmpeg.get_ffmpeg_exe()
    executable = shutil.which(encoder)
    if not executable:
        raise ValueError(f"encoder not found on PATH: {encoder}. Run dump_cd_audio.ps1 or dump_cd_audio.sh "
                         "without --encoder to set up the default encoder.")
    return executable


def dump(discs: list[tuple[Disc, Path]], encoder: str, quality: float, manifest: bool,
         protect_roots: list[Path], extract_data: bool = False, zip_path: Path | None = None) -> None:
    if not 0 <= quality <= 10:
        raise ValueError("quality must be between 0 and 10")
    protected = [root.resolve(strict=True) for root in protect_roots]
    protected.extend(root for disc, _ in discs for root in disc.protected_dirs)
    if zip_path is not None:
        if not extract_data:
            raise ValueError("ZIP requires full game data")
        if zip_path.is_symlink() or zip_path.exists():
            raise ValueError(f"output file already exists: {zip_path}")
        zip_path = zip_path.resolve()
        if any(zip_path.is_relative_to(root) for root in protected):
            raise ValueError("ZIP output is inside a read-only source directory")
    outputs = []
    audio_subdir = Path("audio") if extract_data else Path()
    for number, (disc, path) in enumerate(discs, 1):
        resolved_audio = path.resolve()
        output = path.parent.resolve() if extract_data else resolved_audio
        if extract_data and output != path.parent.parent.resolve() / f"cd{number}":
            raise ValueError(f"disc output path changed or is inside a read-only source directory: {output}")
        audio = output / audio_subdir
        if any(directory.is_relative_to(root) for directory in (output, resolved_audio) for root in protected):
            raise ValueError(f"output is inside a read-only source directory: {output}")
        if resolved_audio != audio:
            raise ValueError(f"audio directory must resolve to {audio}")
        if any(output.is_relative_to(other) or other.is_relative_to(output) for _, other, _, _ in outputs):
            raise ValueError(f"output directories overlap: {output}")
        for directory in (output, audio):
            if directory.exists() and not directory.is_dir():
                raise ValueError(f"output is not a directory: {directory}")
        names = [audio_subdir / track.filename for track in disc.tracks]
        if manifest:
            names.append(audio_subdir / "tracks.json")
        files = {}
        if extract_data:
            if disc.data_track is None or disc.data_track.number != 1:
                raise ValueError(f"{disc.cue}: expected TRACK 01 MODE1/2352")
            last_track = 22 if number == 1 else 16
            if [track.number for track in disc.tracks] != list(range(2, last_track + 1)):
                raise ValueError(f"{disc.cue}: CD{number} requires audio tracks 02 through {last_track:02d}")
            try:
                with disc.image.open("rb") as source:
                    files = iso_files(source, disc.data_track, CD_FILES + INSTALL_FILES if number == 1 else CD_FILES)
            except ValueError as exc:
                raise ValueError(f"{disc.image}: {exc}") from exc
            names.extend(Path(name) for name in files)
        targets = []
        for name in names:
            target = (output.parent if name.name in INSTALL_FILES else output) / name
            if target.exists() or target.is_symlink():
                raise ValueError(f"output file already exists: {target}")
            if zip_path is not None and (zip_path.is_relative_to(target) or target.is_relative_to(zip_path)):
                raise ValueError("ZIP output overlaps a game file")
            targets.append((name, target))
        outputs.append((disc, output, targets, files))

    if zip_path is not None:
        for ancestor in (zip_path.parent, *zip_path.parent.parents):
            if ancestor.exists() or ancestor.is_symlink():
                if not ancestor.is_dir():
                    raise ValueError(f"ZIP parent path is not a directory: {ancestor}")
                break

    executable = find_encoder(encoder)
    with ExitStack() as stack:
        staged = []
        for number, (disc, output, targets, files) in enumerate(outputs, 1):
            if output.resolve() != output:
                raise ValueError(f"output path changed during preparation: {output}")
            output.mkdir(parents=True, exist_ok=True)
            stage = Path(stack.enter_context(tempfile.TemporaryDirectory(prefix=".cdda-", dir=output)))
            stage_audio = stage / audio_subdir
            stage_audio.mkdir(exist_ok=True)
            prepare_disc(disc, stage, stage_audio, encoder, executable, quality, manifest, files, number)
            staged.extend((stage / name, target) for name, target in targets)
        if zip_path is not None:
            game_root = outputs[0][1].parent
            resources = [(source, target.relative_to(game_root)) for source, target in staged
                         if target.name != "tracks.json"]
            if sum(source.stat().st_size for source, _ in resources) > ZIP_LIMIT:
                raise ValueError("Uncompressed game resources exceed 512 MiB")
            archive = stage / "prepared.zip"
            with zipfile.ZipFile(archive, "x", zipfile.ZIP_DEFLATED, compresslevel=6) as package:
                for source, relative in resources:
                    package.write(source, relative.as_posix())
            if archive.stat().st_size > ZIP_LIMIT:
                raise ValueError("ZIP exceeds 512 MiB")
            if zip_path.parent.resolve() != zip_path.parent:
                raise ValueError(f"ZIP output path changed during preparation: {zip_path}")
            zip_path.parent.mkdir(parents=True, exist_ok=True)
            staged.append((archive, zip_path))
        written = []
        try:
            for _, output, _, _ in outputs:
                audio = output / audio_subdir
                if audio.resolve() != audio:
                    raise ValueError(f"output path changed during preparation: {audio}")
                audio.mkdir(exist_ok=True)
            for source, target in staged:
                if target.parent.resolve() != target.parent or target.is_symlink():
                    raise ValueError(f"output path changed during preparation: {target}")
                with source.open("rb") as stream, target.open("xb") as result:
                    written.append(target)
                    shutil.copyfileobj(stream, result)
        except (OSError, ValueError, KeyboardInterrupt):
            for target in reversed(written):
                target.unlink()
            raise


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument("--cue", type=Path)
    modes.add_argument("--cd1-cue", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--cd2-cue", type=Path)
    parser.add_argument("--game-dir", type=Path)
    parser.add_argument("--encoder", choices=("ffmpeg", "oggenc"), default="ffmpeg")
    parser.add_argument("--quality", type=float, default=6)
    parser.add_argument("--manifest", action="store_true", help="write tracks.json beside the Ogg files")
    parser.add_argument("--zip", type=Path, metavar="FILE", help="prepare the complete game directory and package it as a ZIP")
    layout = parser.add_mutually_exclusive_group()
    layout.add_argument("--extract-data", action="store_true", help="prepare a complete game directory (two-disc default)")
    layout.add_argument("--audio-only", action="store_true", help="export only the Ogg tracks")
    parser.add_argument("--protect-root", type=Path, action="append", default=[],
                        help="additional read-only directory, such as the source installation")
    args = parser.parse_args(argv)
    if args.zip is not None and (args.cue is not None or args.audio_only):
        parser.error("--zip requires both discs and the complete game directory")
    if args.cd1_cue is not None:
        args.extract_data = not args.audio_only
    if args.cue is not None:
        if args.extract_data:
            parser.error("--extract-data requires two disc mode")
        if args.output is None or args.cd2_cue is not None or args.game_dir is not None:
            parser.error("single disc mode requires --cue and --output")
        paths = [(args.cue, args.output)]
    else:
        if args.cd2_cue is None or args.game_dir is None or args.output is not None:
            parser.error("two disc mode requires --cd1-cue, --cd2-cue and --game-dir")
        paths = [(args.cd1_cue, args.game_dir / "cd1" / "audio"),
                 (args.cd2_cue, args.game_dir / "cd2" / "audio")]
    try:
        discs = [(load_cue(cue), output) for cue, output in paths]
        dump(discs, args.encoder, args.quality, args.manifest, args.protect_root, args.extract_data, args.zip)
    except (OSError, RuntimeError, ValueError) as exc:
        print(f"{parser.prog}: {exc}", file=sys.stderr)
        return 1
    for disc, output in discs:
        print(f"{disc.cue.name}: {len(disc.tracks)} tracks -> {output.resolve()}")
        if args.extract_data:
            print(f"{disc.cue.name}: disc data -> {output.parent.resolve()}")
    if args.zip is not None:
        print(f"ZIP -> {args.zip.resolve()}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
