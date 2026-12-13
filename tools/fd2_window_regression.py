"""在逐端核过输入、画面与存档后，复核 FD2 回放中每一处原始差异。"""

import json

from analyze_fd2_field_frames import FieldFrames, process
from analyze_fd2_prepare_frames import compare_pair, ui_group
from analyze_fd2_story_frames import Stances, explain_pair
from fd2_opening_evidence import ORIGINAL, sha
from fd2_original_cpu import checked_image
from fd2_stage_settlement import checked_session, paired_result
from original_reference import load_json
from verify_fd2_chest_menu import scan


def check_frames(frames, rows):
    """一处差异只允许一种解释。缺帧、重名、漏查或剩余一个像素都失败。"""
    if frames["original_only"] or frames["sdl_only"] or not frames["paired"]:
        raise AssertionError("missing counterpart")
    expected = {r["name"]: r["pixels"] for r in frames["different"]}
    if len(expected) != len(frames["different"]) or len(rows) != len(expected):
        raise AssertionError("incomplete or duplicate frame evidence")
    seen = set()
    for row in rows:
        name = row["name"]
        pixels = row["pixels"] if "pixels" in row else row["raw"]
        remaining = row["outside"] if row.get("group") == "selection" else row["remaining"]
        if (name in seen or expected.get(name) != pixels or pixels <= 0 or
                remaining != 0 or row.get("issue")):
            raise AssertionError(f"{name}: {pixels} different, {remaining} unexplained pixels")
        seen.add(name)


def check_save_details(details, count):
    if (set(details) - {"checksum", "metadata_tail", "unwritten", "unresolved"} or
            details.get("unresolved") or sum(details.values()) != count):
        raise AssertionError(f"unexplained save differences: {details}")


class StageComparison:
    """使用与离线核对相同的模板、图层和原版构造写集，不修改 pair.json。"""

    def __init__(self, game, image):
        self.game = game.resolve(strict=True)
        self.program = sha(self.game)
        self.image, _ = checked_image(ORIGINAL/"FD2.EXE", image)
        self.engine = FieldFrames(self.image)
        self.sprites = Stances(self.engine.icons, self.engine.assets["palette"])

    def check_chest(self, pair):
        commands = self.engine.assets["commands"]
        for side in ("original", "sdl"):
            result = scan(pair, side, commands, self.game if side == "sdl" else None)
            choice = pair["source"]["choice"]
            expected = {"take": 422, "full": 480, "no": 412, "cancel": 412}[choice]
            if (result["fragment"] != expected or result["opened"] != (choice == "take") or
                    result["menu_frames"] or result["visible"]["result"]):
                raise AssertionError(f"{side}: wrong chest result or stale action menu")

    def check(self, path):
        digest = sha(path)
        pair = load_json(path)
        frames = pair["frames"]
        for side in ("original", "sdl"):
            session = checked_session(pair[side], side)
            if side == "sdl" and session["exe_sha256"] != self.program:
                raise ValueError("comparison is for another candidate")
            if pair[side]["checkpoints"] != frames["paired"]:
                raise AssertionError("missing checkpoints")
        source = pair["source"]
        details, rows = {}, []
        items = frames["different"]
        if "box" in source:
            self.check_chest(pair)
        elif not pair["same_result"]:
            raise AssertionError("different stage results")
        elif "defeat_slot" in source:
            if pair["differences"] or any(
                    pair[k]["result"] != "defeat_return_title" or
                    pair[k]["save_sha256"] != source["fixture_sha256"] or
                    pair[k]["defeat_slot"] != source["defeat_slot"] for k in ("original", "sdl")):
                raise AssertionError("different defeat, return or save")
        else:
            stage = paired_result(path)
            details = stage["details"]
            if stage["phase"] == "settle" and source["stage"] == 5 and source.get("recruit") == 13:
                from verify_fd2_event_gates import check_recruit_save, recruit_template
                template = recruit_template(self.image, (ORIGINAL/"FDFIELD.DAT").read_bytes())
                proof = check_recruit_save(path, stage, template)
                details = {k: proof[k] for k in ("unwritten", "checksum")}
            check_save_details(details, stage["changed_bytes"])
            if any(ui_group(r["name"]) for r in items):
                rows.extend(compare_pair(path, stage, None, None)["rows"])
        if source.get("terminal") or any(r["name"].startswith(("entry-wait-", "story-")) for r in items):
            story = explain_pair(path, self.image, self.engine.assets, self.sprites, self.program)
            rows.extend(story["rows"])
            rows.extend(r for r in story["credits"] if r["raw"])
        field = [r for r in items if not ui_group(r["name"]) and
                 not r["name"].startswith(("entry-wait-", "story-", "credits-"))]
        if field:
            rows.extend(process(path, digest, field, self.engine)["rows"])
        check_frames(frames, rows)
        return dict(pair=digest, game=self.program, saves=details, frames=rows)

    def verify(self, path):
        result = self.check(path)
        with path.with_name("regression.json").open("x", encoding="utf-8") as stream:
            json.dump(result, stream, ensure_ascii=False, indent=2)
        print("Resource-verified frames:", len(result["frames"]), "save fields:", result["saves"])
