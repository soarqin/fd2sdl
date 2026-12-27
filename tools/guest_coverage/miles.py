"""两作隔离副本的 Miles 驱动设置。原安装目录和驱动文件只读。"""

from hashlib import sha256
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[2]

# DIG.INI、MDI.INI 和是否在 DOSBox 中启用 Gravis UltraSound。
# None 沿用安装状态。absent 不提供 INI，unknown 保留 INI 但指向不存在的驱动。
PROFILES = {
    "absent": ("absent", "absent", False),
    "unknown": ("unknown", "unknown", False),
    "auto": ("auto", "auto", False),
    "rap": ("RAP10.DIG", "MPU401.MDI", False),
    "jammer": ("JAMMER.DIG", None, False),
    "gus-digital": ("ULTRA.DIG", None, True),
    "gus-midi": ("SBLASTER.DIG", "ULTRA.MDI", True),
    "gus": ("ULTRA.DIG", "ULTRA.MDI", True),
    "pro": ("PROAUDIO.DIG", "auto", False),
}
SUPPORTED = {
    "fd2": {"absent", "unknown", "auto", "rap", "jammer", "gus-digital", "gus-midi"},
    "fdps": {"absent", "unknown", "pro", "rap", "jammer", "gus"},
}

# 安装版未默认选择的文件。FDPS 仅从 FD2 借用 MDI 文件，DIG 取自各自安装目录。
DRIVERS = {
    "SBPRO2.MDI": "2aa48568783f6c41df8dfb7e699181299e306fa330415a178fc48b23036c9a77",
    "RAP10.DIG": "d4e03dd5313e02291df43d41be2d289f7006a30ed24a195d8e872518999566bf",
    "MPU401.MDI": "32877d07f04f0fde8b4b4f9b16e9011a2e0ede547df011c1c7b9299fd87dafb9",
    "ULTRA.DIG": "4e63a94e272f37907910cc2a73120d2d21f3651a66bd06fcac7e80c93af55478",
    "ULTRA.MDI": "e7034fb38cd05821bb0960537745db75348c193c7a9889373bbcc86eb1cac17f",
    "SBLASTER.DIG": "3e55f51b14d98cf9db92f334ebf96585a55e725816c590e7eac99fc387da79d2",
    "JAMMER.DIG": "cca38c28eabe00b88e4bddd627fa68a68b2559029098b777129ca00201831a9c",
    "PROAUDIO.DIG": "63cc6ba6c0bebf80ebb073cfbef2b0de1ce508d006a94180095a0223ac4bb33c",
}


def configure(data, setting):
    if setting == "absent":
        return None
    if setting == "unknown":
        return b"DEVICE None\r\nDRIVER None\r\n"
    if setting == "auto":
        key, value = b"IO_ADDR", b"-1"
    elif setting in DRIVERS:
        key, value = b"DRIVER", setting.encode("ascii")
    else:
        raise ValueError("unknown Miles driver")
    result, n = re.subn(rb"^(" + key + rb" +)[^\r\n]+", rb"\g<1>" + value, data, flags=re.M)
    if n != 1:
        raise ValueError("missing or duplicate Miles setting")
    return result


def settings(game, home, profile, ail_log, fd2_mdi):
    if profile is None:
        return {}, {}, ""
    if not isinstance(profile, str) or profile not in SUPPORTED.get(game, ()) or ail_log is not True or fd2_mdi:
        raise ValueError("unsupported Miles configuration")
    digital, midi, gus = PROFILES[profile]
    replacement, files = {}, {}
    existing = {p.name.upper() for p in home.iterdir()}
    if game == "fdps" and "MDI.INI" in existing:
        raise ValueError("MDI.INI already installed")
    if profile == "unknown" and "NONE" in existing:
        raise ValueError("unexpected driver named None")
    for ini, setting in (("DIG.INI", digital), ("MDI.INI", midi)):
        if setting is None or (setting == "absent" and ini not in existing):
            continue
        if setting in ("absent", "unknown"):
            replacement[ini] = configure(b"", setting)
            continue
        root = (ROOT / "original_game").resolve(strict=True) if ini == "MDI.INI" else home
        source = root / ini
        if source.resolve(strict=True) != source:
            raise ValueError(f"redirected driver settings {ini}")
        data = source.read_bytes()
        if game == "fdps" and ini == "MDI.INI":
            if sha256(data).hexdigest() != "ee6b1c355df34893568508c10723d0cc8eb0e47db38942fd978f43d530f07cc6":
                raise ValueError("different MDI.INI template")
        replacement[ini] = configure(data, setting)
        if setting in DRIVERS:
            driver = setting
        elif setting == "auto" and ini == "MDI.INI" and game == "fdps":
            driver = "SBPRO2.MDI"
        else:
            continue
        if root != home and driver in existing:
            raise ValueError(f"driver already installed: {driver}")
        path = root / driver
        if path.resolve(strict=True) != path or sha256(path.read_bytes()).hexdigest() != DRIVERS[driver]:
            raise ValueError(f"different original driver: {driver}")
        files[driver] = path
    return replacement, files, "[gus]\ngus=true\n" if gus else ""


def ini_hashes(replacement):
    return {name: sha256(data).hexdigest() if data is not None else None for name, data in replacement.items()}


def verify_log(game, profile, debug, installed):
    """按原版实际调用核对配置读取、两种驱动的独立安装结果和句柄分配。"""
    digital, midi, _ = PROFILES[profile]
    requested = []
    for setting, default in ((midi, "SBPRO2.MDI"), (digital, "SB16.DIG")):
        if setting == "absent" or (setting is None and game == "fdps"):
            continue
        driver = default if setting in (None, "auto") else "None" if setting == "unknown" else setting
        requested.append(driver.encode("ascii"))
    if re.findall(rb"AIL_install_(?:MDI|DIG)_driver_file\(([^,]+),", debug) != requested:
        raise ValueError("unexpected Miles driver selection")
    # ULTRA.MDI 在这里返回空句柄，不能据此推断同名的数字音频驱动也失败。
    mdi_ok = profile in ("auto", "rap", "gus-digital", "pro") or (profile == "jammer" and game == "fd2")
    dig_ok = profile in ("auto", "rap", "gus", "gus-digital", "gus-midi")
    if (installed != [mdi_ok, dig_ok] or debug.count(b"AIL_allocate_sequence_handle(") != int(mdi_ok) or
            debug.count(b"AIL_allocate_sample_handle(") != (2 if game == "fd2" else 8) * int(dig_ok) or
            debug.count(b"AIL_start_sample(") != (23 if game == "fd2" and dig_ok else 0)):
        raise ValueError("wrong Miles driver response")
    return dict(mdi_installed=mdi_ok, dig_installed=dig_ok)
