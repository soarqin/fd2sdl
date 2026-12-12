"""从第 19 关原版开场档复现敌军开箱及玩家回合存档。"""
from pathlib import Path
import sys

from fdps_record_ai_round import record_round
from fd2_save_checks import decode_save
from fd2_windows_job import owned_job_required


def run(driver, emulator, install, cue, reference, output):
    origin = output.parent / "stage18-handoff/stage19.SAV"
    plain = bytearray(decode_save(origin))
    assert plain[0x30c3:0x30c6] == bytes((1, 65, 19))
    actor, thief = 0x12a3, 11
    at = actor + 80 * thief
    assert plain[at+0x34:at+0x37] == bytes((5, 29, 12)) and plain[at+0x3d] == 3
    assert plain[83+3*3:86+3*3] == bytes((0, 172, 0)) and not plain[0x30a6]
    # 只缩短赶路距离。保留原来的宝箱、装备、策略和撤离点，其他敌人本轮无法行动。
    plain[at:at+2] = bytes((21, 3))
    for i in range(65):
        pos = actor + i*80
        if not plain[pos+6] and i != thief:
            plain[pos+5] |= 1
    plain[0x30c6:0x30ca] = bytes((16, 0, 20, 3))
    def check(before, after, first, second):
        unit = after[80*thief:80*(thief+1)]
        assert unit[:2] == bytes((21, 2)) and unit[0x34:0x37] == bytes((7, 29, 12))
        assert unit[0x31:0x34] == bytes((0, 172, 0)) and unit[14:16] == bytes((0, 172))
        assert second["map_state"][3] == 1
        return {"actor": thief}

    record_round(driver, emulator, install, cue, reference, output, origin, plain, 2, "field-ai-chest", check)


if __name__ == "__main__":
    owned_job_required()
    run(*(Path(arg).resolve() for arg in sys.argv[1:]))
