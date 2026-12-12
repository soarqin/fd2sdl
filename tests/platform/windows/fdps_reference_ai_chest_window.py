"""保留原有的第 19 关开箱窗口用例入口。"""
from pathlib import Path
import sys

from fdps_reference_ai_round_window import run
from fd2_windows_job import owned_job_required


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
