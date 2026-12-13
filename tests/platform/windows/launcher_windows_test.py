"""Exercise the setup window and the resulting game using owned HWND input and WGC."""
import configparser
import ctypes
from ctypes import wintypes as win
import hashlib
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile
import time
from zipfile import ZipFile, ZIP_DEFLATED

from PIL import Image, ImageChops

ROOT = Path(__file__).resolve().parents[3]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tests/platform")]
from package_windows_release import DOCUMENTED_RESOURCE_FILES
from run_original_comparison import Capture, driver_call, running
from setup_glyphs import check_glyphs, setup_glyphs


def select_path(process, report, path=None):
    """Drive the owned Windows picker without activating the window."""
    user = ctypes.WinDLL("user32", use_last_error=True)
    callback = ctypes.WINFUNCTYPE(win.BOOL, win.HWND, win.LPARAM)
    user.EnumWindows.argtypes = [callback, win.LPARAM]
    user.EnumChildWindows.argtypes = [win.HWND, callback, win.LPARAM]
    user.GetWindowThreadProcessId.argtypes = [win.HWND, ctypes.POINTER(win.DWORD)]
    user.GetWindow.argtypes = [win.HWND, win.UINT]
    user.GetWindow.restype = win.HWND
    user.GetForegroundWindow.restype = win.HWND
    user.IsWindow.argtypes = [win.HWND]
    user.IsWindowVisible.argtypes = [win.HWND]
    user.ShowWindowAsync.argtypes = [win.HWND, ctypes.c_int]
    user.GetWindowTextW.argtypes = user.GetClassNameW.argtypes = [win.HWND, win.LPWSTR, ctypes.c_int]
    user.GetDlgItem.argtypes = [win.HWND, ctypes.c_int]
    user.GetDlgItem.restype = win.HWND
    user.GetDlgCtrlID.argtypes = [win.HWND]
    user.PostMessageW.argtypes = [win.HWND, win.UINT, win.WPARAM, win.LPARAM]
    user.SendMessageTimeoutW.argtypes = [win.HWND, win.UINT, win.WPARAM, win.LPARAM,
                                         win.UINT, win.UINT, ctypes.POINTER(ctypes.c_size_t)]

    def owned(hwnd):
        pid = win.DWORD()
        return bool(hwnd and user.GetWindowThreadProcessId(hwnd, ctypes.byref(pid)) and pid.value == process.pid)

    def find(match, parent=None):
        found = []

        @callback
        def check(hwnd, _):
            if owned(hwnd) and user.IsWindowVisible(hwnd) and match(hwnd):
                found.append(hwnd)
                return False
            return True

        if parent is None:
            user.EnumWindows(check, 0)
        else:
            user.EnumChildWindows(parent, check, 0)
        return found[0] if found else None

    def text(get, hwnd):
        buf = ctypes.create_unicode_buffer(1024)
        get(hwnd, buf, len(buf))
        return buf.value

    def wait_for(predicate):
        deadline = time.monotonic() + 6
        while process.poll() is None and time.monotonic() < deadline:
            if result := predicate():
                return result
            time.sleep(.05)
        raise AssertionError("Owned dialog did not reach the expected state")

    dialog = wait_for(lambda: find(lambda hwnd:
        owned(user.GetWindow(hwnd, 4)) and text(user.GetClassNameW, hwnd) == "#32770"))
    owner = user.GetWindow(dialog, 4)

    def press(button_id):
        button = user.GetDlgItem(dialog, button_id)
        assert owned(dialog) and owned(button)
        delivered = bool(user.PostMessageW(dialog, 0x0111, button_id, button))  # WM_COMMAND
        report.append({"pid": process.pid, "dialog": dialog, "button_id": button_id, "delivered": delivered})
        assert delivered

    try:
        if path is None:
            press(2)  # IDCANCEL
        else:
            is_directory = path.is_dir()
            # Folder selection can use edt1 or the SHBrowseForFolder edit box.
            # The file-name Edit is nested in cmb13.
            edit_ids = (1152, 14148) if is_directory else (1148,)
            edit = wait_for(lambda: find(lambda hwnd: text(user.GetClassNameW, hwnd) == "Edit" and
                                         user.GetDlgCtrlID(hwnd) in edit_ids, dialog))
            assert owned(edit)
            edit_id = user.GetDlgCtrlID(edit)
            value = ctypes.create_unicode_buffer(str(path))
            result = ctypes.c_size_t()
            delivered = bool(user.SendMessageTimeoutW(edit, 0x000C, 0, ctypes.addressof(value), 2, 2000,
                                                      ctypes.byref(result)))  # WM_SETTEXT, SMTO_ABORTIFHUNG
            report.append({"pid": process.pid, "dialog": dialog, "edit": edit, "edit_id": edit_id,
                           "delivered": delivered})
            assert delivered and result.value
            press(1)
            if edit_id == 1152:
                wait_for(lambda: not user.IsWindowVisible(dialog) or find(
                        lambda hwnd: text(user.GetClassNameW, hwnd) == "ToolbarWindow32" and
                        text(user.GetWindowTextW, hwnd).endswith(str(path)), dialog))
                if user.IsWindowVisible(dialog):
                    press(1)
        wait_for(lambda: not user.IsWindow(dialog))
    finally:
        if owned(dialog) and user.IsWindowVisible(dialog):
            user.PostMessageW(dialog, 0x0010, 0, 0)  # WM_CLOSE
    # The shell can restore focus to the launcher when the modal dialog closes.
    if user.GetForegroundWindow() == owner:
        assert owned(owner) and user.ShowWindowAsync(owner, 0)  # SW_HIDE
        wait_for(lambda: not user.IsWindowVisible(owner) and user.GetForegroundWindow() != owner)
        assert owned(owner) and user.ShowWindowAsync(owner, 8)  # SW_SHOWNA
        wait_for(lambda: user.IsWindowVisible(owner) and user.GetForegroundWindow() != owner)


def run(game, driver, artifacts):
    if artifacts.resolve().is_relative_to((ROOT / "original_game").resolve()):
        raise ValueError("artifact path inside original resources")
    artifacts.mkdir(parents=True, exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix="launcher-", dir=artifacts))
    config = work / "启动设置.cfg"
    env = dict(os.environ, SDL_AUDIODRIVER="dummy", FD2SDL_SAVE_PATH=str(work / "FD2.SAV"))
    report = {"processes": [], "checkpoints": [], "picker_input": [],
              "exe_sha256": hashlib.sha256(game.read_bytes()).hexdigest()}
    font = setup_glyphs()

    def frame(p, name, size=(800, 540)):
        target = work / (name + ".bmp")
        # WGC starts after the owned window is visible. Retain the first valid checkpoint.
        deadline = time.monotonic() + 8
        handoff = size != (800, 540)
        while True:
            try:
                driver_call(driver, "capture", p, target)
                with Image.open(target) as source:
                    image = source.convert("RGB")
                # The outgoing setup HWND can still be visible during the handoff.
                if not (handoff and image.size == (800, 540) and time.monotonic() < deadline):
                    break
            except RuntimeError as error:
                transient = ("no visible window", "blank or nearly uniform", "geometry changed")
                if handoff:
                    transient += ("window closed during capture", "ambiguous visible windows")
                if p.poll() is not None or time.monotonic() >= deadline or not any(x in str(error) for x in transient):
                    raise
            time.sleep(0.15)
        assert image.size == size, (name, image.size)
        assert len(image.getcolors(image.width * image.height)) > 5, name
        report["checkpoints"].append({"frame": target.name, "size": size})
        return image

    def glyphs(image, x, y, label):
        check_glyphs(font, image, x, y, label)
        report["checkpoints"][-1].setdefault("labels", []).append(label)

    def launch(name, args, settings, locale="zh_CN", cwd=ROOT):
        return running([str(game), *args], cwd, dict(env, SDL_PREFERRED_LOCALES=locale),
                       work / (name + ".log"), driver,
                       report["processes"], settings=settings)

    def copy_assets(directory):
        directory.mkdir(parents=True)
        for name in DOCUMENTED_RESOURCE_FILES:
            shutil.copyfile(ROOT / "original_game" / name, directory / name)

    try:
        with launch("first", [], config) as p:
            controls = Capture(driver, p, work)
            image = frame(p, "paths")
            glyphs(image, 206, 93, "路径")
            glyphs(image, 206, 380, "资源齐全")
            glyphs(image, 465, 27, "默认节奏与规则")
            glyphs(image, 700, 26, "繁體中文")
            for page, title in [("video", "画面"), ("sound", "声音"), ("keyboard", "键盘"),
                                ("gamepad", "手柄"), ("pacing", "节奏与规则")]:
                controls.key("PAGEDOWN")
                image = frame(p, page)
                glyphs(image, 206, 93, title)
                if page == "video":
                    controls.key("ENTER")
                    controls.key("LEFT")
                    glyphs(frame(p, "scale"), 464, 135, "2")
                if page == "keyboard":
                    for _ in range(6):
                        controls.key("DOWN", fast=True)
                    controls.key("ENTER")
                    controls.key("A")
                if page == "pacing":
                    glyphs(image, 214, 135, "升级属性成长")
                    glyphs(image, 464, 135, "原版随机")
                    for y, label, value in [
                            (175, "第 23 章罗德曼加入", "蜜蒂不加入则罗德曼加入"),
                            (215, "修正 30 级经验归零", "开启"),
                            (255, "AI 攻击高防御目标", "关闭"),
                            (295, "休息不回血", "关闭"),
                            (335, "修正凯拉斯转职", "开启")]:
                        glyphs(image, 214, y, label)
                        glyphs(image, 464, y, value)
                    controls.key("RIGHT")
                    glyphs(frame(p, "growth-max"), 464, 135, "最大成长+1")
                    controls.key("RIGHT")
                    image = frame(p, "growth-max-minus-one")
                    glyphs(image, 464, 135, "最大成长")
                    glyphs(image, 465, 27, "自定义节奏与规则")
                    controls.key("RIGHT")
                    glyphs(frame(p, "growth-min"), 464, 135, "最小成长")
                    controls.key("LEFT")
                    controls.key("DOWN")
                    controls.key("RIGHT")
                    image = frame(p, "rodman-always")
                    glyphs(image, 464, 175, "必定加入")
                    glyphs(image, 206, 380, "两种招募方式均须在第 15 回合前获胜。")
                    controls.key("DOWN")
                    controls.key("LEFT")
                    for _ in range(4):
                        controls.key("DOWN")
                        controls.key("RIGHT")
            controls.key("TAB")
            controls.key("RIGHT")
            controls.key("ENTER")
            assert p.wait(timeout=5) == 0
        saved = config.read_bytes()
        values = configparser.ConfigParser(interpolation=None, strict=False)
        values.read_string(saved.decode("utf-8"))
        assert values["video"]["window_scale"] == "2"
        assert values["pacing"]["key_repeat_delay_ms"] == "501"
        assert values["rules"]["level_up_growth"] == "max_minus_one"
        assert values["rules"]["rodman_recruitment"] == "always"
        assert values["rules"]["fix_level_30_experience"] == "off"
        assert values["rules"]["ai_attack_high_defense"] == "on"
        assert values["rules"]["disable_rest_healing"] == "on"
        assert values["rules"]["fix_kaylas_promotion"] == "off"
        assert "A" in values["keyboard"]["Enter"].split(", ")
        with launch("discard", ["--setup"], config, locale="en_US,zh_CN") as p:
            controls = Capture(driver, p, work)
            image = frame(p, "reopened")
            glyphs(image, 206, 93, "路徑")
            glyphs(image, 465, 27, "自訂節奏與規則")
            glyphs(image, 700, 26, "简体中文")
            controls.key("PAGEUP")
            image = frame(p, "traditional-growth")
            glyphs(image, 206, 93, "節奏與規則")
            glyphs(image, 214, 135, "升級屬性成長")
            glyphs(image, 464, 135, "最大成長")
            for y, label, value in [
                    (175, "第 23 章羅德曼加入", "必定加入"),
                    (215, "修正 30 級經驗歸零", "關閉"),
                    (255, "AI 攻擊高防禦目標", "開啟"),
                    (295, "休息不回血", "開啟"),
                    (335, "修正凱拉斯轉職", "關閉")]:
                glyphs(image, 214, y, label)
                glyphs(image, 464, y, value)
            controls.key("F2")
            glyphs(frame(p, "switched-growth"), 464, 135, "最大成长")
            controls.key("ENTER")
            controls.key("RIGHT")
            controls.key("ESC")
            assert p.wait(timeout=5) == 0
        assert config.read_bytes() == saved
        missing = work / "discarded.cfg"
        with launch("cancel-first", [], missing) as p:
            frame(p, "cancel-first")
            Capture(driver, p, work).key("ESC")
            assert p.wait(timeout=5) == 0
        assert not missing.exists()
        with launch("start", ["--setup", "--map-preview", "0"], config) as p:
            controls = Capture(driver, p, work)
            glyphs(frame(p, "before-start"), 206, 93, "路径")
            controls.key("TAB")
            controls.key("TAB")
            controls.key("ENTER")
            baseline = frame(p, "game", (640, 400))
            assert len(baseline.getcolors(640*400)) >= 32
            controls.key("A")
            assert p.wait(timeout=5) == 0
        shader = work / "滤镜" / "channel swap.glsl"
        shader.parent.mkdir()
        shader.write_text("""// GLSL 缩放回归
#version 130
#ifdef VERTEX
in vec4 VertexCoord;
in vec2 TexCoord;
uniform mat4 MVPMatrix;
out vec2 uv;
void main() { gl_Position = MVPMatrix * VertexCoord; uv = TexCoord; }
#else
in vec2 uv;
uniform sampler2D Texture;
uniform vec2 TextureSize, InputSize, OutputSize;
out vec4 pixel;
void main() {
    if (TextureSize != vec2(320, 200) || InputSize != TextureSize ||
        OutputSize != vec2(640, 400)) pixel = vec4(1, 0, 1, 1);
    else pixel = vec4(texture(Texture, uv).bgr, 1);
}
#endif
""", encoding="utf-8-sig", newline="\r\n")
        shader_config = work / "shader.cfg"
        shader_config.write_bytes(saved)
        with launch("shader", ["--setup", "--map-preview", "0"], shader_config) as p:
            controls = Capture(driver, p, work)
            frame(p, "shader-launcher")
            for key in ("PAGEDOWN", "ENTER", *("DOWN",) * 5):
                controls.key(key)
            image = frame(p, "shader-off")
            glyphs(image, 214, 335, "GLSL 滤镜")
            glyphs(image, 464, 335, "关闭")
            controls.key("ENTER")
            select_path(p, report["picker_input"], shader)
            glyphs(frame(p, "shader-selected"), 464, 335, shader.name)
            controls.key("ENTER")
            select_path(p, report["picker_input"])
            glyphs(frame(p, "shader-cancelled"), 464, 335, shader.name)
            controls.key("TAB")
            controls.key("ENTER")
            image = frame(p, "shader-game", baseline.size)
            swapped = Image.merge("RGB", baseline.split()[::-1])
            assert ImageChops.difference(swapped, image).getbbox() is None
        values.read(shader_config, encoding="utf-8")
        assert Path(values["video"]["shader"]) == shader
        assert "GLSL shader loaded:" in (work / "shader.log").read_text(encoding="utf-8")
        report["shader_sha256"] = hashlib.sha256(shader.read_bytes()).hexdigest()

        companion = shader.with_name(shader.name + ".pass1")
        companion_source = """#ifdef VERTEX
in vec4 VertexCoord;
in vec2 TexCoord, Prev6TexCoord;
out vec2 uv, previous_uv;
void main() { gl_Position = VertexCoord; uv = TexCoord; previous_uv = Prev6TexCoord; }
#else
in vec2 uv, previous_uv;
uniform sampler2D Texture, Prev6Texture, PassPrev2Texture;
uniform vec2 InputSize, TextureSize, OutputSize, FinalViewportSize, PassPrev2TextureSize;
out vec4 pixel;
void main() {
    vec3 first = texture(Texture, uv).bgr;
    vec3 original = texture(PassPrev2Texture, uv).rgb;
    vec3 old = texture(Prev6Texture, previous_uv).rgb;
    if (InputSize != vec2(%d, %d) || TextureSize != InputSize || OutputSize != vec2(640, 400) ||
        FinalViewportSize != OutputSize || PassPrev2TextureSize != vec2(320, 200) ||
        first != original || old != original) pixel = vec4(1, 0, 1, 1);
    else pixel = vec4(first, 1);
}
#endif
"""
        companion.write_text(companion_source % (640, 400), encoding="utf-8")
        with launch("shader-pass1", ["--map-preview", "0"], shader_config) as p:
            assert ImageChops.difference(baseline, frame(p, "shader-pass1", baseline.size)).getbbox() is None
        assert "(+ .pass1)" in (work / "shader-pass1.log").read_text(encoding="utf-8")

        staging_shader = work / "staging-pass1scale-bilinear.glsl"
        staging_shader.write_text("""#version 120
varying vec2 uv;
uniform vec2 rubyInputSize, rubyTextureSize;
#ifdef VERTEX
attribute vec4 a_position;
attribute vec2 TexCoord;
void main() { gl_Position = a_position; uv = TexCoord * rubyInputSize / rubyTextureSize; }
#else
uniform sampler2D rubyTexture;
uniform vec2 rubyOutputSize;
uniform int rubyFrameCount;
void main() {
    if (__VERSION__ != 120 || rubyInputSize != vec2(320, 200) || rubyTextureSize != rubyInputSize ||
        rubyOutputSize != vec2(640, 400) || rubyFrameCount < 1) gl_FragColor = vec4(1, 0, 1, 1);
    else gl_FragColor = vec4(texture2D(rubyTexture, uv).bgr, 1);
}
#endif
""", encoding="utf-8")
        staging_config = work / "staging.cfg"
        staging_video = f"[video]\nwindow_scale = 2\nshader = {staging_shader}\n"
        for filter_name in ("nearest", "auto", "linear"):
            staging_config.write_text(staging_video + f"filter = {filter_name}\n", encoding="utf-8")
            name = f"shader-staging-{filter_name}"
            with launch(name, ["--map-preview", "0"], staging_config) as p:
                image = frame(p, name, baseline.size)
            assert "GLSL shader loaded:" in (work / f"{name}.log").read_text(encoding="utf-8")
            if filter_name == "nearest":
                assert ImageChops.difference(swapped, image).getbbox() is None
            elif filter_name == "auto":
                assert ImageChops.difference(swapped, image).getbbox() is not None
                auto_filtered = image
            else:
                assert ImageChops.difference(auto_filtered, image).getbbox() is None

        staging_shader.with_name(staging_shader.name + ".pass1").write_text(
            companion_source % (320, 200), encoding="utf-8")
        staging_config.write_text(staging_video + "filter = nearest\n", encoding="utf-8")
        with launch("shader-pass1scale", ["--map-preview", "0"], staging_config) as p:
            assert ImageChops.difference(baseline, frame(p, "shader-pass1scale", baseline.size)).getbbox() is None
        assert "(+ .pass1)" in (work / "shader-pass1scale.log").read_text(encoding="utf-8")

        companion.write_text("invalid companion", encoding="utf-8")
        with launch("shader-pass1-fallback", ["--map-preview", "0"], shader_config) as p:
            image = frame(p, "shader-pass1-fallback", baseline.size)
            assert ImageChops.difference(baseline, image).getbbox() is None
        fallback_log = (work / "shader-pass1-fallback.log").read_text(encoding="utf-8")
        assert ".pass1:" in fallback_log and "using SDL renderer" in fallback_log

        broken_shader = work / "smuberstep-glow-bilinear.glsl"
        broken_source = shader.read_text(encoding="utf-8-sig").replace(
            "#version 130", "#version 130invalid", 1).encode("utf-8")
        # Match the release file name and size while retaining different contents.
        broken_shader.write_bytes(broken_source.ljust(7998, b" "))
        broken_config = work / "broken-shader.cfg"
        broken_config.write_text(f"[video]\nwindow_scale = 2\nshader = {broken_shader}\n", encoding="utf-8")
        with launch("shader-fallback", ["--map-preview", "0"], broken_config) as p:
            image = frame(p, "shader-fallback", baseline.size)
            assert ImageChops.difference(baseline, image).getbbox() is None
        fallback_log = (work / "shader-fallback.log").read_text(encoding="utf-8")
        assert "using SDL renderer" in fallback_log
        assert "compatibility edits applied" not in fallback_log

        always = work / "always.cfg"
        always.write_text("[launcher]\nshow_on_start=on\n", encoding="utf-8")
        with launch("show-on-start", [], always) as p:
            glyphs(frame(p, "show-on-start"), 206, 93, "路径")
            Capture(driver, p, work).key("ESC")
            assert p.wait(timeout=5) == 0
        default_dir = work / "working-directory"
        copy_assets(default_dir)
        with launch("no-config", [], None, cwd=default_dir) as p:
            frame(p, "default-game", (960, 600))
        assert "config=none gameplay=default" in (work / "no-config.log").read_text(encoding="utf-8")

        custom_root = work / "custom-directory"
        custom_dir = custom_root / "游戏资料"
        copy_assets(custom_dir)
        custom = work / "custom.cfg"
        custom.write_text("[paths]\ngame_dir=xdata\n", encoding="utf-8")
        with launch("custom", ["--setup", "--map-preview", "0"], custom, cwd=custom_root) as p:
            controls = Capture(driver, p, work)
            image = frame(p, "custom-missing")
            glyphs(image, 214, 135, "选择游戏数据目录")
            glyphs(image, 214, 175, "选择游戏数据 ZIP")
            glyphs(image, 206, 380, "已找到 0/12")
            for key in ("ENTER", "ENTER"):
                controls.key(key)
            select_path(p, report["picker_input"])
            image = frame(p, "custom-cancelled")
            glyphs(image, 464, 135, "xdata")
            glyphs(image, 206, 380, "已找到 0/12")
            controls.key("ENTER")
            select_path(p, report["picker_input"], custom_dir)
            glyphs(frame(p, "custom-ready"), 206, 380, "资源齐全")
            controls.key("TAB")
            controls.key("ENTER")
            image = frame(p, "custom-game", (960, 600))
            assert len(image.getcolors(960 * 600)) >= 32
        assert "map preview: stage=0" in (work / "custom.log").read_text(encoding="utf-8")
        values.read(custom, encoding="utf-8")
        assert Path(values["paths"]["game_dir"]) == custom_dir
        archive = work / "原版.zip"
        with ZipFile(archive, "w", ZIP_DEFLATED) as package:
            for name in DOCUMENTED_RESOURCE_FILES:
                package.write(custom_dir / name, "外层/内层/" + name.lower())
            package.write(ROOT / "original_game" / "START.SAV", "外层/内层/FD2.SAV")
        archive_hash = hashlib.sha256(archive.read_bytes()).hexdigest()
        zip_config = work / "zip.cfg"
        zip_config.write_text(f"[paths]\ngame_dir={archive.name}\n", encoding="utf-8")
        with launch("zip", ["--setup", "--map-preview", "0"], zip_config, cwd=work) as p:
            image = frame(p, "zip-ready")
            glyphs(image, 214, 175, "选择游戏数据 ZIP")
            glyphs(image, 464, 175, archive.name)
            glyphs(image, 206, 380, "资源齐全")
            controls = Capture(driver, p, work)
            controls.key("TAB")
            controls.key("TAB")
            controls.key("ENTER")
            assert len(frame(p, "zip-game", (960, 600)).getcolors(960 * 600)) >= 32
        zip_log = (work / "zip.log").read_text(encoding="utf-8")
        assert "map preview: stage=0" in zip_log and "BGM: cannot open" not in zip_log
        assert hashlib.sha256(archive.read_bytes()).hexdigest() == archive_hash
        assert not (work / "FD2.SAV").exists()
        for name in DOCUMENTED_RESOURCE_FILES:
            assert (default_dir / name).read_bytes() == (custom_dir / name).read_bytes() == (
                ROOT / "original_game" / name).read_bytes()
        report["passed"] = True
    finally:
        (work / "report.json").write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding="utf-8")
        print(work)


if __name__ == "__main__":
    from fd2_windows_job import owned_job_required
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
