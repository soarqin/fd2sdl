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
    if (!strcmp(argv[2], "first-save")) {
        /* title_action_dispatch @0x25ebb 的 START 路径经序章将同一名册交给首战。 */
        fd2_field_play_context context;
        fd2_field_handoff handoff;
        fd2_field_play_context_init(&context, NULL);
        if (fd2_archive_open(&g_ani, fd2_asset_path(FD2_ANI)) != 0 ||
            title_menu_count(fd2_save_path()) != 1 ||
            boot_intro_title(&vga, NULL, NULL, 0, 1) != FD2_TITLE_ACTION_NEW_GAME ||
            fd2_scene_palette_fade(&vga, 0, 0) != FD2_SCENE_RESULT_OK) goto cleanup;
        replay_watch_scene();
        if (play_app_prologue(&vga, &g_fdother, NULL, NULL, 0, &handoff, &context) != FD2_SCENE_RESULT_OK ||
            !handoff.valid || SDL_GetPathInfo(fd2_save_path(), NULL)) goto cleanup;
        passed = fd2_field_play_run_context(&vga, &g_fdother, 0, 0, &handoff, NULL, fd2_save_path(), 0, &context)
            == FD2_FIELD_PLAY_RETURN_HOST_QUIT;
    } else if (!strcmp(argv[2], "title") || !strcmp(argv[2], "intro")) {
        if (fd2_archive_open(&g_ani, fd2_asset_path(FD2_ANI)) != 0) goto cleanup;
        int count = title_menu_count(fd2_save_path());
        printf("title items %d\n", count);
        const bool intro = !strcmp(argv[2], "intro");
        if (intro && !replay_watch_frames(true)) goto cleanup;
        const fd2_title_action result = boot_intro_title(&vga, NULL, NULL, intro, count);
        if (intro && result == FD2_TITLE_ACTION_CONTINUE) {
            passed = fd2_field_play_run(&vga, &g_fdother, 0, 0, NULL, NULL, fd2_save_path(), 1)
                     == FD2_FIELD_PLAY_RETURN_HOST_QUIT;
        } else passed = !intro && result == FD2_TITLE_ACTION_HOST_QUIT;
    } else if (!strcmp(argv[2], "title-back")) {
        fd2_field_play_context context;
        fd2_field_play_context_init(&context, NULL);
        if (fd2_archive_open(&g_ani, fd2_asset_path(FD2_ANI)) != 0 ||
            fd2_field_prepare_load_title(&vga, &g_fdother, &context, fd2_save_path(), NULL)
                != FD2_FIELD_PREPARE_TITLE || context.has_preparation) goto cleanup;
        passed = boot_intro_title(&vga, NULL, NULL, 0, title_menu_count(fd2_save_path()))
            == FD2_TITLE_ACTION_HOST_QUIT;
    } else if (!strcmp(argv[2], "first-hotel")) {
        /* field_manual_slot_save @0x2968d（原 sub_2968D）。用过关名册进入准备期，保留空档状态。 */
        fd2_field_play_context context;
        fd2_field_play_context_init(&context, NULL);
        fd2_save_manual_slot slot;
        FILE *fp = fopen("town.bin", "rb");
        if (!fp) goto cleanup;
        const bool valid = fread(&slot, sizeof(slot), 1, fp) == 1 && fgetc(fp) == EOF && !ferror(fp);
        fclose(fp);
        if (!valid || SDL_GetPathInfo(fd2_save_path(), NULL) ||
            fd2_save_manual_slot_decode(&slot, &context.preparation) != 0 ||
            context.preparation.stage_id != 1 || !context.preparation.unit_count) goto cleanup;
        const uint8_t *palette = res_load_palette(0);
        if (!palette) goto cleanup;
        fd2_vga_set_palette(&vga, palette);
        context.has_preparation = 1;
        passed = fd2_field_prepare_run(&vga, &g_fdother, &context, fd2_save_path(), NULL)
                     == FD2_FIELD_PREPARE_HOST_QUIT &&
                 !memcmp(slot.unit_area, context.preparation.unit_area, sizeof(slot.unit_area));
    } else if (!strcmp(argv[2], "prepare") || !strcmp(argv[2], "prepare-quit") || !strcmp(argv[2], "deploy")) {
        fd2_field_play_context context;
        fd2_field_play_context_init(&context, NULL);
        /* title_action_dispatch @0x260de..0x26112 与 main.c 的标题读档入口一致。 */
        vga.info_panel_suppressed = 1;
        if (fd2_field_prepare_load_title(&vga, &g_fdother, &context, fd2_save_path(), NULL)
            != FD2_FIELD_PREPARE_DEPART) goto cleanup;
        fd2_field_prepare_result result = fd2_field_prepare_run(&vga, &g_fdother, &context, fd2_save_path(), NULL);
        if (!strcmp(argv[2], "deploy")) {
            if (result != FD2_FIELD_PREPARE_DEPART || !context.has_preparation) goto cleanup;
            replay_watch_scene();
            passed = fd2_field_play_run_context(&vga, &g_fdother, context.preparation.stage_id, 0,
                                                NULL, NULL, fd2_save_path(), 0, &context)
                     == FD2_FIELD_PLAY_RETURN_HOST_QUIT;
        } else passed = !strcmp(argv[2], "prepare-quit") ?
            result == FD2_FIELD_PREPARE_LEAVE_GAME && replay_game_exited() : result == FD2_FIELD_PREPARE_HOST_QUIT;
        if (passed && context.preparation.unit_count)
            passed = SDL_SaveFile("party.bin", context.preparation.unit_area, context.preparation.unit_count * 80u);
    } else if (!strcmp(argv[2], "victory") || !strcmp(argv[2], "handoff") ||
               !strcmp(argv[2], "victory-quit") || !strcmp(argv[2], "credits")) {
        fd2_field_play_context context;
        fd2_field_play_context_init(&context, NULL);
        replay_watch_scene();
        if (!strcmp(argv[2], "credits") && !replay_watch_frames(false)) goto cleanup;
        vga.field_visual.actor_idle_tick = (uint32_t)fd2_bios_tick_signed_ns(SDL_GetTicksNS());
        fd2_field_play_result result = fd2_field_play_run_context(
            &vga, &g_fdother, 0, 0, NULL, NULL, fd2_save_path(), 1, &context);
        const fd2_save_manual_state *state = &context.preparation;
        printf("settlement %d %d %u %u %u\n", result, context.has_preparation, (unsigned)state->stage_id,
               (unsigned)state->unit_count, (unsigned)state->gold_or_flags);
        if (!SDL_SaveFile("party.bin", state->unit_area, state->unit_count * 80u)) goto cleanup;
        if (result == FD2_FIELD_PLAY_RETURN_VICTORY && context.has_preparation) {
            const fd2_field_prepare_result next =
                fd2_field_prepare_run(&vga, &g_fdother, &context, fd2_save_path(), NULL);
            if (!strcmp(argv[2], "victory-quit")) {
                /* main @0x25bf4 在 0x25e59 处理过关后旅馆返回的退出请求。 */
                passed = next == FD2_FIELD_PREPARE_LEAVE_GAME && replay_game_exited();
            } else if (!strcmp(argv[2], "handoff")) {
                /* main @0x25e2f 在准备期返回后按新关号调用出战脚本。保留同一名册和输入状态。 */
                if (next != FD2_FIELD_PREPARE_DEPART || !context.has_preparation ||
                    !SDL_SaveFile("deployed.bin", state->unit_area, state->unit_count * 80u)) goto cleanup;
                passed = fd2_field_play_run_context(&vga, &g_fdother, state->stage_id, 0, NULL, NULL,
                                                    fd2_save_path(), 0, &context) == FD2_FIELD_PLAY_RETURN_HOST_QUIT;
            } else passed = next == FD2_FIELD_PREPARE_HOST_QUIT;
        } else passed = result == FD2_FIELD_PLAY_RETURN_HOST_QUIT;
    } else if (!strcmp(argv[2], "leave")) {
        vga.field_visual.actor_idle_tick = (uint32_t)fd2_bios_tick_signed_ns(SDL_GetTicksNS());
        passed = fd2_field_play_run(&vga, &g_fdother, 0, 0, NULL, NULL, fd2_save_path(), 1)
                     == FD2_FIELD_PLAY_RETURN_LEAVE_GAME && replay_game_exited();
    } else if (!strcmp(argv[2], "field") || !strcmp(argv[2], "physical") || !strcmp(argv[2], "continue") ||
               !strcmp(argv[2], "field-story") || !strcmp(argv[2], "field-turn")) {
        const bool physical = !strcmp(argv[2], "physical");
        const bool story = !strcmp(argv[2], "field-story");
        const bool turn = !strcmp(argv[2], "field-turn");
        const bool load_active = physical || story || turn || !strcmp(argv[2], "continue");
        if (turn && !replay_watch_frames(false)) goto cleanup;
        if (story) replay_watch_scene();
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
