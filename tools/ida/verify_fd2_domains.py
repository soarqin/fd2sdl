"""重用旧校验器的动态用例。原版镜像和函数字节另行核验，不复用历史 IDA 结论。"""
from hashlib import sha256
import json
from pathlib import Path
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from fd2_original_cpu import checked_image


def functions(image, ranges):
    for start, end, digest in ranges:
        if sha256(image[start:end]).hexdigest() != digest:
            raise ValueError(f"original bytes differ at {start:#x}")


def compare(image, check, probe):
    functions(image, ((start, *span) for start, span in check.FUNCTIONS.items()))
    raw = subprocess.check_output([probe], timeout=30)
    cases = check.load_cases(raw)
    result = [check.Original(image, case).run() for case in cases]
    return dict(cases=[r["case_id"] for r in result], input_sha256=sha256(raw).hexdigest(),
                result_sha256=sha256(json.dumps(result, sort_keys=True).encode()).hexdigest())


def visual(image, probe):
    import verify_fd2_page_lut as lut
    import verify_fd2_visual_clocks as clocks
    functions(image, lut.FUNCTIONS)
    functions(image, ((start, *span) for start, span in clocks.FUNCTIONS.items()))
    inputs, expected = [], []
    for tick, previous in ((0, 0), (2, 0), (3, 0), (4, 0), (5, 0), (32768, 32767),
                           (0, 0xffffffff), (0, 1), (65535, 0xfffffffa)):
        for kind, override in ((0, -1), (1, -1), (1, 8)):
            initial = [3, previous, 3, 1, previous, 19, previous]
            inputs.append([kind, tick, override, *initial])
            values, _ = clocks.execute(image, dict(kind=kind, tick=tick, override=override, initial=initial))
            expected.append(values)
    # 每行 6 格跳过、6 格实色零、3 个隔点和 6 个索引。两种写法从同一底图出发。
    rle = [v for y in range(24) for v in (0xc5, 5, 0, 0x42, y, 0x85, 0, 1, y, 127, 128, 255)]
    pixels = [i % 256 for i in range(24*24)]
    palette = list(reversed(range(256)))
    for kind in (0, 1):
        inputs.append([kind+2, len(rle), *rle, *palette, *pixels])
        expected.append(lut.execute(image, dict(kind=kind, rle=rle, initial=pixels, lut=palette)))
    payload = "".join(" ".join(map(str, row))+"\n" for row in inputs).encode("ascii")
    output = subprocess.check_output([probe], input=payload, timeout=30)
    for index, (row, want) in enumerate(zip(output.splitlines(), expected, strict=True)):
        if list(map(int, row.split())) != want:
            raise ValueError(f"visual result differs for case {index}")
    return dict(clocks=len(inputs)-2, pixels=1152, input_sha256=sha256(payload).hexdigest(),
                output_sha256=sha256(output).hexdigest())


def dispatch(image):
    import verify_fd2_special_cell as cell
    import verify_f1_callback82_order as teleport
    functions(image, [(0x190ac, 0x1956b, cell.FUNCTION_SHA)])
    routes = [(2, 0, True, 32), (2, 1, True, 32), (3, 1, True, 64), (255, 1, True, 32),
              (2, 1, False, 32), (255, 1, False, 64)]
    cases = [cell.execute(image, mode=m, actor=a, yes=y, flags=f) for m, a, y, f in routes]
    cases += [cell.execute(image, completed=True), cell.execute(image, flags=0),
              cell.execute(image, word=0x127, observe_word=True)]
    other = (ROOT / "original_game/FDOTHER.DAT").read_bytes()
    if sha256(other).hexdigest() != "882580dfa31bd22e069eb151b7a86a2b8dbcd8194ec755b00036c96a4a0e0667":
        raise ValueError("wrong FDOTHER")
    entries = teleport.archive_entries(other)
    return dict(cells=cases, caller=teleport.coalesced_caller(image),
                teleports=[teleport.teleport_access(image, entries, a, x, 18, x, 18) for a, x in ((29, 21), (30, 23))])


def verify(name, path, *args):
    image, _ = checked_image(ROOT / "original_game/FD2.EXE", Path(path))
    if name == "visual":
        return visual(image, *args)
    if name == "dispatch":
        return dispatch(image)
    if name == "opening":
        from verify_f1_boundaries import opening_calls
        # 规范 IDA 导出中 new_game_opening_play @0x3231b 的完整被调集合和函数块。
        leaves = {0x10b4e, 0x112a5, 0x11cac, 0x12d7b, 0x13185, 0x134e4, 0x135dd, 0x1366a,
                  0x15f84, 0x1f525, 0x205da, 0x25977, 0x32975, 0x32999, 0x3702f, 0x3790a}
        result = opening_calls(image, leaves, [(0x3231b, 0x32975)])
        assert {event["callee"] for event in result["calls"]} == leaves
        return result
    if name == "inventory":
        from verify_fd2_inventory_closure import check_original_writers
        return check_original_writers(image)
    if name == "constructors":
        import verify_f1_boundaries as constructors
        field = (ROOT / "original_game/FDFIELD.DAT").read_bytes()
        expected = json.loads((ROOT/"docs/formats/original-reference.json").read_bytes())["files"]["FDFIELD.DAT"]
        if len(field) != expected["size"] or sha256(field).hexdigest() != expected["sha256"]:
            raise ValueError("wrong FDFIELD")
        return constructors.constructor_vectors(image, constructors.archive_entries(field))
    if name == "effects":
        import verify_effect_owner_source as effects
        functions(image, (span for chunks in effects.FUNCTION_CHUNKS.values() for span in chunks))
        bounds = {pc: {"end": chunks[0][1]} for pc, chunks in effects.FUNCTION_CHUNKS.items()}
        return effects.argument_cases(image, bounds)
    if name == "focus":
        from verify_fd2_scene_waits import check_focus
        observed = subprocess.check_output([args[0], "--dialog-focus"], cwd=ROOT, timeout=30)
        return check_focus(image, observed.decode("utf-8-sig").splitlines())
    if name == "preparation":
        import verify_fd2_preparation as check
    elif name == "common_event":
        import verify_fd2_common_events as check
    else:
        raise ValueError(name)
    return compare(image, check, *args)


if __name__ == "__main__":
    print(json.dumps(verify(*sys.argv[1:])))
