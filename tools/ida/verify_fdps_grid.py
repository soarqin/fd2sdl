"""逐格比较 FDPS 原版 sub_2E030 @0x2e030 和 fdps_session_field_arrival。

原版直接读取带文件头的 MPL、DTL、ATTR 和 MAP，并调用 sub_2BA00。
给 SDL 的是同一格独立提取的细节、属性和 MAP 记录。此处不修改任何地格。
"""
from collections import Counter
from hashlib import sha256
import json
from pathlib import Path
from struct import pack, unpack_from
import subprocess
import sys

from unicorn.x86_const import UC_X86_REG_EIP, UC_X86_REG_ESP

from verify_fdps_callbacks import ROOT, RETURN, STACK, iter_resources, machine, original, put, word


def verify(install, probe):
    image, _ = original("fdps", install/"FDPS.EXE")
    identity = json.loads((ROOT/"docs/fdps/reference-identity.json").read_bytes())["installation"]
    for name in ("FIELD.VFS", "FIELD1.VFS", "FIELD2.VFS"):
        assert sha256((install/name).read_bytes()).hexdigest() == identity[name]["sha256"]
    maps = dict(iter_resources(install/"FIELD.VFS", ".DAT"))
    layers = dict(iter_resources(install/"FIELD1.VFS", ".MPL"))
    details = dict(iter_resources(install/"FIELD1.VFS", ".DTL"))
    attributes = dict(iter_resources(install/"FIELD2.VFS", ".DAT"))
    payload, expected, groups = [], [], Counter()
    for stage in range(30):
        data = maps[f"FIELD.VFS/MAP{stage:02}.DAT"]
        layer = layers[f"FIELD1.VFS/M{stage:02}0.MPL"]
        detail = details[f"FIELD1.VFS/M{stage:02}.DTL"]
        attr = attributes[f"FIELD2.VFS/ATTR{stage:02}0.DAT"]
        w, h = unpack_from("<HH", layer, 7)
        stride, rows = unpack_from("<HH", detail, 7)
        assert w <= stride and h <= rows
        cpu = machine(image, bytes(80), stage, 1)
        # 地形权值只影响 69d0c，选格查询不使用该值。
        for i, (ptr, content) in enumerate(((0x6013c, data), (0x69cb0, layer), (0x60148, detail),
                                           (0x69c98, attr), (0x60144, bytes(w*h+5)))):
            base = 0x400000 + 0x10000*i
            assert len(content) <= 0x10000
            cpu.mem_map(base, 0x10000)
            cpu.mem_write(base, bytes(content))
            put(cpu, ptr, base)
        sp = STACK + 0xff00
        for y in range(h):
            for x in range(w):
                index = detail[16+y*stride+x]
                tile = unpack_from("<H", layer, 11+2*(y*w+x))[0]
                flags = attr[17+4*tile]
                code, mode = data[49+2*index:51+2*index]
                payload.append(f"{stage} {index} {flags} {code} {mode}\n")
                result = []
                for query in (0, 1):
                    put(cpu, 0x69d90, 0xffffffff)
                    cpu.mem_write(sp, pack("<4I", RETURN, x, y, query))
                    cpu.reg_write(UC_X86_REG_ESP, sp)
                    cpu.emu_start(0x2e030, RETURN, count=500)
                    assert cpu.reg_read(UC_X86_REG_EIP) == RETURN
                    assert cpu.mem_read(0x69d06, 3) == bytes((index, 0, flags))
                    value = word(cpu, 0x69d90)
                    result.append(value if value != 0xffffffff else -1)
                    if value != 0xffffffff:
                        groups[stage, value, query] += 1
                expected.append((stage, x, y, result))
    data = "".join(payload).encode("ascii")
    lines = subprocess.check_output([probe, "--cells"], input=data, timeout=30).splitlines()
    for (stage, x, y, original_result), row in zip(expected, lines, strict=True):
        actual = list(map(int, row.split()))
        if actual != original_result:
            raise ValueError(f"MAP{stage:02} ({x},{y}): original {original_result}, SDL {actual}")
    assert len(expected) == 19995 and len(groups) == 19 and sum(groups.values()) == 280
    print(json.dumps(dict(cells=len(expected), queries=2*len(expected), inputs=sha256(data).hexdigest(),
                          groups=[[*k, v] for k, v in sorted(groups.items())])))


if __name__ == "__main__":
    verify(*(Path(arg).resolve(strict=True) for arg in sys.argv[1:]))
