"""标题读键点与原版画面。普通回归只需标准库，复核本机 WGC 记录时才读 PNG。"""
from hashlib import sha256
import json
from pathlib import PureWindowsPath


# 来自 DOSBox-X 原版 WGC 的 320×200 RGBA（不透明），按高亮行编号排列。
# 依次取 fd2/title-menu、fdps/title-empty-save、fdps/title-with-save。
TITLE_HASHES = {
    "fd2": (
        "0a62bd8ee8629afbdfda8edd610985aaeaae00e711de8db89a3f7921b5847be6",
        "03620ba98402eb48811da66c232f67636ff0fb4a0119b2b5d397a8fa976a355c",
        "afd2876837e862f78caac3fc2e3d9d262ad6cfa1835c43ea1f635aeab8b5c87e",
    ),
    "empty": (
        "47bdff75b798b27af71629ae2707ae8ccd56596049e2287bd65394014ae5bb7f",
        "14dc3aaf568f336c79b151857bfc6d7a15c5ecb1ab1c6aedcdb79cb4074cdaa0",
        "d4454b26a5847964b306afc14ce3042ea5f3e5e7e6055814d719d9606bef17d4",
        "2d5f1b66512b6a98d454b93698c0d28138ed6d85133aac07cbf806bcf3b719b7",
    ),
    "with-save": (
        "fd8e0f4d67f512d8c55558ea165f62ed172d3dd5038118c53bc07b6ab92703a2",
        "18cc42a11d016e363c99473c7bada69bea9e1d940e421326c0d70371dfac8595",
        "016494df304f36f62e5381a42d4f6e63cdec92ae40806a74baeea18c61b13c6b",
        "4d5c9f71a807804e258711fba90a29d2d227631539f26009964466ab158e91e2",
    ),
}


def title_steps(case):
    if case == "fd2":
        return "title/0=DOWN title/1=UP title/0=UP title/2=DOWN title/0=ESC title/0=END".split()
    steps = "title/0=UP title/3=DOWN title/0=DOWN title/1=DOWN".split()
    if case == "empty":
        return steps + "title/2=ENTER title/2=SPACE title/2=ESC title/2=UP title/1=UP title/0=END".split()
    return steps + ["title/2=END"]


def check_inputs(process, events, keys):
    if not (process["cleaned"] and not process["forced_cleanup"] and process["exit_code"] == 0):
        raise ValueError("unclean DOSBox run")
    if [item["key"] for item in events] != keys:
        raise ValueError("DOSBox input order differs")
    for event in events:
        d = event["delivery"]
        if (event["pid"] != process["pid"] or d["pid"] != process["pid"] or not d["hwnd"]
                or d["backend"] != "PostMessageW HWND" or not all(d[k] is True for k in
                ("ok", "key_down_sent", "key_up_sent", "foreground_guard_ok", "noactivate_verified"))):
            raise ValueError("unverified DOSBox input")


def verify_reference(case, folder, assets, fixture):
    """只读验证原版记录。只用原版端点，忽略当时的 SDL 候选帧。"""
    from PIL import Image

    steps = title_steps(case)
    keys = [s.split("=")[1] for s in steps[:-1]]
    positions = [int(s.split("=")[0].split("/")[1]) for s in steps]
    hashes = {}
    if case != "fd2":
        for line in (folder / "SHA256SUMS").read_text(encoding="utf-8").splitlines():
            digest, name = line.split("  ", 1)
            if name in hashes:
                raise ValueError(f"duplicate reference entry: {name}")
            hashes[name] = digest

    def checked(name):
        path = folder / name
        if case != "fd2" and sha256(path.read_bytes()).hexdigest() != hashes[name]:
            raise ValueError(f"reference hash differs: {path}")
        return path

    receipt = checked("comparison.json" if case == "fd2" else "report.json").read_bytes()
    report = json.loads(receipt)
    process = report["processes"][0]
    if case == "fd2":
        if (report["ok"] is not True or report["original_unchanged"] is not True or report["menu_count"] != 3
                or report["capture"]["original"] != "Windows.Graphics.Capture DOSBox-X target window"
                or report["original_before"] != report["original_after"]
                or report["save_fixture"]["sha256"] != sha256(fixture.read_bytes()).hexdigest()):
            raise ValueError("FD2 title recording or save differs")
        events = [e for e in report["input_events"] if e["pid"] == process["pid"]]
        check_inputs(process, events[-len(keys):], keys)
        rows = report["original_checkpoints"]
        if ([(r["key"], r["selection"]) for r in rows] != list(zip(keys, positions[1:]))
                or not all(r["ok"] is True for r in rows)):
            raise ValueError("FD2 title response differs")
        sources = report["original_before"]
        dosbox = report["inputs"]["dosbox"]["sha256"]
        required = ("FD2.EXE", "FDOTHER.DAT", "ANI.DAT")
        images = {i: f"original-{i}-{key.lower()}.png" for i, key in enumerate(["default", *keys])}
    else:
        if report["passed"] is not True or report["case"] != case:
            raise ValueError("FDPS title recording differs")
        # 空档原版在返回首项后另按 Space 开始新游戏，这里止于首项。
        check_inputs(process, report["inputs"], keys + (["SPACE"] if case == "empty" else []))
        names = ["opening", "wrap-up", "wrap-down", "manual", "continue"]
        indices = [0, 1, 2, 3, 4]
        if case == "empty":
            names += ["disabled-enter", "disabled-space", "ignored-escape", "back-to-new-game"]
            indices += [5, 6, 7, 9]
        modes = [0, 2, 2, 0] if case == "empty" else [0] * 4
        if report["title_states"] != [dict(name=name, selection=positions[i], modes=modes)
                                     for i, name in zip(indices, names)]:
            raise ValueError("FDPS title response differs")
        if fixture:
            checked("dos/FDE.SAV")
        sources = {PureWindowsPath(s["path"]).name: s["sha256"] for s in report["sources"] if s["unchanged"]}
        dosbox = sources["dosbox-x.exe"]
        required = ("FDPS.EXE", "MISC.VFS")
        images = {i: f"{name}-wgc.png" for i, name in zip(indices, names)}
    config = sha256(checked("dosbox.conf").read_bytes()).hexdigest()
    if case != "fd2" and sources["dosbox.conf"] != config:
        raise ValueError("FDPS recorded configuration differs")
    for name in required:
        if sha256((assets / name).read_bytes()).hexdigest() != sources[name]:
            raise ValueError(f"recording uses different {name}")
    for i, name in images.items():
        with Image.open(checked(name)) as image:
            if image.size != (320, 200) or sha256(image.convert("RGBA").tobytes()).hexdigest() != TITLE_HASHES[case][positions[i]]:
                raise ValueError(f"original title frame differs: {name}")
    return {"path": str(folder), "receipt_sha256": sha256(receipt).hexdigest(),
            "dosbox_sha256": dosbox, "config_sha256": config,
            "checkpoints": images, "sources": {name: sources[name] for name in required}}
