"""FD2 首战 FULL 普攻。沿用原版测试的存档、菜单图块、FIGANI 姿态及经验消息判据。"""
from hashlib import sha256
import json
import os
from pathlib import Path
import subprocess
import time

from PIL import Image

import run_original_battle_animation as battle
from replay import check_log
from title_replay import TITLE_HASHES

DOS_STEPS = ("title=UP", "continue=ENTER", "field=Z", "actor=ENTER", "move=ENTER",
             "attack=ENTER", "target=ENTER", "reward=WAIT", "ready=END")
SDL_STEPS = """field/1/8/15/0=Z field/1/7/14/0=ENTER summary/1/7/14/1=ENTER
field/1/7/14/3=ENTER field/1/8/14/4=ENTER field/1/8/14/0=END""".split()
PHASES = ("physical-attack", "physical-impact")


def prepare(assets):
    p = battle.prepare_runtime(assets, "physical-full-hit")
    if (p["initial_focus"] != (8, 15) or p["manifest"]["caster_raw"] != 0
            or p["manifest"]["targets"] != [11]
            or [(page["fragment"], page["requires_key"]) for page in p["pages"]] != [(488, False)]):
        raise ValueError("unexpected physical encounter")
    return p


def conditions(p):
    source, assets, actor = p["source"], p["assets"], p["source_actors"][0]
    view = battle.reward.actor_view(p["original"], source, assets, 0)
    return (
        battle.RoundOracle(assets, battle.screen(source, p["initial_focus"])).initial_browse,
        lambda im: battle.focused_actor(im, assets, actor),
        lambda im: battle.selection_state(im, assets, actor, p["movement"]),
        lambda im: battle.reward.command(im, source, view, 0, 0, [1, 5, 6, 9]),
        lambda im: battle.target_state(im, p),
        lambda im: battle.reward.page_match(im, p["pages"][0], assets),
        battle.reward.resource_browse(p, p["b4"]["model"]["immediate"], (8, 14)),
    )


def image(data):
    return Image.frombytes("RGBA", (320, 200), data).convert("RGB")


def observe(rpc, evidence, frames, p, rgba):
    match = conditions(p)
    for i, step in enumerate(DOS_STEPS):
        name, key = step.split("=")
        deadline = time.monotonic() + (130 if not i else 45)
        while time.monotonic() < deadline:
            sample = rpc.sample()
            if sample:
                data = rgba(sample)
                if i < 2:
                    ok = sha256(data).hexdigest() == TITLE_HASHES["fd2"][2*i]
                else:
                    rgb = image(data)
                    if name == "reward":
                        phases = battle.frame_oracle.classify_frame(rgb, p["frame_resources"])
                        for phase in phases:
                            file = f"{phase}-{rpc.sequence}.vga"
                            (evidence / file).write_bytes(sample)
                            frames[-1]["action"].append(dict(phase=phase, file=file,
                                                            sha256=sha256(sample).hexdigest()))
                    ok = match[i-2](rgb)
                if ok:
                    break
            if name != "reward":
                time.sleep(.4 if not i else .05)
        else:
            raise TimeoutError(f"unconfirmed battle checkpoint {name}")
        rpc.check()
        (evidence / f"{i:03d}.vga").write_bytes(sample)
        frames.append(dict(step=step, sha256=sha256(sample).hexdigest(), rgba=sha256(data).hexdigest(),
                           last_request=rpc.sequence, elapsed=time.monotonic() - rpc.started, action=[]))
        print(f"DOS physical {i} {step}", flush=True)
        if key not in ("WAIT", "END"):
            rpc.key(key)


def pairs(samples, candidates):
    """逐张对齐已辨认的原版姿态。重复采到同一姿态时可对应同一帧。"""
    result = []
    first = 0
    required = [*PHASES, "reward"]
    for index, (phase, data) in enumerate(samples):
        if required and phase == required[0]:
            required.pop(0)
        elif phase in required or phase not in PHASES:
            raise ValueError(f"unexpected action phase {phase}")
        try:
            found = candidates.index(data, first)
        except ValueError:
            raise ValueError(f"no complete matching frame for {phase} sample {index}") from None
        result.append(dict(phase=phase, dos=index, sdl=found, rgba=sha256(data).hexdigest()))
        first = found if index+1 < len(samples) and samples[index+1][0] == phase else found+1
    if required:
        raise ValueError(f"missing action phases {required}")
    return result


def compare(binary, assets, guest, evidence, frames, p, rgba):
    import replay
    work = replay.work_directory(replay.RUNS, [assets, evidence, replay.ROOT / "original_game"], "fd2-physical-")
    print(f"SDL physical {work}", flush=True)
    controls = conditions(p)
    for i, data in enumerate(guest["rgba"]):
        if i < 2:
            ok = sha256(data).hexdigest() == TITLE_HASHES["fd2"][i*2]
        else:
            ok = controls[i-2](image(data))
        if not ok:
            raise ValueError(f"invalid original battle checkpoint {i}")
    samples = []
    for item in frames[DOS_STEPS.index("target=ENTER")]["action"]:
        name = item["file"]
        if Path(name).name != name or not name.endswith(".vga"):
            raise ValueError("invalid action frame path")
        raw = (evidence / name).read_bytes()
        data = rgba(raw)
        if (sha256(raw).hexdigest() != item["sha256"]
                or item["phase"] not in battle.frame_oracle.classify_frame(image(data), p["frame_resources"])):
            raise ValueError(f"invalid original action frame {name}")
        samples.append((item["phase"], data))
    samples.append(("reward", guest["rgba"][DOS_STEPS.index("reward=WAIT")]))
    save = work / "FD2.SAV"
    save.write_bytes(p["encoded"])
    env = dict(os.environ, SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy", FD2SDL_CONFIG="none",
               FD2SDL_SAVE_PATH=str(save), FD2SDL_FIELD_RNG_SEED="0x7a18")
    env.pop("FD2SDL_APP_PCM_CAPTURE_DIR", None)
    log = work / "game.log"
    with log.open("xb") as out:
        subprocess.run([binary, assets, "physical", *SDL_STEPS], cwd=work, env=env, check=True,
                       stdout=out, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, timeout=60)
    text = log.read_text(encoding="utf-8", errors="replace")
    check_log(text, SDL_STEPS, ["field action: unit=0 command=attack acted=1 remaining=3",
                                "field attack: target=11 strikes=1 hit=1", "hp=0 defeated=1 hidden=1",
                                "field progress: kind=1 actor=0 fragment=488 value=99",
                                "field input ready: stage=0 turn=1 phase=2", "frame 5 field/1/8/14/0"])
    filenames = sorted(work.glob("action-*.rgba"))
    if (not filenames or text.splitlines().count(f"action frames {len(filenames)}") != 1
            or save.read_bytes() != p["encoded"]):
        raise ValueError("incomplete SDL action or modified save")
    for i, test in enumerate((*controls[:5], controls[-1])):
        if not test(image((work / f"{i:03d}.rgba").read_bytes())):
            raise ValueError(f"SDL battle checkpoint {i}")
    candidates = [path.read_bytes() for path in filenames]
    matched = pairs(samples, candidates)
    for item in matched:
        if item["phase"] != "reward" and item["phase"] not in battle.frame_oracle.classify_frame(image(candidates[item["sdl"]]), p["frame_resources"]):
            raise ValueError("wrong SDL pose")
    result = dict(passed=True, dosbox_live=guest["live"], guest_reference=guest["reference"],
                  video_initialized=False, window_created=False, renderer="software",
                  guest_receipt_sha256=guest["receipt_sha256"], fixture_sha256=sha256(p["encoded"]).hexdigest(),
                  binary_sha256=sha256(binary.read_bytes()).hexdigest(), seed="0x7a18",
                  steps=SDL_STEPS, action_frames=len(filenames), pairs=matched)
    (work / "case.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    save.unlink()
    for path in work.glob("*.rgba"):
        path.unlink()
    return work
