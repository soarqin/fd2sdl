from contextlib import redirect_stderr, redirect_stdout
from hashlib import sha256
from io import BytesIO, StringIO
import json
from pathlib import Path
import struct
import sys
from tempfile import TemporaryDirectory
import unittest
from unittest.mock import Mock, patch


sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from fdps import dump_cd_audio as cdda


CUE = '''FILE "disc image.bin" BINARY
  TRACK 01 MODE1/2352
    INDEX 01 00:00:00
  TRACK 02 AUDIO
    INDEX 01 00:00:02
  TRACK 03 AUDIO
    INDEX 00 00:00:04
    INDEX 01 00:00:05
  TRACK 04 AUDIO
    INDEX 01 00:00:07
'''
PCM = b"".join(bytes([sector]) * cdda.SECTOR_BYTES for sector in range(8))
DATA_START = 3


def both_endian(value, size):
    return value.to_bytes(size, "little") + value.to_bytes(size, "big")


def directory_record(name, block, size, flags=0):
    length = 33 + len(name) + (len(name) % 2 == 0)
    record = bytearray(length)
    record[0] = length
    record[2:10] = both_endian(block, 4)
    record[10:18] = both_endian(size, 4)
    record[25] = flags
    record[28:32] = both_endian(1, 2)
    record[32] = len(name)
    record[33:33 + len(name)] = name
    return record


def prepare_cue(directory, number, marker=None):
    directory.mkdir()
    header = b"VFS\x01\0" + struct.pack("<HI", 11, 1)
    pack = header + struct.pack("<13sIIBI", b"PASS.DAT", 1, 1, 0, 37)
    files = {"PACK.VFS": pack + str(number if marker is None else marker).encode("ascii"),
             "FD1.VID": b"first-video" * 250, "FD1.AUD": b"first-audio",
             "FD2.VID": b"second-video", "FD2.AUD": b"second-audio",
             "END.VID": b"end-video", "END.AUD": b"end-audio", "INSTALL.EXE": b"not an output"}
    if number == 1:
        files.update({name: name.encode() for name in cdda.INSTALL_FILES})
    if number == 2:
        files["PACK1.VFS"] = b"additional archive"

    root = directory_record(b"\0", 20, 4096, flags=2)
    records = bytearray(root + directory_record(b"\1", 20, 4096, flags=2))
    volume = [bytes(2048)] * 22
    for name, payload in files.items():
        records.extend(directory_record(name.encode("ascii") + b";1", len(volume), len(payload)))
        volume.extend(payload[at:at + 2048].ljust(2048, b"\0") for at in range(0, len(payload), 2048))
    # The first directory block stops at padding and the file records continue in the second.
    volume[20] = records[:len(root) * 2].ljust(2048, b"\0")
    volume[21] = records[len(root) * 2:].ljust(2048, b"\0")
    primary = bytearray(2048)
    primary[:7] = b"\x01CD001\x01"
    primary[80:88] = both_endian(len(volume), 4)
    primary[128:132] = both_endian(2048, 2)
    primary[156:190] = root
    volume[16] = volume[17] = primary
    volume[18] = b"\xffCD001\x01".ljust(2048, b"\0")

    index = DATA_START + len(volume)
    cue = directory / "source.cue"
    lines = ['FILE "source.bin" BINARY', '  TRACK 01 MODE1/2352', f'    INDEX 01 00:00:{DATA_START:02d}']
    pregap = b"\x99" * 2352
    sectors = [bytes(2352)] * DATA_START
    sectors.extend(b"\0\xff\xff\xff\xff\xff\xff\xff\xff\xff\xff\0\0\0\0\x01"
                   + payload + bytes(288) for payload in volume)
    sectors.append(pregap)
    last = 22 if number == 1 else 16
    for track in range(2, last + 1):
        lines.append(f"  TRACK {track:02d} AUDIO")
        if track == 2:
            lines.append(f"    INDEX 00 00:00:{index:02d}")
        lines.append(f"    INDEX 01 00:00:{index + track - 1:02d}")
        sectors.append(bytes([track]) * 2352)
    cue.write_text("\n".join(lines), encoding="utf-8")
    cue.with_suffix(".bin").write_bytes(b"".join(sectors))
    del files["INSTALL.EXE"]
    files.pop("PACK1.VFS", None)
    return cue, files


def fake_encode(source, track, target, encoder, executable, quality):
    with target.open("xb") as stream:
        return cdda.pipe_pcm(source, stream, track)


class DumpCdAudioTest(unittest.TestCase):
    def setUp(self):
        directory = TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.root = Path(directory.name).resolve()
        self.cue = self.create_disc(self.root / "媒体")
        self.out = self.root / "输出"

    @staticmethod
    def create_disc(directory, pcm=PCM):
        directory.mkdir(parents=True)
        cue = directory / "sample.cue"
        cue.write_text(CUE, encoding="utf-8")
        (directory / "disc image.bin").write_bytes(pcm)
        return cue

    def run_tool(self, *args):
        with redirect_stdout(StringIO()), redirect_stderr(StringIO()) as errors:
            result = cdda.main([str(arg) for arg in args])
        return result, errors.getvalue()

    def test_encoder_lookup_in_uv_and_plain_python(self):
        helper = Mock()
        helper.get_ffmpeg_exe.return_value = "/uv cache/ffmpeg"
        with patch.dict(sys.modules, imageio_ffmpeg=helper), patch.object(cdda.shutil, "which") as which:
            self.assertEqual(cdda.find_encoder("ffmpeg"), "/uv cache/ffmpeg")
            which.assert_not_called()
            which.return_value = "/bin/oggenc"
            self.assertEqual(cdda.find_encoder("oggenc"), "/bin/oggenc")
            which.assert_called_once_with("oggenc")
        with patch.dict(sys.modules, imageio_ffmpeg=None), patch.object(cdda.shutil, "which") as which:
            which.return_value = "/bin/ffmpeg"
            self.assertEqual(cdda.find_encoder("ffmpeg"), "/bin/ffmpeg")
            which.return_value = None
            result, error = self.run_tool("--cue", self.cue, "--output", self.out)
            self.assertEqual(result, 1)
            self.assertIn("dump_cd_audio.ps1", error)
            self.assertIn("dump_cd_audio.sh", error)
            self.assertFalse(self.out.exists())

    def test_index_zero_excludes_pregap_and_index_one_starts_the_track(self):
        disc = cdda.load_cue(self.cue)
        self.assertEqual(disc.tracks, (cdda.Track(2, 2, 4), cdda.Track(3, 5, 7), cdda.Track(4, 7, 8)))
        for track in disc.tracks:
            expected = PCM[track.start_lba * cdda.SECTOR_BYTES:track.end_lba * cdda.SECTOR_BYTES]
            with disc.image.open("rb") as source:
                sink = BytesIO()
                self.assertEqual(cdda.pipe_pcm(source, sink, track), sha256(expected).hexdigest())
                self.assertEqual(sink.getvalue(), expected)

    def test_rejects_invalid_cue_or_bin_before_creating_output(self):
        cases = {
            "missing index": CUE.replace("    INDEX 01 00:00:05\n", ""),
            "bad frames": CUE.replace("00:00:02", "00:00:75"),
            "out of range": CUE.replace("00:00:07", "00:00:08"),
            "overlap": CUE.replace("00:00:04", "00:00:01"),
            "reversed index": CUE.replace("00:00:05", "00:00:03"),
            "duplicate track": CUE.replace("TRACK 04", "TRACK 03"),
            "two files": CUE + 'FILE "disc image.bin" BINARY\n',
        }
        for case, source in cases.items():
            with self.subTest(case=case):
                self.cue.write_text(source, encoding="utf-8")
                result, _ = self.run_tool("--cue", self.cue, "--output", self.out)
                self.assertEqual(result, 1)
                self.assertFalse(self.out.exists())
        self.cue.write_text(CUE, encoding="utf-8")
        self.cue.with_name("disc image.bin").write_bytes(PCM[:-1])
        result, error = self.run_tool("--cue", self.cue, "--output", self.out)
        self.assertEqual(result, 1)
        self.assertIn("not a multiple", error)
        self.assertFalse(self.out.exists())

    def test_protects_cue_bin_and_additional_installation_directories(self):
        other = self.root / "image source"
        other.mkdir()
        (other / "disc image.bin").write_bytes(PCM)
        self.cue.write_text(CUE.replace('"disc image.bin"', '"../image source/disc image.bin"'),
                            encoding="utf-8")
        paths = [self.cue.parent / "audio", other / "audio"]
        for output in paths:
            with self.subTest(output=output):
                result, error = self.run_tool("--cue", self.cue, "--output", output)
                self.assertEqual(result, 1)
                self.assertIn("read-only source directory", error)
                self.assertFalse(output.exists())
        result, error = self.run_tool("--cue", self.cue, "--output", self.out, "--protect-root", self.root)
        self.assertEqual(result, 1)
        self.assertIn("read-only source directory", error)
        self.assertFalse(self.out.exists())
        self.assertEqual((other / "disc image.bin").read_bytes(), PCM)

    def test_resolves_output_alias_before_writing(self):
        alias = self.root / "alias"
        try:
            alias.symlink_to(self.cue.parent, target_is_directory=True)
        except OSError as exc:
            self.skipTest(f"directory symlinks unavailable: {exc}")
        result, error = self.run_tool("--cue", self.cue, "--output", alias / "audio")
        self.assertEqual(result, 1)
        self.assertIn("read-only source directory", error)
        self.assertFalse((self.cue.parent / "audio").exists())

    def test_invalid_quality_and_existing_output_fail_before_encoding(self):
        self.out.mkdir()
        existing = self.out / "track02.ogg"
        existing.write_bytes(b"keep me")
        with patch.object(cdda, "encode_track") as encode:
            result, error = self.run_tool("--cue", self.cue, "--output", self.out, "--quality", "nan")
            self.assertEqual(result, 1)
            self.assertIn("quality", error)
            result, error = self.run_tool("--cue", self.cue, "--output", self.out)
            self.assertEqual(result, 1)
            self.assertIn("already exists", error)
            encode.assert_not_called()
        self.assertEqual(existing.read_bytes(), b"keep me")

    @patch.object(cdda, "encode_track", side_effect=fake_encode)
    @patch.object(cdda.shutil, "which", return_value="encoder")
    def test_batch_writes_physical_numbers_and_manifest_for_each_disc(self, _which, _encode):
        second_pcm = PCM[::-1]
        second = self.create_disc(self.root / "second", second_pcm)
        result = self.run_tool("--cd1-cue", self.cue, "--cd2-cue", second,
                               "--game-dir", self.out, "--audio-only", "--manifest")
        self.assertEqual(result, (0, ""))
        for index, (cue, pcm) in enumerate(((self.cue, PCM), (second, second_pcm)), 1):
            audio = self.out / f"cd{index}" / "audio"
            manifest = json.loads((audio / "tracks.json").read_text(encoding="utf-8"))
            self.assertEqual(manifest["cue"]["sha256"], sha256(cue.read_bytes()).hexdigest())
            self.assertEqual(manifest["bin"]["sha256"], sha256(pcm).hexdigest())
            self.assertEqual([track["track"] for track in manifest["tracks"]], [2, 3, 4])
            for track in manifest["tracks"]:
                expected = pcm[track["start_lba"] * cdda.SECTOR_BYTES:track["end_lba"] * cdda.SECTOR_BYTES]
                self.assertEqual((audio / track["file"]).read_bytes(), expected)
                self.assertEqual(track["pcm_sha256"], sha256(expected).hexdigest())

    @patch.object(cdda.shutil, "which", return_value="encoder")
    def test_encoder_failure_in_batch_leaves_no_partial_audio(self, _which):
        second = self.create_disc(self.root / "second")

        def fail_second(source, track, target, encoder, executable, quality):
            if Path(source.name).parent == second.parent:
                target.write_bytes(b"partial result")
                raise ValueError("encoder failed")
            return fake_encode(source, track, target, encoder, executable, quality)

        with patch.object(cdda, "encode_track", side_effect=fail_second):
            result, error = self.run_tool("--cd1-cue", self.cue, "--cd2-cue", second,
                                          "--game-dir", self.out, "--audio-only", "--manifest")
        self.assertEqual(result, 1)
        self.assertIn("encoder failed", error)
        for disc in ("cd1", "cd2"):
            self.assertEqual(list((self.out / disc / "audio").iterdir()), [])

    def run_extractor(self, cd1, cd2, *args):
        return self.run_tool("--cd1-cue", cd1, "--cd2-cue", cd2, "--game-dir", self.out,
                             "--extract-data", *args)

    @patch.object(cdda, "encode_track", side_effect=fake_encode)
    @patch.object(cdda.shutil, "which", return_value="encoder")
    def test_extract_data_prepares_both_layouts_with_physical_audio_numbers(self, _which, _encode):
        cd1, files1 = prepare_cue(self.root / "first", 1)
        cd2, files2 = prepare_cue(self.root / "second", 2)
        archive = self.root / "packages" / "game.zip"
        self.assertEqual(self.run_tool("--cd1-cue", cd1, "--cd2-cue", cd2,
                                       "--game-dir", self.out, "--manifest", "--zip", archive), (0, ""))
        with cdda.zipfile.ZipFile(archive) as package:
            self.assertEqual(len(package.namelist()), 61)
            self.assertNotIn("cd2/PACK1.VFS", package.namelist())
            self.assertEqual(package.read("FDPS.EXE"), b"FDPS.EXE")
            self.assertEqual(package.read("cd2/audio/track16.ogg"), bytes([16]) * 2352)
        for number, cue, expected, last in ((1, cd1, files1, 22), (2, cd2, files2, 16)):
            if number == 1:
                for name in cdda.INSTALL_FILES:
                    self.assertEqual((self.out / name).read_bytes(), expected.pop(name))
            root = self.out / f"cd{number}"
            self.assertEqual({path.name: path.read_bytes() for path in root.iterdir() if path.is_file()},
                             expected)
            audio = root / "audio"
            for track in range(2, last + 1):
                self.assertEqual((audio / f"track{track:02d}.ogg").read_bytes(), bytes([track]) * 2352)
            self.assertEqual(len(list(audio.glob("*.ogg"))), last - 1)
            manifest = json.loads((audio / "tracks.json").read_text(encoding="utf-8"))
            self.assertEqual(manifest["bin"]["sha256"], sha256(cue.with_suffix(".bin").read_bytes()).hexdigest())

    @patch.object(cdda, "encode_track")
    def test_extract_data_rejects_missing_files_and_out_of_bounds_extents_before_staging(self, encode):
        cd1, _ = prepare_cue(self.root / "first", 1)
        cd2, _ = prepare_cue(self.root / "second", 2)
        image = cd2.with_suffix(".bin")
        original = image.read_bytes()
        name_offset = original.index(b"END.VID;1")
        extent_offset = name_offset - 33 + 2
        for offset, value, message in ((name_offset, b"BAD.VID", "missing END.VID"),
                                       (extent_offset, both_endian(0xffffffff, 4), "extent outside"),
                                       (extent_offset + 4, b"\xff", "inconsistent ISO")):
            with self.subTest(message=message):
                image.write_bytes(original[:offset] + value + original[offset + len(value):])
                result, error = self.run_extractor(cd1, cd2)
                self.assertEqual(result, 1)
                self.assertIn(message, error)
                self.assertFalse(self.out.exists())
        encode.assert_not_called()

    @patch.object(cdda, "encode_track", side_effect=fake_encode)
    @patch.object(cdda.shutil, "which", return_value="encoder")
    def test_extract_data_rejects_wrong_disc_without_leaving_partial_files(self, _which, _encode):
        cd1, _ = prepare_cue(self.root / "first", 1)
        cd2, _ = prepare_cue(self.root / "second", 2, marker=1)
        result, error = self.run_extractor(cd1, cd2)
        self.assertEqual(result, 1)
        self.assertIn("PASS.DAT does not identify CD2", error)
        self.assertFalse(any(path.is_file() for path in self.out.rglob("*")))
        self.assertEqual(list(self.out.rglob(".cdda-*")), [])

    @patch.object(cdda, "encode_track", side_effect=fake_encode)
    @patch.object(cdda.shutil, "which", return_value="encoder")
    def test_extract_data_leaves_only_preexisting_file_on_publish_failure(self, _which, _encode):
        cd1, _ = prepare_cue(self.root / "first", 1)
        cd2, _ = prepare_cue(self.root / "second", 2)
        self.out.mkdir()
        existing = self.out / "keep.txt"
        existing.write_text("keep", encoding="ascii")
        copy = cdda.shutil.copyfileobj

        def fail_on_cd2(source, target):
            if Path(target.name).parts[-2:] == ("cd2", "FD1.VID"):
                target.write(b"partial copy")
                raise OSError("copy failed")
            copy(source, target)

        with patch.object(cdda.shutil, "copyfileobj", side_effect=fail_on_cd2):
            result, error = self.run_extractor(cd1, cd2)
        self.assertEqual(result, 1)
        self.assertIn("copy failed", error)
        self.assertEqual([path for path in self.out.rglob("*") if path.is_file()], [existing])
        self.assertEqual(existing.read_text(encoding="ascii"), "keep")
        self.assertEqual(list(self.out.rglob(".cdda-*")), [])

    def test_extract_data_refuses_alias_to_media_inside_output_root(self):
        cd1, _ = prepare_cue(self.root / "first", 1)
        cd2, _ = prepare_cue(self.root / "second", 2)
        root = self.out / "cd2"
        root.mkdir(parents=True)
        try:
            (root / "audio").symlink_to(cd2.parent, target_is_directory=True)
        except OSError as exc:
            self.skipTest(f"directory symlinks unavailable: {exc}")
        result, error = self.run_extractor(cd1, cd2)
        self.assertEqual(result, 1)
        self.assertIn("read-only source directory", error)
        self.assertFalse((self.out / "cd1").exists())
        self.assertEqual({path.name for path in cd2.parent.iterdir()}, {"source.bin", "source.cue"})

    @patch.object(cdda.shutil, "which", return_value="encoder")
    def test_extract_data_rechecks_output_path_after_encoding(self, _which):
        cd1, _ = prepare_cue(self.root / "first", 1)
        cd2, _ = prepare_cue(self.root / "second", 2)

        def encode_with_alias(source, track, target, encoder, executable, quality):
            if Path(source.name) == cd2.with_suffix(".bin") and track.number == 16:
                try:
                    (self.out / "cd2" / "audio").symlink_to(cd2.parent, target_is_directory=True)
                except OSError as exc:
                    self.skipTest(f"directory symlinks unavailable: {exc}")
            return fake_encode(source, track, target, encoder, executable, quality)

        with patch.object(cdda, "encode_track", side_effect=encode_with_alias):
            result, error = self.run_extractor(cd1, cd2)
        self.assertEqual(result, 1)
        self.assertIn("output path changed", error)
        self.assertEqual(list(self.out.rglob("*.ogg")), [])
        self.assertEqual(list(self.out.rglob("*.VFS")), [])
        self.assertEqual({path.name for path in cd2.parent.iterdir()}, {"source.bin", "source.cue"})

    def test_zip_overlap_and_bad_parent_fail_before_encoding(self):
        cd1, _ = prepare_cue(self.root / "first", 1)
        cd2, _ = prepare_cue(self.root / "second", 2)
        not_a_dir = self.root / "not-a-dir"
        not_a_dir.write_text("file", encoding="ascii")
        with patch.object(cdda.shutil, "which", side_effect=AssertionError("should fail before encoder lookup")):
            result, error = self.run_extractor(cd1, cd2, "--zip", str(self.out / "cd1" / "PACK.VFS"))
            self.assertEqual(result, 1)
            self.assertIn("overlaps a game file", error)
            result, error = self.run_extractor(cd1, cd2, "--zip", str(not_a_dir / "game.zip"))
            self.assertEqual(result, 1)
            self.assertIn("not a directory", error)


if __name__ == "__main__":
    unittest.main()
