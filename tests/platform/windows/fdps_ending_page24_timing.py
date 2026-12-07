"""Schedule ordinary page turns at the clock phase of the original WIN29 witness."""

import re
import time
from typing import NamedTuple


FIELD_TICK_NS = 40_000_603
VGA_RETRACE_NS = 800 * 449 * 10**9 // 25_175_000
TITLE_TIMER = r"^FDPS title timer tick=(\d+) time_ns=(\d+) counter=(\d+)/(\d+)$"
DIALOGUE_PAGE = re.compile(r"^FDPS opening dialogue ", re.MULTILINE)
MAP_COPY = re.compile(
    r"^FDPS dialogue map frame=0 clock=\d+ actors=\d+->(\d+) actor_clock=\d+->(\d+) ready_us=\d+\n"
    r"FDPS dialogue raster .*? copy=(\d+)", re.MULTILINE)


class Draw(NamedTuple):
    copy: int
    gait: int
    clock: int


def game_tick(origin, instant):
    return (instant - origin) // FIELD_TICK_NS


def actor_phase(origin, draw, start, cursor_ns=0):
    # sub_2CDA0 first reads the shadows, then completes the sprite pass.
    shadow = game_tick(origin, start + 27_493_000 + cursor_ns)
    last = game_tick(origin, start + 30_664_000 + cursor_ns)
    return (draw.gait + (shadow != draw.clock) + (last != shadow)) % 16, last


def held_frames(origin, draw, first=0, stop=96):
    for frame in range(stop):
        if frame >= first:
            yield draw
        phase = actor_phase(origin, draw, draw.copy + 15_000)
        draw = Draw(draw.copy + 4 * VGA_RETRACE_NS, *phase)


def next_page(origin, draw, page):
    phase = actor_phase(origin, draw, draw.copy + 15_000)
    if page <= 20:
        # sub_1FF60 keeps the speaker and submits a blank panel before the new text.
        start = draw.copy + 3 * VGA_RETRACE_NS + (9_135_000 if page == 19 else 10_775_000)
        return Draw(draw.copy + 8 * VGA_RETRACE_NS, *actor_phase(origin, Draw(draw.copy, *phase), start))
    # WIN29 pages 21 and 22 close with sub_20820, then sub_20A70 opens seven panels.
    state = Draw(draw.copy + 22 * VGA_RETRACE_NS, *phase)
    for index, retraces in enumerate((3, 3, 3, 3, 4, 4, 4)):
        start = state.copy + (300_000 if index == 0 else 15_000)
        phase = actor_phase(origin, state, start, cursor_ns=100_000)
        state = Draw(state.copy + retraces * VGA_RETRACE_NS, *phase)
    start = state.copy + (14_315_000 if page == 21 else 13_495_000)
    return Draw(state.copy + 5 * VGA_RETRACE_NS, *actor_phase(origin, state, start))


def page24_draw(origin, previous):
    # sub_1FF60 submits the empty panel and writes the next page before the redraw.
    start = previous.copy + 3 * VGA_RETRACE_NS + 9_545_000
    # The cached WGC frame crosses the original tick between sprites 2 and 3.
    # These are their elapsed read times in the SDL raster for the same view.
    before = game_tick(origin, start + 29_390_000)
    after = game_tick(origin, start + 29_486_000)
    if before == after:
        return None
    blank = Draw(previous.copy + 3 * VGA_RETRACE_NS,
                 *actor_phase(origin, previous, previous.copy + 15_000))
    gait = (blank.gait + (before != blank.clock)) % 16
    return start if gait == 11 else None


def plan_page24(origin, page, current, completed, earliest):
    # Plan across the two preceding speaker changes. A single page's idle
    # cycle can miss the narrow original phase entirely before it times out.
    choices = {draw: draw.copy for draw in held_frames(origin, current, stop=96 - completed)
               if draw.copy >= earliest}
    for previous in range(page, 23):
        following = {}
        for draw, first_turn in choices.items():
            # Allow the WGC series to become ready before the page-24 input.
            for future in held_frames(origin, next_page(origin, draw, previous), first=16 if previous == 22 else 8):
                following.setdefault(future, first_turn)
        choices = following
    return min(((start, first_turn) for frame, first_turn in choices.items()
                if (start := page24_draw(origin, frame)) is not None), default=None)


def page_draws(text, page):
    pages = list(DIALOGUE_PAGE.finditer(text))
    assert len(pages) == page, (page, len(pages))
    return [Draw(copy, gait, clock) for gait, clock, copy in
            (map(int, row) for row in MAP_COPY.findall(text, pages[-1].start()))]


def turn_at_page24_phase(controls, log, page):
    deadline = time.monotonic() + 4
    with controls.pulse_session():
        while controls.process.poll() is None and time.monotonic() < deadline:
            text = log.read_text(encoding="utf-8")
            draws = page_draws(text, page)
            if len(draws) >= 3:
                break
            time.sleep(.005)
        else:
            raise AssertionError(f"Missing WIN29 page {page} draw clocks")
        tick, stamp, counter, frequency = map(int, re.search(TITLE_TIMER, text, re.MULTILINE).groups())
        origin = stamp - tick * FIELD_TICK_NS
        epoch = counter * 10**9 // frequency - stamp
        allowance = {19: 1_300_000_000, 23: 100_000_000}.get(page, 250_000_000)
        while True:
            earliest = time.perf_counter_ns() - epoch + allowance
            plan = plan_page24(origin, page, draws[-1], len(draws), earliest)
            assert plan, f"No normal page turn from WIN29 page {page} reaches the original witness phase"
            start, outgoing = plan
            send = epoch + outgoing - 10_000_000
            # 小像 CEL 的绘制耗时取决于姿势。发键前以最新完成的画面核对步态。
            time.sleep(max(0.0, (send - 26_000_000 - time.perf_counter_ns()) / 10**9))
            actual = page_draws(log.read_text(encoding="utf-8"), page)
            advanced = len(actual) - len(draws)
            assert advanced >= 0
            predicted = next(held_frames(origin, draws[-1], first=advanced, stop=advanced + 1))
            if actual[-1] == predicted:
                delay = (send - time.perf_counter_ns()) / 10**9
                assert 0 < delay < 6, (page, delay)
                time.sleep(delay)
                controls.key("ENTER", pulse_ms=6)
                return {"page": page, "outgoing_copy_ns": outgoing, "page24_draw_ns": start, "clock_origin_ns": origin}
            draws = actual
            allowance = 100_000_000
