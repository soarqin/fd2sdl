/* 通过桌面事件入口验证设备重置后仍能提交当前原版索引帧、战斗纹理和宿主字体。 */
#include "fdps/launcher.c"
#include <stdio.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "FDPS render reset:%d: %s (%s)\n", __LINE__, #expr, SDL_GetError()); \
    goto done; \
} } while (0)

static bool frame_checksum(setup *ui, SDL_Surface *surface, Uint32 *checksum) {
    fd_vga_core *view = &ui->opening->view;
    fd_vga_core_upload(view);
    const SDL_FRect duel = {0, 0, VGA_W / 2, VGA_H};
    if (fd_vga_core_output_error(view) || !SDL_RenderTexture(ui->renderer, ui->phase->texture, NULL, &duel))
        return false;
    fd_setup_text(ui->renderer, ui->font, VGA_W / 2 + 8, 32, 80, 1, ink, "FDPS");
    if (!SDL_RenderPresent(ui->renderer)) return false;
    *checksum = SDL_crc32(0, surface->pixels, (size_t)surface->pitch * surface->h);
    return true;
}

int main(void) {
    static setup ui;
    static scene_phase phase;
    static original_opening opening;
    fdps_settings settings;
    SDL_Surface *surface = NULL;
    Uint32 first, second, actual;
    int status = 1;

    CHECK(SDL_Init(SDL_INIT_VIDEO));
    ui.window = SDL_CreateWindow("FDPS render reset", VGA_W, VGA_H, SDL_WINDOW_HIDDEN);
    CHECK(ui.window);
    SDL_Event reset = {.render = {.type = SDL_EVENT_RENDER_DEVICE_RESET, .windowID = SDL_GetWindowID(ui.window)}};
    surface = SDL_CreateSurface(VGA_W, VGA_H, SDL_PIXELFORMAT_RGBA32);
    CHECK(surface && (ui.renderer = SDL_CreateSoftwareRenderer(surface)));
    CHECK(fdps_settings_read(&settings, ""));
    ui.settings = &settings;
    CHECK((ui.font = fd_setup_font(ui.renderer)));
    ui.opening = &opening;
    ui.phase = &phase;
    CHECK(fd_vga_core_init(&opening.view, ui.renderer, NULL, pixel_filter(&settings)) == 0);
    uint8_t palette[VGA_PALETTE_SIZE] = {0};
    palette[3] = palette[8] = 63;
    fd_vga_core_set_palette(&opening.view, palette);
    fd_vga_core_clear(&opening.view, 1);
    phase.colors[1][1] = phase.colors[1][3] = 255;
    SDL_memset(phase.pixels, 1, sizeof(phase.pixels));
    phase.texture = create_scene_texture(&ui, SDL_TEXTUREACCESS_STREAMING, VGA_W, VGA_H);
    CHECK(phase.texture && upload_indexed_texture(phase.texture, phase.pixels, phase.colors, VGA_W, VGA_H));

    CHECK(frame_checksum(&ui, surface, &first));
    CHECK(SDL_SetTextureAlphaMod(ui.font, 0) && SDL_SetTextureColorMod(phase.texture, 0, 0, 0) &&
          SDL_SetTextureColorMod(opening.view.texture, 0, 0, 0));
    CHECK(frame_checksum(&ui, surface, &actual) && actual != first);
    CHECK(handle_event(&ui, &reset) && !ui.done && frame_checksum(&ui, surface, &actual) && actual == first);
    fd_vga_core_clear(&opening.view, 2);
    CHECK(frame_checksum(&ui, surface, &second) && second != first);
    CHECK(handle_event(&ui, &reset) && !ui.done && frame_checksum(&ui, surface, &actual) && actual == second);
    status = 0;
done:
    fd_vga_core_close(&opening.view);
    SDL_DestroyTexture(phase.texture);
    SDL_DestroyTexture(ui.font);
    SDL_DestroyRenderer(ui.renderer);
    SDL_DestroySurface(surface);
    SDL_DestroyWindow(ui.window);
    SDL_Quit();
    return status;
}
