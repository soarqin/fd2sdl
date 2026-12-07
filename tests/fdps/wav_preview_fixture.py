"""A deterministic WAV bank and PCM checks for desktop audio tests."""
from array import array
from itertools import groupby
import sys
import wave

from disc_fixture import vfs, wave_clip


WAV_SECONDS = 12


def effect_entries(value):
    return {"BASEWAV.VFS": vfs({"BEEP.WAV": wave_clip(value, 11025 * WAV_SECONDS)})}


def check_wav_preview_pcm(mix, receipt):
    with wave.open(str(mix.wav), "rb") as pcm:
        assert (pcm.getnchannels(), pcm.getsampwidth(), pcm.getframerate()) == (2, 2, 48000)
        samples = array("h", pcm.readframes(pcm.getnframes()))
    if sys.byteorder != "little":
        samples.byteswap()
    assert len(samples) == 2 * receipt["summary"]["frames"]
    assert samples[::2] == samples[1::2], "preview WAV output must be identical in both channels"
    runs = [(value, sum(1 for _ in run)) for value, run in groupby(samples[::2])]
    assert [value for value, _ in runs] == [0, 8192, 0, -16384, -12288, 0], repr(runs[:20])
    assert all(frames >= 128 for _, frames in runs), runs
    clip_frames = 48000 * WAV_SECONDS
    assert runs[1][1] < clip_frames and runs[3][1] + runs[4][1] < clip_frames, runs
    return runs
