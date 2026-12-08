/* 通过桌面事件入口检查设备重置后的字体、战斗帧和当前对白页。 */
#include "fdps/launcher.c"
#include <stdio.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FDPS render reset:%d: %s (%s)\n", __LINE__, #expr, SDL_GetError()); \
    goto done; \
} } while (0)

static bool frame_checksum(setup *ui, SDL_Surface *surface, Uint32 *checksum) {
    const SDL_FRect dialogue = {0, 0, DIALOGUE_W, DIALOGUE_H}, phase = {0, DIALOGUE_H, VGA_W, VGA_H};
    if (!SDL_SetRenderDrawColor(ui->renderer, 0, 0, 0, 255) || !SDL_RenderClear(ui->renderer) ||
        !SDL_RenderTexture(ui->renderer, ui->dialogue.texture, NULL, &dialogue) ||
        !SDL_RenderTexture(ui->renderer, ui->phase->texture, NULL, &phase)) return false;
    fd_setup_text(ui->renderer, ui->font, VGA_W + 10, DIALOGUE_H, 80, 1, ink, "FDPS");
    if (!SDL_RenderPresent(ui->renderer)) return false;
    *checksum = SDL_crc32(0, surface->pixels, (size_t)surface->pitch * surface->h);
    return true;
}

int main(void) {
    static setup ui;
    static scene_phase phase;
    fdps_settings settings;
    uint16_t words[] = {1, FDPS_TEXT_PAGE, 2};
    uint8_t glyphs[3 * FD_GLYPH16_SIZE] = {0};
    SDL_Surface *surface = NULL;
    Uint32 first, second, actual;
    int status = 1;

    CHECK(SDL_Init(SDL_INIT_VIDEO));
    ui.window = SDL_CreateWindow("FDPS render reset", 320, 200, SDL_WINDOW_HIDDEN);
    CHECK(ui.window);
    SDL_Event reset = {.render = {.type = SDL_EVENT_RENDER_DEVICE_RESET, .windowID = SDL_GetWindowID(ui.window)}};
    surface = SDL_CreateSurface(DIALOGUE_W, DIALOGUE_H + VGA_H, SDL_PIXELFORMAT_RGBA32);
    CHECK(surface && (ui.renderer = SDL_CreateSoftwareRenderer(surface)));
    CHECK(fdps_settings_read(&settings, ""));
    ui.settings = &settings;
    CHECK((ui.font = fd_setup_font(ui.renderer)));
    ui.phase = &phase;
    phase.colors[1][1] = phase.colors[1][3] = 255;
    SDL_memset(phase.pixels, 1, sizeof(phase.pixels));
    phase.texture = create_scene_texture(&ui, SDL_TEXTUREACCESS_STREAMING, VGA_W, VGA_H);
    CHECK(phase.texture && upload_indexed_texture(phase.texture, phase.pixels, phase.colors, VGA_W, VGA_H));

    SDL_memset(glyphs + FD_GLYPH16_SIZE, 0xf0, FD_GLYPH16_SIZE);
    SDL_memset(glyphs + 2 * FD_GLYPH16_SIZE, 0x55, FD_GLYPH16_SIZE);
    ui.dialogue.font = glyphs;
    ui.dialogue.text.runs[0] = (fdps_text_run){words, SDL_arraysize(words)};
    ui.dialogue.next = fdps_text_dialogue_next(&ui.dialogue.text, &ui.dialogue.cursor);
    ui.dialogue.texture = create_scene_texture(&ui, SDL_TEXTUREACCESS_STREAMING, DIALOGUE_W, DIALOGUE_H);
    CHECK(ui.dialogue.texture && upload_dialogue_page(&ui.dialogue));
    CHECK(frame_checksum(&ui, surface, &first));
    CHECK(SDL_SetTextureAlphaMod(ui.font, 0) && SDL_SetTextureColorMod(phase.texture, 0, 0, 0) &&
          SDL_SetTextureColorMod(ui.dialogue.texture, 0, 0, 0));
    CHECK(frame_checksum(&ui, surface, &actual) && actual != first);
    CHECK(handle_event(&ui, &reset) && !ui.done && frame_checksum(&ui, surface, &actual) && actual == first);
    CHECK(ui.dialogue.next.word == 2 && upload_dialogue_page(&ui.dialogue));
    CHECK(frame_checksum(&ui, surface, &second) && second != first);
    CHECK(handle_event(&ui, &reset) && !ui.done && frame_checksum(&ui, surface, &actual) && actual == second);
    CHECK(ui.dialogue.next.word == FDPS_TEXT_END);
    status = 0;
done:
    SDL_DestroyRenderer(ui.renderer);
    SDL_DestroySurface(surface);
    SDL_DestroyWindow(ui.window);
    SDL_Quit();
    return status;
}
