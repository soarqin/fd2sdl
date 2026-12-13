"""用 DOSBox-X 的指令时钟记录第 27 关三格光标和三轮加成浮字。"""
import json
import time

from fd2_dosbox_snapshot import parse_selector
from fdps.check_le import read_model
from run_le_preentry_check import LoaderRPC


class SpellRasterRPC(LoaderRPC):
    def __init__(self, executable):
        super().__init__({})
        self.image = read_model(executable.read_bytes())[3]

    def snapshot(self, work, name, **options):
        ram, info = super().snapshot(work, name, **options)
        if name.startswith("again-"):
            # 选格和施法的两段原指令分别确认本次加载的代码地址。
            offsets = []
            for va, size in ((0x2b4f0, 26), (0x26f41, 34)):
                anchor = bytes(self.image[va:va+size])
                assert len(anchor) == size and ram.count(anchor) == 1
                offsets.append(ram.index(anchor) - va)
            assert offsets[0] == offsets[1]
            self.base, self.work = offsets[0], work
            self.cs = info["registers_before"]["CS"]
            assert parse_selector(self.request(f"EXEC SELINFO {self.cs:X}"))["base"] == 0
            self.record.update(scope="FDPS stage 27 spell 20 guest raster timing", debugger_break_used=True)
        return ram, info

    def timestamp(self, va):
        pc = self.base + va
        self.request("EXEC BPDEL *")
        self.request(f"EXEC BP {self.cs:X}:{pc:X}")
        self.request("EXEC RUN")
        deadline = time.monotonic() + 4
        while time.monotonic() < deadline:
            regs = self.regs()
            if (regs["CS"], regs["EIP"]) == (self.cs, pc):
                break
            time.sleep(0.005)
        else:
            raise ValueError(f"Original did not reach {va:#x}")
        path = self.work / "LOGCPU.TXT"
        path.unlink(missing_ok=True)
        self.request("EXEC BPDEL *")
        self._exchange("EXEC LOGL 1")
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            lines = path.read_text("ascii").splitlines() if path.is_file() else []
            if lines:
                stamp, ip, _ = lines[0].split(None, 2)
                assert int(ip.split(":")[1], 16) == pc
                return float(stamp)
            time.sleep(.01)
        raise ValueError(f"Original instruction clock missing at {va:#x}")

    def target(self, evidence):
        sites = (0x2bed0, 0x2c0e1, 0x2c0e6, 0x2c0f2, 0x2c0f7, 0x2cdcc, 0x2bed5, 0x2bee4, 0x2bf32)
        self._exchange("BREAK")
        rows = [{hex(site): self.timestamp(site) for site in sites} for _ in range(5)]
        (evidence / "target-raster.json").write_text(json.dumps(rows, indent=2), encoding="utf-8")
        self.request("EXEC RUN")

    def popups(self, evidence, sample_clock):
        self._exchange("BREAK")
        rows = []
        for label, glyphs in (("attack", [59,60,60]), ("defense", [61,62,63]), ("accuracy", [61,62,64])):
            frames = []
            for tick in range(22):
                # 前三帧分测地形、浮字及回扫；每一帧均在复制显存后采集原版队列。
                sites = (0x1f383, 0x1f397, 0x1f39c, 0x1f482, 0x1f4cb) if tick < 3 else (0x1f4cb,)
                stamps = {hex(site): self.timestamp(site) for site in sites}
                state = sample_clock(f"{label}-{tick:02}")
                assert state["popup_glyphs"][:3] == glyphs
                frames.append(dict(tick=tick, times=stamps, state=state))
            rows.append(frames)
        (evidence / "popup-raster.json").write_text(json.dumps(rows, indent=2), encoding="utf-8")
        self.request("EXEC RUN")
