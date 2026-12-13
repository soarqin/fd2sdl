"""核验 FD2 各平台共用的首战输入档和两次真实保存的结果。"""

from hashlib import sha256

from fd2_save_checks import decode_save
from run_original_load import META, STRIDE, UNITS, check_active_load_measurement


def validate_save_chain(seed, first, second):
    """沿用原版读回判据，移动一格空地后保存，重启读回再移动一格。"""
    paths = [path.resolve(strict=True) for path in (seed, first, second)]
    source = decode_save(paths[0])
    if source[META:META+10] != bytes((1, 12, 0, 0, 13, 6, 14, 6, 1, 4)):
        raise ValueError("expected the stage 0 turn 1 field save at (6,14)")
    actors = [source[i:i+STRIDE] for i in range(UNITS, UNITS + 12*STRIDE, STRIDE)]
    if any(not actor[5] & 1 and tuple(actor[:2]) in ((5, 14), (4, 14)) for actor in actors):
        raise ValueError("the two measurement cells must be empty")
    chain = []
    for x, path in zip((6, 5, 4), paths, strict=True):
        if x != 6:
            measured = decode_save(path)
            check_active_load_measurement(source, measured, [("LEFT", (4 + x*24, 28))])
            source = measured
        chain.append({"path": str(path), "cursor": [x, 14], "sha256": sha256(path.read_bytes()).hexdigest()})
    return chain
