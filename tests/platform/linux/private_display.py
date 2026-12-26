"""XTest 和 xdotool 只用于 xvfb-run 创建的本地显示。"""
import os
from pathlib import Path
import re


def require_xvfb():
    auth = Path(os.getenv("XAUTHORITY", ""))
    if (not re.fullmatch(r":[0-9]+", os.getenv("DISPLAY", ""))
            or not auth.parent.name.startswith("xvfb-run.") or not auth.is_file()):
        raise SystemExit("requires a private xvfb-run display")
