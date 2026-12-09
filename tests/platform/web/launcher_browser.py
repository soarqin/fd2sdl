"""Run both browser pickers with an isolated Playwright CLI session."""
import argparse
from functools import partial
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
args = parser.parse_args()
web, archive = args.web.resolve(strict=True), args.zip.resolve(strict=True)
fdps = (web / "fdpssdl.wasm").is_file()
assert (fdps or (web / "fd2sdl.wasm").is_file()) and archive.is_file()
original = (root / "original_game").resolve()
artifacts = args.artifacts.resolve()
assert artifacts != original and original not in artifacts.parents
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
    for token, value in (("PROBE_ZIP_PATH", str(probe)), ("GAME_ZIP_PATH", str(archive)),
                         ("GAME_DIRECTORY_PATH", str(directory)), ("INCOMPLETE_DIRECTORY_PATH", str(incomplete)),
                         ("REQUIRED_NAMES", DOCUMENTED_RESOURCE_FILES), ("SCREENSHOT_PATH", str(work / "settings.png"))):
        case = case.replace(token, json.dumps(value))
(work/"case.js").write_text(case, encoding="utf-8")
with ThreadingHTTPServer(("127.0.0.1", 0), partial(SimpleHTTPRequestHandler, directory=web)) as server:
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    base = [cli, "-s=" + session]
    try:
        subprocess.run([*base, "open", f"http://127.0.0.1:{server.server_port}/", "--config", str(work/"config.json")],
                       cwd=work, timeout=45, check=True)
        result = subprocess.run([*base, "run-code", "--filename", str(work/"case.js")],
                                cwd=work, timeout=240 if fdps else 90, capture_output=True, encoding="utf-8")
        (work / "case.log").write_text(result.stdout + result.stderr, encoding="utf-8")
        if result.returncode or "### Result\n" not in result.stdout:
            raise RuntimeError(f"Browser case did not finish. See {work / 'case.log'}")
        print(result.stdout.split("### Result\n", 1)[1].split("\n###", 1)[0].strip())
    finally:
        try:
            subprocess.run([*base, "close"], cwd=work, timeout=20)
        finally:
            server.shutdown()
            thread.join()
print(work)
