"""Check battle music independently of the centered SAF effects."""
from array import array
from itertools import groupby
import math
import sys
import time
import wave

from cdda_vorbis_fixture import encode_track
from fd2_app_mix_capture import AppMixCapture, fact

MENU_TONE, CD1_BATTLE_TONE, CD1_ENEMY_TONE = 360, 520, 640
CD2_BATTLE_TONE, CD2_NEXT_TONE = 740, 920
SAMPLE_RATE = 48000
WINDOW = SAMPLE_RATE // 20
LOOP_SECONDS = 0.4
LOOP_FRAMES = int(SAMPLE_RATE * LOOP_SECONDS)
CAPTURE_MS = 25000


def make_battle_tracks(ffmpeg, cd1, *cd2_roots):
    tracks = [(cd1, 2, MENU_TONE), (cd1, 3, CD1_BATTLE_TONE), (cd1, 4, CD1_ENEMY_TONE)]
    for root in cd2_roots:
        tracks.extend(((root, 3, CD2_BATTLE_TONE), (root, 4, CD2_NEXT_TONE)))
    paths = []
    for root, number, frequency in tracks:
        path = root / "audio" / f"track{number:02d}.ogg"
        path.parent.mkdir(exist_ok=True)
        encode_track(ffmpeg, path, seconds=LOOP_SECONDS, alternate=True, frequencies=(frequency, frequency))
        paths.append(path)
    return paths


def music_capture_env(directory, max_ms=CAPTURE_MS):
    directory.mkdir()
    return {"FDPSSDL_APP_PCM_CAPTURE_DIR": str(directory), "FDPSSDL_APP_PCM_CAPTURE_MAX_MS": str(max_ms),
            "FDPSSDL_APP_PCM_CAPTURE_QUIET": "1"}


def start_music_capture(directory, process, max_ms=CAPTURE_MS):
    mix = AppMixCapture(directory, process.pid, max_ms)
    mix.start(process)
    time.sleep(0.5)
    return mix


def finish_music_capture(mix, process, expected):
    time.sleep(0.5)
    result = mix.finish(process)
    with wave.open(str(mix.wav), "rb") as wav:
        assert (wav.getnchannels(), wav.getsampwidth(), wav.getframerate()) == (2, 2, SAMPLE_RATE)
        assert wav.getnframes() == result["summary"]["frames"]
        samples = array("h", wav.readframes(wav.getnframes()))
    if sys.byteorder != "little":
        samples.byteswap()
    # Centered effects cancel in L-R. The generated tones are orthogonal in each 50 ms window.
    music = [left - right for left, right in zip(samples[::2], samples[1::2])]
    basis = {}
    for tone in (MENU_TONE, CD1_BATTLE_TONE, CD1_ENEMY_TONE, CD2_BATTLE_TONE, CD2_NEXT_TONE):
        angles = [2 * math.pi * tone * i / SAMPLE_RATE for i in range(WINDOW)]
        basis[tone] = ([math.cos(angle) for angle in angles], [math.sin(angle) for angle in angles])

    def identify(window):
        peak = max(map(abs, window))
        if peak <= 2:
            return 0
        if peak < 1000:
            return None
        energy = sum(value * value for value in window)
        for tone, (cosine, sine) in basis.items():
            real = sum(value * term for value, term in zip(window, cosine))
            imaginary = sum(value * term for value, term in zip(window, sine))
            if 2 * (real * real + imaginary * imaginary) >= 0.95 * WINDOW * energy:
                return tone
        return None

    labels = [identify(music[at:at + WINDOW]) for at in range(0, len(music) - WINDOW + 1, WINDOW)]
    groups = [(tone, len(list(windows))) for tone, windows in groupby(labels)]
    assert [tone for tone, _ in groups if tone is not None] == expected, groups
    runs, start = [], 0
    for index, (tone, count) in enumerate(groups):
        end = start + count * WINDOW
        if tone is None:
            # A short stop and restart can straddle two windows at an expected cue boundary.
            assert 0 < index < len(groups) - 1 and count <= 2, groups
        else:
            assert count >= 4, groups
            # Ignore transition windows at the ends, then check the loop sample by sample.
            stable = music[start + WINDOW:end - WINDOW]
            repeated = max(0, len(stable) - LOOP_FRAMES) if tone else 0
            peak = max((abs(stable[i] - stable[i + LOOP_FRAMES]) for i in range(repeated)), default=0)
            assert peak <= 2, (tone, repeated, peak, groups)
            runs.append({"tone_hz": tone, "start_frame": start, "frames": end - start,
                         "verified_loop_frames": repeated, "peak_loop_delta": peak})
        start = end
    result["wav"] = fact(mix.wav)
    result["tone_runs"] = runs
    return result
