"""Run both browser pickers with an isolated Playwright CLI session."""
import argparse
from functools import partial
from hashlib import sha256
from http.server import SimpleHTTPRequestHandler, ThreadingHTTPServer
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import threading
import uuid
from zipfile import ZipFile

root = Path(__file__).resolve().parents[3]
sys.path.insert(0, str(root / "tools"))
from package_windows_release import DOCUMENTED_RESOURCE_FILES

parser = argparse.ArgumentParser()
parser.add_argument("web", type=Path, help="built web directory")
parser.add_argument("zip", type=Path, help="user-supplied game-data ZIP")
parser.add_argument("artifacts", type=Path)
parser.add_argument("--fdps-prologue", type=Path, help="DOSBox-X prologue-dialogue-phases recording for the first new-game page")
parser.add_argument("--fdps-active-save", type=Path, help="local FDPS attack/fixture.sav or cd2-field/dos/FDE.SAV")
parser.add_argument("--fd2-active-save", type=Path, nargs=3, metavar=("SEED", "FIRST", "SECOND"),
                    help="stage 0 turn 1 FD2 saves at x=6, 5 and 4 (y=14)")
args = parser.parse_args()
web, archive = args.web.resolve(strict=True), args.zip.resolve(strict=True)
fdps = (web / "fdpssdl.wasm").is_file()
assert (fdps or (web / "fd2sdl.wasm").is_file()) and archive.is_file()
if (args.fdps_prologue or args.fdps_active_save) and not fdps:
    parser.error("--fdps-prologue and --fdps-active-save require the FDPSSDL Web build")
original = (root / "original_game").resolve()
artifacts = args.artifacts.resolve()
if any(artifacts.is_relative_to(path) for path in
       (original, web, (root / "build/test-artifacts/dosbox-reference").resolve())):
    parser.error("use an output directory outside the game, Web build and original recordings")
if args.fd2_active_save:
    if fdps:
        parser.error("--fd2-active-save requires the FD2SDL Web build")
    from fd2_platform_save import validate_save_chain
    from run_original_comparison import title_templates
    chain = validate_save_chain(*args.fd2_active_save)
recording = args.fdps_prologue.resolve(strict=True) if args.fdps_prologue else None
if recording:
    assert not artifacts.is_relative_to(recording)
artifacts.mkdir(parents=True, exist_ok=True)
work = Path(tempfile.mkdtemp(dir=artifacts, prefix="run-"))
cli = shutil.which("playwright-cli")
if not cli:
    raise SystemExit("The browser check requires playwright-cli and Chromium.")
session = "fd2-launcher-" + uuid.uuid4().hex
config = {"browser": {"browserName": "chromium", "isolated": True,
                      "launchOptions": {"headless": True, "args": ["--mute-audio", "--use-angle=swiftshader",
                                                                     "--enable-unsafe-swiftshader"]},
                      "contextOptions": {"viewport": {"width": 1280, "height": 850}}},
          "outputDir": str(work)}
browser = os.environ.get("PLAYWRIGHT_CHROMIUM_EXECUTABLE")
if browser:
    config["browser"]["launchOptions"]["executablePath"] = browser
(work/"config.json").write_text(json.dumps(config), encoding="utf-8")
if fdps:
    case = Path(__file__).with_name("fdps_zip_browser.js").read_text(encoding="utf-8")
    case = case.replace("GAME_ZIP_PATH", json.dumps(str(archive)))
    case = case.replace("SCREENSHOT_PATH", json.dumps(str(work / "game.png")))
    active_save = None
    if args.fdps_active_save:
        from fd2_g2_battle_oracle import crypt
        from fd2_save_checks import decode_save

        fixture = args.fdps_active_save.resolve(strict=True)
        plain = bytearray(decode_save(fixture))
        header = tuple(plain[0x30c3:0x30ca])
        cases = {
            (1, 23, 0, 8, 10, 16, 16): (1, "ArrowRight", ((17, 16), (18, 16))),
            (1, 54, 18, 6, 5, 10, 6): (2, "ArrowDown", ((10, 7), (10, 8))),
        }
        if header not in cases:
            parser.error(f"Unsupported FDPS activity fixture header: {header}")
        disc, cursor_key, cursors = cases[header]
        turn, actor_count, stage = header[:3]
        actors = (plain[offset:offset + 80] for offset in range(0x12a3, 0x12a3 + actor_count * 80, 80))
        assert not set(cursors) & {tuple(actor[:2]) for actor in actors if not actor[5] & 1}
        # 两步都留在原镜头内，只改光标和校验和。
        saved_hashes = []
        for cursor in cursors:
            plain[0x30c8:0x30ca] = bytes(cursor)
            plain[-4:] = sum(plain[:-4]).to_bytes(4, "little")
            saved_hashes.append(sha256(crypt(plain)).hexdigest())
        active_save = {"fixture": str(fixture), "fixtureSHA256": sha256(fixture.read_bytes()).hexdigest(),
                       "savedSHA256": saved_hashes, "cursorKey": cursor_key, "output": work.as_posix()}
    case = case.replace("ACTIVE_SAVE_CHECK", json.dumps(active_save))
    captures = None
    if recording:
        from PIL import Image
        hashes = {name: digest for digest, name in (
            row.split("  ", 1) for row in (recording / "SHA256SUMS").read_text(encoding="ascii").splitlines())}
        receipt = (recording / "report.json").read_bytes()
        assert sha256(receipt).hexdigest() == hashes["report.json"]
        native = json.loads(receipt)
        assert native["passed"] and native["case"] == "prologue-dialogue-phases" and native["fixture"] is None
        phases = native["states"]["prologue-page-1"]
        captures = work / "prologue"
        captures.mkdir()
    case = case.replace("PROLOGUE_DIRECTORY", json.dumps(str(captures) if captures else None))
else:
    case = Path(__file__).with_suffix(".js").read_text(encoding="utf-8")
    probe = work / "probe.zip"
    with ZipFile(probe, "w") as package:
        for name in DOCUMENTED_RESOURCE_FILES:
            package.writestr("probe/" + name, b"sample")
        package.writestr("probe/FD2.SAV", b"ignore this save")
    directory = work / "原版资料"
    directory.mkdir()
    with ZipFile(archive) as package:
        directories = {}
        for item in package.infolist():
            parent, _, name = item.filename.replace("\\", "/").rpartition("/")
            if name.upper() in DOCUMENTED_RESOURCE_FILES:
                directories.setdefault(parent, {})[name.upper()] = item
        assets, = (items for items in directories.values() if len(items) == len(DOCUMENTED_RESOURCE_FILES))
        assert sum(item.file_size for item in assets.values()) <= 128 * 1024 * 1024
        for name, item in assets.items():
            (directory / name.lower()).write_bytes(package.read(item))
    (directory / "FD2.SAV").write_bytes(b"ignore this save")
    incomplete = work / "missing-assets"
    incomplete.mkdir()
    (incomplete / "ANI.DAT").write_bytes(b"incomplete replacement")
    active_save = None
    if args.fd2_active_save:
        title = title_templates(directory / "fdother.dat")[3][0]
        active_save = {"fixture": chain[0]["path"], "fixtureSHA256": chain[0]["sha256"],
                       "titleSHA256": sha256(title.tobytes()).hexdigest(),
                       "savedSHA256": [item["sha256"] for item in chain[1:]], "output": work.as_posix()}
    case = case.replace("ACTIVE_SAVE_CHECK", json.dumps(active_save))
    for token, value in (("PROBE_ZIP_PATH", str(probe)), ("GAME_ZIP_PATH", str(archive)),
                         ("GAME_DIRECTORY_PATH", str(directory)), ("INCOMPLETE_DIRECTORY_PATH", str(incomplete)),
                         ("REQUIRED_NAMES", DOCUMENTED_RESOURCE_FILES), ("SCREENSHOT_PATH", str(work / "settings.png"))):
        case = case.replace(token, json.dumps(value))
(work/"case.js").write_text(case, encoding="utf-8")
with ThreadingHTTPServer(("127.0.0.1", 0), partial(SimpleHTTPRequestHandler, directory=web)) as server:
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    base = [cli, "-s=" + session]
    body_failed = False
    try:
        subprocess.run([*base, "open", f"http://127.0.0.1:{server.server_port}/", "--config", str(work/"config.json")],
                       cwd=work, timeout=45, check=True)
        try:
            result = subprocess.run([*base, "run-code", "--filename", str(work/"case.js")],
                                    cwd=work, timeout=240 if fdps or args.fd2_active_save else 90,
                                    capture_output=True, encoding="utf-8", errors="replace")
        except subprocess.TimeoutExpired as exc:
            out = exc.stdout if isinstance(exc.stdout, str) else (exc.stdout or b"").decode("utf-8", errors="replace")
            err = exc.stderr if isinstance(exc.stderr, str) else (exc.stderr or b"").decode("utf-8", errors="replace")
            (work / "case.log").write_text(out + err, encoding="utf-8")
            raise
        (work / "case.log").write_text(result.stdout + result.stderr, encoding="utf-8")
        if result.returncode or "### Result\n" not in result.stdout:
            raise RuntimeError(f"Browser case did not finish. See {work / 'case.log'}")
        browser_result = result.stdout.split("### Result\n", 1)[1].split("\n###", 1)[0].strip()
        print(browser_result)
        if args.fd2_active_save:
            result_data = json.loads(browser_result)
            if (result_data["activeSaveSHA256"] != active_save["savedSHA256"] or
                    validate_save_chain(*args.fd2_active_save) != chain):
                raise AssertionError("FD2 active saves or references changed")
            receipt = {"reference": chain, "observed": result_data,
                       "zip_sha256": sha256(archive.read_bytes()).hexdigest(),
                       "wasm_sha256": sha256((web / "fd2sdl.wasm").read_bytes()).hexdigest(),
                       "case_sha256": sha256((work / "case.js").read_bytes()).hexdigest()}
            (work / "active-save.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
        if args.fdps_active_save:
            assert json.loads(browser_result)["activeSaveSHA256"] == saved_hashes
            archive_sha = sha256()
            with archive.open("rb") as stream:
                for block in iter(lambda: stream.read(1024 * 1024), b""):
                    archive_sha.update(block)
            receipt = {"fixture": str(fixture), "fixture_sha256": active_save["fixtureSHA256"],
                       "stage": stage, "turn": turn, "disc": disc, "cursor_key": cursor_key,
                       "zip_sha256": archive_sha.hexdigest(),
                       "wasm_sha256": sha256((web / "fdpssdl.wasm").read_bytes()).hexdigest(),
                       "saves": [{"cursor": cursor, "sha256": digest}
                                 for cursor, digest in zip(cursors, saved_hashes)]}
            (work / "active-save.json").write_text(json.dumps(receipt, indent=2) + "\n", encoding="utf-8")
        if recording:
            frames = sorted(captures.glob("frame-*.png"))
            for frame in frames:
                with Image.open(frame) as shot:
                    assert shot.size == (640, 400)
                    pixels = shot.convert("RGB").tobytes()
                digest = sha256(pixels).hexdigest()
                if digest not in phases:
                    continue
                filename = phases[digest]
                source = (recording / filename).resolve(strict=True)
                assert source.is_relative_to(recording) and sha256(source.read_bytes()).hexdigest() == hashes[filename]
                with Image.open(source) as original:
                    assert original.size == (640, 400) and original.convert("RGB").tobytes() == pixels
                shutil.copyfile(frame, work / "prologue-page-1.png")
                comparison = {"reference": str(source), "reference_sha256": hashes[filename],
                              "recording_sha256": hashes["report.json"], "rgb_sha256": digest,
                              "wasm_sha256": sha256((web / "fdpssdl.wasm").read_bytes()).hexdigest()}
                (work / "comparison.json").write_text(json.dumps(comparison, indent=2), encoding="utf-8")
                print(f"Web new game: first dialogue matches DOSBox-X {filename}, RGB SHA-256 {digest}.")
                break
            else:
                raise AssertionError(f"First prologue page did not match the original recording. See {captures}")
            for frame in frames:
                assert frame.resolve(strict=True).parent == captures
                frame.unlink()
            captures.rmdir()
    except BaseException:
        body_failed = True
        raise
    finally:
        try:
            closed = subprocess.run([*base, "close"], cwd=work, timeout=20,
                                    capture_output=True, encoding="utf-8", errors="replace")
            if closed.returncode and not body_failed:
                raise RuntimeError(f"playwright-cli close failed ({closed.returncode}): {closed.stderr}")
        except subprocess.SubprocessError as exc:
            if not body_failed:
                raise RuntimeError(f"playwright-cli close failed: {exc}") from exc
        finally:
            server.shutdown()
            thread.join()
print(work)
