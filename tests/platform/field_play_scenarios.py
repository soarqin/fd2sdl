"""Windows 和 Xvfb 共用的战场输入、游戏响应检查与进程清理。"""
from pathlib import Path
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from fd2_windows_job import wait_log


WAIT_EXPECTED = [
    "field cursor: cell=(7,21)",
    "field action: unit=0 command=wait acted=1 remaining=3 phase=2",
    "field action: unit=1 command=wait acted=1 remaining=2 phase=2",
    "field action: unit=2 command=wait acted=1 remaining=1 phase=2",
    "field action: unit=3 command=wait acted=1 remaining=0 phase=1",
    "field acted gate: unit=0, interaction=browse",
    "field phase: turn=1 phase=1 remaining=0",
    "field phase: turn=1 phase=0 remaining=8",
    "field phase: turn=2 phase=2 remaining=4",
]
ATTACK_EXPECTED = [
    "field action: unit=2 command=attack acted=1 remaining=3 phase=2",
    # 原1b750派生后敌raw10防御4；2ebe1/2f7b6：攻击26经地形+5%=27，
    # floor(9*(27-4)/10)=20；4ebe3种子0x7a18的spread余1。
    "field attack: target=10 strikes=1 hit=1 critical=0 base=20 rolled=21 damage=21 total=21 hp=7 defeated=0 hidden=0",
    "field acted gate: unit=2, interaction=browse",
]
LETHAL_EXPECTED = [
    ATTACK_EXPECTED[0],
    "field attack: target=10 strikes=2 hit=1 critical=0 base=20 rolled=20 damage=8 total=28 hp=0 defeated=1 hidden=1",
    ATTACK_EXPECTED[-1],
]


def focus_initial_actor(driver, process, log, mode):
    """非幂等Z逐次等真实焦点ACK；漏采时停止，不让Enter误开系统确认框。"""
    if mode not in ("wait", "attack"):
        raise ValueError(f"unsupported input scenario: {mode}")
    for unit in range(1 if mode == "wait" else 3):
        driver("key", "Z")
        prefix = f"field focus: unit={unit},"
        text = wait_log(process, log, prefix, timeout=10)
        focused = [line for line in text.splitlines() if line.startswith("field focus:")][-1]
        if not focused.startswith(prefix) or not focused.endswith(", interaction=browse"):
            raise AssertionError(f"unexpected focus acknowledgement: {focused}; see {log}")
    return f"{mode}-focused"


def drive_attack_case(driver, process, log, expected):
    """实际auto-target ACK后提交；奖励后新ready才允许返回已行动的caster。"""
    def confirm(marker):
        offset = log.stat().st_size
        driver("key", "ENTER")
        return wait_log(process, log, marker, after=offset)

    driver("key", "ENTER")  # 初选简表保留下一方向键，不能在此等待收框日志。
    for _ in range(3):
        driver("key", "LEFT")
    text = confirm("field cursor: cell=(5,22)")
    cursor = [line for line in text.splitlines() if line.startswith("field cursor:")][-1]
    if not cursor.startswith("field cursor: cell=(5,22),") or "interaction=3," not in cursor:
        raise AssertionError("movement did not reach COMMAND at (5,22)")
    driver("key", "UP")
    text = confirm("field cursor: cell=(3,22)")
    cursor = [line for line in text.splitlines() if line.startswith("field cursor:")][-1]
    if not cursor.startswith("field cursor: cell=(3,22),") or "interaction=4," not in cursor:
        raise AssertionError("attack did not auto-focus target (3,22)")
    offset = log.stat().st_size
    driver("key", "ENTER")
    text = wait_log(process, log, expected[1], after=offset)
    if expected[0] not in text:
        raise AssertionError("attack result has no matching committed action")
    text = wait_log(process, log, "field input ready: stage=0 turn=1 phase=2", after=offset)
    if ("field progress: kind=1 actor=2 fragment=488" not in text or
            "field progress: kind=5 actor=2 fragment=0" not in text):
        raise AssertionError("post-attack ready has no complete GAIN/CLOSE sequence")
    for _ in range(2):
        driver("key", "RIGHT")
    confirm(expected[-1])


def cleanup_process(process, driver):
    """只清理本轮Popen：所有结果先正常关闭，超时才terminate/kill。"""
    result = {"pid": process.pid, "normal_close_requested": False,
              "terminate_requested": False, "kill_requested": False, "errors": []}
    if process.poll() is None:
        result["normal_close_requested"] = True
        try:
            driver("close")
        except Exception as error:
            result["errors"].append(f"normal close: {error}")
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            pass
        except OSError as error:
            result["errors"].append(f"normal wait: {error}")
    if process.poll() is None:
        result["terminate_requested"] = True
        try:
            process.terminate()
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            pass
        except OSError as error:
            result["errors"].append(f"terminate: {error}")
    if process.poll() is None:
        result["kill_requested"] = True
        try:
            process.kill()
            process.wait(timeout=5)
        except (OSError, subprocess.TimeoutExpired) as error:
            result["errors"].append(f"kill: {error}")
    result["exit_code"] = process.poll()
    result["forced"] = result["terminate_requested"] or result["kill_requested"]
    result["cleaned"] = result["exit_code"] is not None
    result["ok"] = result["cleaned"] and result["exit_code"] == 0 and not result["forced"] and not result["errors"]
    return result
