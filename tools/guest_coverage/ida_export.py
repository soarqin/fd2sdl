"""由 IDA Domain 脚本运行器传入 db。只读导出，report.py 再逐字节确认代码对象。"""

import json
import os
from pathlib import Path


def export(database, folder, game):
    start = 0x10000
    stop = {"fd2": 0x4EF29, "fdps": 0x57C60}[game]
    if folder.resolve() != folder or not folder.is_dir():
        raise ValueError("use an isolated, existing IDA work directory")
    functions = []
    for fn in database.functions.get_between(start, stop):
        spans = [(ch.start_ea, ch.end_ea) for ch in database.functions.get_chunks(fn)]
        functions.append([fn.start_ea, database.functions.get_name(fn), spans])
    ins = [
        (i.ea, i.size) for i in database.instructions.get_between(start, stop) if database.heads.is_code(i.ea)
    ]
    block = database.bytes.get_bytes_at(start, size=stop - start)
    if len(block) != stop - start or not ins:
        raise ValueError("incomplete code object")
    with (folder / (game + "-code.bin")).open("xb") as out:
        out.write(block)
    with (folder / (game + "-code.json")).open("x", encoding="utf8") as out:
        json.dump(dict(functions=functions, ins=ins), out)
    print(len(functions), len(ins), len(block))


if "db" in globals():
    export(globals()["db"], Path(os.environ["FD_EVIDENCE"]), os.environ["FD_TARGET"])
