#!/bin/sh
# 保留独占 Xvfb 中原有的三参数入口。
exec "${PYTHON:-python3}" -B "$(dirname "$0")/field_play_input.py" "$@"
