"""Run the shared stage-0 input scenarios on CTest's private Xvfb display."""
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from field_play_scenarios import (ATTACK_EXPECTED, LETHAL_EXPECTED, WAIT_EXPECTED,
                                   cleanup_process, drive_attack_case, focus_initial_actor, wait_log)

driver_path, game, root = (Path(arg).resolve(strict=True) for arg in sys.argv[1:4])
parent = Path(sys.argv[4] if len(sys.argv) > 4 else tempfile.gettempdir()).resolve()
original = (root/"original_game").resolve()
assert parent != original and original not in parent.parents
parent.mkdir(parents=True, exist_ok=True)
work = Path(tempfile.mkdtemp(prefix="fd2-field-input-", dir=parent))
print(work, flush=True)


def driver(command, *args):
    subprocess.run([driver_path, "quit" if command == "close" else command, *args],
                   check=True, timeout=30)


for name, mode, seed, expected in (("wait", "wait", 0x7a18, WAIT_EXPECTED),
                                   ("attack", "attack", 0x7a18, ATTACK_EXPECTED),
                                   ("lethal", "attack", 496, LETHAL_EXPECTED)):
    path = work / (name + ".log")
    env = dict(os.environ, SDL_VIDEO_DRIVER="x11", SDL_AUDIO_DRIVER="dummy",
               FD2SDL_SAVE_PATH=str(work/(name + ".sav")), FD2SDL_FIELD_RNG_SEED=str(seed))
    env.pop("FD2SDL_APP_PCM_CAPTURE_DIR", None)
    with path.open("wb") as output:
        game_process = subprocess.Popen([game, "--no-config", "--field-play", "0"], cwd=root, env=env,
                                       stdout=output, stderr=subprocess.STDOUT)
        try:
            wait_log(game_process, path, "field input ready: stage=0 turn=1 phase=2")
            focused = focus_initial_actor(driver, game_process, path, mode)
            if mode == "attack":
                drive_attack_case(driver, game_process, path, expected)
            else:
                driver(focused)
            log = wait_log(game_process, path, expected[-1])
            for marker in expected:
                assert marker in log, (path, marker)
        finally:
            cleanup = cleanup_process(game_process, driver)
            if not cleanup["ok"]:
                raise RuntimeError(cleanup)
    print(f"{name} passed", flush=True)
