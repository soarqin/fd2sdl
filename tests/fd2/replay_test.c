/* boot_intro_title_menu @0x1f894（原 title_action_menu）和正式 field_play 的离屏入口。 */
#include "replay.h"
#include "fd2/main.c"

/* 与 bios_wait 一样只替换宿主读钟和休眠。PIT 换算、帧截止点和输入泵照常执行。 */
static Uint64 now_ns;
Uint64 SDLCALL fd_replay_ticks_ns(void) { return now_ns; }
Uint64 SDLCALL fd_replay_ticks(void) { return SDL_NS_TO_MS(now_ns); }
void SDLCALL fd_replay_delay(Uint32 ms) { now_ns += SDL_MS_TO_NS(ms); }
void SDLCALL fd_replay_delay_ns(Uint64 ns) { now_ns += ns; }

int main(int argc, char **argv) {
    if (argc < 4 || !getenv("FD2SDL_SAVE_PATH")) return 1;
    static fd2_vga vga;
    bool passed = false;
    SDL_Renderer *renderer = replay_open(argc - 3, argv + 3);
    fd2_settings_defaults();
    if (!renderer || !fd2_set_game_directory(argv[1])) goto done;
    fd2_bios_clock_reset(1, 0);
    if (fd2_vga_init(&vga, renderer, NULL) != 0 ||
        fd2_archive_open(&g_fdother, fd2_asset_path(FD2_FDOTHER)) != 0) goto cleanup;
    if (!strcmp(argv[2], "title")) {
        if (fd2_archive_open(&g_ani, fd2_asset_path(FD2_ANI)) != 0) goto cleanup;
        int count = title_menu_count(fd2_save_path());
        printf("title items %d\n", count);
        passed = boot_intro_title(&vga, NULL, NULL, 0, count) == FD2_TITLE_ACTION_HOST_QUIT;
    } else if (!strcmp(argv[2], "field") || !strcmp(argv[2], "physical") || !strcmp(argv[2], "continue")) {
        const bool physical = !strcmp(argv[2], "physical");
        const bool load_active = physical || !strcmp(argv[2], "continue");
        if (physical) replay_watch_last_action();
        vga.field_visual.actor_idle_tick = (uint32_t)fd2_bios_tick_signed_ns(SDL_GetTicksNS());
        passed = fd2_field_play_run(&vga, &g_fdother, 0, 0, NULL, NULL, fd2_save_path(), load_active)
            == FD2_FIELD_PLAY_RETURN_HOST_QUIT;
    }
cleanup:
    fd2_archive_close(&g_ani);
    fd2_archive_close(&g_fdother);
    fd2_vga_close(&vga);
    if (fd2_bios_clock_close() != 0) passed = false;
done:
    if (!passed) fprintf(stderr, "FD2 replay failed: %s\n", SDL_GetError());
    return replay_close() && passed ? 0 : 1;
}
