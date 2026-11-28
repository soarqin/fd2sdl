"""Exercise the SDL launcher on its own Xvfb display, with isolated configuration and saves."""
import configparser
from contextlib import contextmanager
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import time

from PIL import ImageGrab

game, original, artifacts = map(lambda value: Path(value).resolve(), sys.argv[1:4])
sys.path.insert(0, str(Path(__file__).resolve().parents[3] / "tools"))
from run_original_comparison import compare, normalize, title_templates

assert original not in (artifacts, *artifacts.parents)
artifacts.mkdir(parents=True, exist_ok=True)
work = Path(tempfile.mkdtemp(prefix="run-", dir=artifacts))
config = work / "fd2sdl.cfg"
save = work / "FD2.SAV"
environment = dict(os.environ, SDL_VIDEO_DRIVER="x11", SDL_AUDIODRIVER="dummy",
                   FD2SDL_SAVE_PATH=str(save), FD2SDL_TEST_AUDIO_QUIET="1")
xdotool = sys.argv[4]
zenity = shutil.which("zenity")
if zenity:
    environment.update(SDL_FILE_DIALOG_DRIVER="zenity", GDK_BACKEND="x11", GTK_USE_PORTAL="0",
                       XDG_CONFIG_HOME=str(work/"config"), XDG_CACHE_HOME=str(work/"cache"),
                       XDG_DATA_HOME=str(work/"data"))

def xdo(*args, check=True):
    return subprocess.run([xdotool, *map(str, args)], capture_output=True, text=True,
                          timeout=4, check=check).stdout.strip()

def window(process, settings):
    until = time.monotonic() + 12
    while process.poll() is None and time.monotonic() < until:
        ids = xdo("search", "--onlyvisible", "--pid", process.pid, "--name", "^FD2-SDL", check=False)
        for wid in ids.splitlines():
            title = xdo("getwindowname", wid, check=False)
            if title and settings == ("设置" in title or "設定" in title):
                xdo("windowfocus", "--sync", wid, check=False)
                if xdo("getwindowfocus", check=False) == wid:
                    return wid
        time.sleep(.08)
    raise AssertionError(("missing window", process.pid, settings, process.poll()))

def click(wid, x, y):
    xdo("mousemove", "--window", wid, x, y, "click", 1)

def edit(wid, value, accept=True):
    click(wid, 450, 145)
    xdo("key", "ctrl+a")
    xdo("type", "--clearmodifiers", str(value))
    xdo("key", "Return" if accept else "Escape")

def capture(wid):
    fields = dict(line.split("=", 1) for line in xdo("getwindowgeometry", "--shell", wid).splitlines())
    x, y, w, h = (int(fields[k]) for k in ("X", "Y", "WIDTH", "HEIGHT"))
    return ImageGrab.grab((x, y, x+w, y+h), xdisplay=os.environ["DISPLAY"]).convert("RGB")

@contextmanager
def application():
    with (work/"game.log").open("ab") as log:
        app = subprocess.Popen([game, "--config", config, "--setup"], cwd=work, env=environment,
                               stdout=log, stderr=log, start_new_session=True)
        try:
            yield app, window(app, True)
        finally:
            if app.poll() is None:
                os.killpg(app.pid, signal.SIGTERM)
                try:
                    app.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    os.killpg(app.pid, signal.SIGKILL)
                    app.wait(timeout=3)

def chooser(process, wid):
    click(wid, 450, 265)
    until = time.monotonic() + 6
    while time.monotonic() < until:
        for dialog in xdo("search", "--onlyvisible", "--class", "zenity", check=False).splitlines():
            pid = xdo("getwindowpid", dialog, check=False)
            if pid and os.getpgid(int(pid)) == process.pid:
                xdo("windowfocus", "--sync", dialog)
                return dialog
        time.sleep(.08)
    raise AssertionError("owned folder chooser did not open")


with application() as (app, wid):
    click(wid, 104, 507)
    capture(wid).save(work/"missing.png")
    assert app.poll() is None and not config.exists()
    edit(wid, original)
    click(wid, 292, 507)
    assert app.wait(5) == 0

saved = config.read_bytes()
values = configparser.ConfigParser(interpolation=None, strict=False)
values.read(config, encoding="utf-8")
assert values["paths"]["game_dir"] == str(original)
with application() as (app, wid):
    edit(wid, "discarded", accept=False)
    click(wid, 706, 507)
    assert app.wait(5) == 0 and config.read_bytes() == saved

if zenity:
    with application() as (app, wid):
        chooser(app, wid)
        xdo("key", "Escape")
        time.sleep(.4)
        xdo("windowfocus", "--sync", wid)
        xdo("key", "Escape")
        assert app.wait(5) == 0 and config.read_bytes() == saved

    picked = work / "chosen"
    picked.mkdir()
    # The chooser returns the selected directory. Keeping /./ in the edit makes
    # a stale text entry distinguishable from a successful system selection.
    manual = str(picked) + "/./"
    with application() as (app, wid):
        edit(wid, manual)
        dialog = chooser(app, wid)
        time.sleep(.3)
        frame = capture(dialog)
        frame.save(work/"system-chooser.png")
        click(dialog, frame.width-35, frame.height-25)
        until = time.monotonic() + 4
        while xdo("search", "--onlyvisible", "--class", "zenity", check=False):
            if time.monotonic() >= until:
                capture(dialog).save(work/"system-chooser-pending.png")
                raise AssertionError("system chooser did not close")
            time.sleep(.1)
        time.sleep(.3)
        xdo("windowfocus", "--sync", wid)
        capture(wid).save(work/"after-chooser.png")
        click(wid, 292, 507)
        time.sleep(.3)
        if app.poll() is None:
            click(wid, 292, 507)
        assert app.wait(5) == 0
        values.read(config, encoding="utf-8")
        selected = values["paths"]["game_dir"]
        assert selected != manual and Path(selected) == picked, selected

fixture = (original / "START.SAV").read_bytes()
save.write_bytes(fixture)
template = title_templates(original/"FDOTHER.DAT")[3][0]
with application() as (app, wid):
    edit(wid, original)
    click(wid, 104, 507)
    until = time.monotonic() + 30
    frame = None
    while time.monotonic() < until:
        wid = window(app, False)
        try:
            frame = capture(wid)
        except subprocess.CalledProcessError:
            # SDL may replace the initial X11 window while creating the renderer.
            if wid in xdo("search", "--onlyvisible", "--pid", app.pid, check=False).splitlines():
                raise
            continue
        if compare(template, normalize(frame))["ok"]:
            frame.save(work/"title.png")
            break
        xdo("key", "a")
        time.sleep(.22)
    else:
        if frame is not None:
            frame.save(work/"unexpected.png")
        raise AssertionError("title did not match original resource pixels")
    xdo("key", "Pause")
    assert app.wait(6) == 0
assert save.read_bytes() == fixture
print(work)
