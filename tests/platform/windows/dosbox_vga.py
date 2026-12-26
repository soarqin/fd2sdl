"""DOSBox-X 2026.10.01 的无窗口 VGA 与模拟键盘。只在本轮进程的回连上操作。

依据 b6abbd59 的 src/debug/debug.cpp (GetAddress、VGA、OUTB)、
debug_mcp.cpp (ControlServer_Poll) 与 src/hardware/keyboard.cpp (CMD_WRITEOUTPUT)。
"""
import ctypes
from ctypes import wintypes
from contextlib import contextmanager
from hashlib import sha256
import os
import re
import subprocess
import time

from fd2_dosbox_snapshot import OwnedRPC, REGISTERS, parse_registers, parse_selector

EV = "EXEC EV " + " ".join(REGISTERS)
# Set 1。方向键另送 E0 前缀。D2 只向 DOSBox 模拟的 8042 输出队列送入一个字节。
KEYS = {"UP": (0xe0, 0x48), "DOWN": (0xe0, 0x50), "ESC": (1,),
        "ENTER": (0x1c,), "SPACE": (0x39,), "Z": (0x2c,)}


def keyboard_commands(key, released):
    *prefix, scan = KEYS[key]
    return [command for value in [*prefix, scan | (0x80 if released else 0)]
            for command in ("EXEC OUTB 64 D2", f"EXEC OUTB 60 {value:02X}")]


def verify_commands(requests, keys):
    """复用时仍检查每条回执，拒绝错序、漏发、额外键和没有确认的请求。"""
    output = {}
    for key in keys:
        first = key["first_request"]
        commands = keyboard_commands(key["key"], False) + keyboard_commands(key["key"], True)
        if (not key["down"] or not key["up"] or first < 1
                or key["last_request"] != first + len(commands) - 1 or key["last_request"] > len(requests)):
            raise ValueError("incomplete keyboard receipt")
        for i, command in enumerate(commands, first):
            if i in output:
                raise ValueError("duplicate keyboard receipt")
            output[i] = command
    for i, event in enumerate(requests, 1):
        if event["id"] != str(i) or event["ok"] is not True:
            raise ValueError(f"unconfirmed guest request {i}")
        if i in output or event["command"].startswith("EXEC OUT"):
            if event["command"] != output.get(i) or event["response"]:
                raise ValueError(f"unexpected guest key at {i}")


def palette(lines):
    if len(lines) != 33 or lines[0] != "VGA DAC palette (RGB):":
        raise ValueError("missing full VGA DAC")
    result = bytearray()
    for offset, row in enumerate(lines[1:]):
        index, _, colors = row.partition(": ")
        values = colors.replace("-", " ").split()
        if index != f"{8*offset:02x}" or len(values) != 8 or any(len(v) != 6 for v in values):
            raise ValueError("invalid DAC row")
        result.extend(bytes.fromhex("".join(values)))
    if len(result) != 768 or max(result) > 63:
        raise ValueError("expected a 6-bit VGA DAC")
    return bytes(result)


def mode13(mode, draw, dac):
    # DOSBox-X 报告的是加倍扫描后的 400 行，显存仍为 200 行。
    fields = dict(re.findall(r"([\w-]+)=([^\s]+)", "\n".join([*mode, *draw, *dac])))
    return all(fields.get(k) == v for k, v in {
        "mode": "M_VGA", "width": "320", "height": "400", "resizing": "0",
        "addrline-total": "2", "disp-start": "0h", "real-start": "0h", "scanlen": "40",
        "chained": "1", "pel-pan": "0", "byte-skip": "0", "has-split": "0",
        "bits": "6", "pel_mask": "ffh",
    }.items())


def real_mode(registers):
    return not registers["CR0"] & 1 or bool(registers["EFLAGS"] & (1 << 17))


def flat_data(descriptor):
    return (descriptor["base"] == 0 and descriptor["limit"] >= 0xaf9ff
            and descriptor["type"] in (0x12, 0x13) and descriptor["flags"] in ("10010", "10011"))


def check_windows(pid):
    user = ctypes.WinDLL("user32", use_last_error=True)
    visible = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    def inspect(hwnd, _):
        owner = wintypes.DWORD()
        user.GetWindowThreadProcessId(wintypes.HWND(hwnd), ctypes.byref(owner))
        if owner.value == pid and user.IsWindowVisible(wintypes.HWND(hwnd)):
            visible.append(hwnd)
        return True

    if not user.EnumWindows(inspect, 0) or visible:
        raise RuntimeError(f"cannot confirm hidden DOSBox-X pid={pid}, visible={visible}")


class Guest(OwnedRPC):
    selector = None
    last = None

    def check(self):
        self._owner()
        check_windows(self.process.pid)
        self.record["window_checks"] += 1

    def key(self, key):
        self.check()
        delivery = dict(key=key, down=False, up=False, first_request=self.sequence + 1)
        self.record["keys"].append(delivery)
        for released, action in ((False, "down"), (True, "up")):
            replies = self._exchange_group(keyboard_commands(key, released))
            if any(replies):
                raise ValueError(f"unexpected 8042 response: {replies}")
            delivery[action] = True
            if not released:
                time.sleep(.06)
        delivery["last_request"] = self.sequence

    def sample(self):
        """返回同一显示状态的 DAC 和 64,000 个索引。切换模式时丢弃本次采样。"""
        if self.selector is None:
            regs = parse_registers(self.request(EV))
            if real_mode(regs):
                self.selector = 0
            elif regs["DS"] and flat_data(parse_selector(self.request(f"EXEC SELINFO {regs['DS']:X}"))):
                self.selector = regs["DS"]
            else:
                return None
        seg = self.selector
        address = f"{seg:X}:A0000" if seg else "A000:0"
        info = [f"EXEC SELINFO {seg:X}"] if seg else []
        dump = self.work / "FRAME.BIN"
        if dump.exists() or dump.is_symlink():
            raise FileExistsError(dump)
        replies = self._exchange_group([
            EV, *info, "EXEC VGA MODE", "EXEC VGA DRAW", "EXEC VGA DAC", "EXEC VGA DACPAL",
            f"EXEC MEMDUMPBIN {address} FA00 FRAME.BIN", "EXEC VGA DACPAL", *info, EV,
        ])
        before, after = parse_registers(replies[0]), parse_registers(replies[-1])
        mode, draw, dac, colors, saved, end_colors = replies[1+len(info):-1-len(info)]
        if not any("Memory dump binary success." in line for line in saved):
            raise ValueError("missing VGA memory dump")
        raw = dump.read_bytes()
        dump.unlink()
        if len(raw) != 64000:
            raise ValueError("wrong VGA memory dump size")
        if real_mode(before) != (not seg) or real_mode(after) != (not seg):
            self.selector = None
            return None
        if seg and (replies[1] != replies[-2] or not flat_data(parse_selector(replies[1]))):
            self.selector = None
            return None
        if before != after or colors != end_colors or not mode13(mode, draw, dac):
            return None
        self.last = palette(colors) + raw
        return self.last

    def close_guest(self, proc):
        # EXEC QUIT 直接抛出模拟器的正常退出信号，连接在 BEGIN 回执前关闭。
        if proc.poll() is None:
            try:
                self._owner()
                self.connection.sendall(f"REQ {self.sequence+1} EXEC QUIT\n".encode("ascii"))
                self.record["quit_sent"] = True
            except (OSError, ValueError):
                pass
            try:
                proc.wait(timeout=6)
            except subprocess.TimeoutExpired:
                self.record["forced"] = True
                proc.kill()
                proc.wait(timeout=5)
        self.record["exit_code"] = proc.returncode


@contextmanager
def session(executable, work, config, record):
    with Guest(record) as rpc, (work / "stdout.log").open("xb") as out:
        rpc.work = work
        record.update(keys=[], window_checks=0, forced=False, quit_sent=False,
                      all_business_fields_from_one_dump=False, guest_keyboard="emulated 8042")
        conf = work / "dosbox.conf"
        conf.write_bytes(config.replace("{port}", str(rpc.port)).encode("ascii"))
        record["config_sha256"] = sha256(conf.read_bytes()).hexdigest()
        env = dict(os.environ, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy",
                   TEMP=str(work), TMP=str(work))
        startup = subprocess.STARTUPINFO()
        startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = subprocess.SW_HIDE
        command = [str(executable), "-silent", "-noconsole", "-conf", str(conf), "-set", "mixer nosound=true"]
        record["command"] = command
        proc = subprocess.Popen(command, cwd=work, env=env, startupinfo=startup,
                                creationflags=subprocess.CREATE_NO_WINDOW, stdin=subprocess.DEVNULL,
                                stdout=out, stderr=subprocess.STDOUT)
        try:
            rpc.bind(proc)
            rpc.check()
            yield rpc
            rpc.check()
        finally:
            rpc.close_guest(proc)
    if record["forced"] or proc.returncode or not record["quit_sent"]:
        raise RuntimeError(f"unclean DOSBox-X exit {proc.returncode}")
    log = (work / "dosbox.log").read_text(errors="replace")
    if not re.search(r"(?m)^SDL: version [\d.]+, Video dummy, Audio dummy\s*$", log):
        raise RuntimeError("DOSBox-X did not confirm dummy drivers")
    record["drivers"] = "Video dummy, Audio dummy"
