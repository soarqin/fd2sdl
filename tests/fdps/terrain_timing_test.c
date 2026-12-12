/* 覆盖原版 CD 状态查询错过 DAC 回扫、跨游戏时钟和后帧沿用色带。 */
#include "fdps/launcher.c"
#include <stdio.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FDPS terrain timing:%d: %s\n", __LINE__, #expr); \
    return 1; \
} } while (0)

int main(void) {
    static setup ui;
    for (Uint64 sample = 1; sample < 75; ++sample)
        CHECK(scene_cd_poll_delay(&ui, sample * 2 * FIELD_TICK_NS) == 0);
    CHECK(ui.field.clock.cd_observed_count == 74);
    CHECK(scene_cd_poll_delay(&ui, (Uint64)149 * FIELD_TICK_NS) == 0 && ui.field.clock.cd_observed_count == 0);

    const Uint64 retrace_period = 800u * 449u * SDL_NS_PER_SECOND / 25175000u;
    const Uint64 first = 4 * retrace_period;
    const Uint64 next = first + retrace_period;
    const Uint64 ready = next + retrace_period;
    ui.field.clock = (fdps_game_clock){.last_tick_ns = first + SDL_MS_TO_NS(8) - FIELD_TICK_NS, .ticks = 2869,
        .retrace_origin_ns = first, .cd_observed_tick = 2868, .cd_observed_count = 74};
    ui.original_program.terrain[23] = (fdps_terrain_colors){.first = 240, .count = 11};
    ui.terrain_palette.clock = 2868;

    CHECK(prepare_world_copy(&ui, &ui.field.view, 23, true, first) < next);
    CHECK(ui.terrain_palette.clock == 2869 && ui.terrain_palette.phase == 1 && ui.field.clock.cd_observed_count == 0);

    ui.scene_track = 2;
    ui.field.clock.cd_observed_tick = 2868;
    ui.field.clock.cd_observed_count = 74;
    CHECK(scene_cd_poll_delay(&ui, ui.field.clock.last_tick_ns - 1) == 0 && ui.field.clock.cd_observed_count == 74);
    ui.terrain_palette = (fdps_terrain_clock){.clock = 2868};
    const Uint64 copy = prepare_world_copy(&ui, &ui.field.view, 23, true, first);
    CHECK(copy >= next && copy < ready && ui.field.clock.cd_observed_count == 0);
    CHECK(ui.terrain_palette.clock == 2870 && ui.terrain_palette.phase == 1);
    CHECK(prepare_world_copy(&ui, &ui.field.view, 23, true, ready) > ready);
    CHECK(ui.terrain_palette.clock == 2870 && ui.terrain_palette.phase == 1 && ui.field.clock.cd_observed_count == 1);
    CHECK(scene_cd_poll_delay(&ui, ready) == 0 && ui.field.clock.cd_observed_count == 1);

    ui.field.clock.cd_observed_tick = 2868;
    ui.field.clock.cd_observed_count = 74;
    const Uint64 tick_boundary = first + SDL_MS_TO_NS(8);
    CHECK(scene_cd_poll_delay(&ui, tick_boundary - SDL_US_TO_NS(20)) != 0);
    CHECK(scene_cd_poll_delay(&ui, tick_boundary) == 0 && ui.field.clock.cd_observed_count == 0);

    /* 首战读档实测：底图在 87 刻，186 刻进入光标循环，187 刻换色。 */
    const Uint64 fade_end = (Uint64)186 * FIELD_TICK_NS;
    ui.field.clock = (fdps_game_clock){.cd_observed_tick = 87, .cd_observed_count = 1};
    schedule_resume_cursor(&ui, fade_end);
    CHECK(ui.field.cursor_draw_ns == fade_end + SDL_US_TO_NS(4567u));
    CHECK(ui.field.clock.cd_observed_tick == 186 && ui.field.clock.cd_observed_count == 2);
    CHECK(scene_cd_poll_delay(&ui, ui.field.cursor_draw_ns) == 0 && ui.field.clock.cd_observed_count == 2);
    CHECK(scene_cd_poll_delay(&ui, fade_end + FIELD_TICK_NS) == 0 && ui.field.clock.cd_observed_count == 3);
    ui.field.clock = (fdps_game_clock){.cd_observed_tick = 87, .cd_observed_count = 74};
    schedule_resume_cursor(&ui, fade_end);
    CHECK(ui.field.cursor_draw_ns == fade_end + SDL_US_TO_NS(4567u + 43u));
    CHECK(ui.field.clock.cd_observed_count == 0);
    return 0;
}
