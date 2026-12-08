#include "common/video/vga_core.h"

#include <stdio.h>
#include <string.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "vga_core:%d: %s (%s)\n", __LINE__, #expr, SDL_GetError()); goto done; \
} } while (0)

int main(void) {
    static uint32_t output[VGA_H][VGA_W + 4];
    fd_vga_core core = {0}, failed = {0};
    SDL_Surface *surface = NULL;
    SDL_Renderer *renderer = NULL;
    int result = 1;
    CHECK(fd_vga_core_init(&failed, NULL, NULL, SDL_SCALEMODE_NEAREST) < 0);
    fd_vga_core_upload(&failed);
    CHECK(fd_vga_core_output_error(&failed) == FD_VGA_OUTPUT_CREATE && !failed.texture);

    memset(output, 0x7e, sizeof(output));
    surface = SDL_CreateSurfaceFrom(VGA_W, VGA_H, SDL_PIXELFORMAT_ARGB8888, output, sizeof(output[0]));
    CHECK(surface);
    renderer = SDL_CreateSoftwareRenderer(surface);
    CHECK(renderer && fd_vga_core_init(&core, renderer, NULL, SDL_SCALEMODE_NEAREST) == 0);

    const uint8_t palette[VGA_PALETTE_SIZE] = {0, 0, 0, 63, 16, 1, 2, 4, 8};
    fd_vga_core_set_palette(&core, palette);
    CHECK(fd_vga_core_palette_subtract(&core, 1, 1, 2) == 0);
    CHECK(fd_vga_core_palette_add(&core, 2, 2, 1) == 0);
    CHECK(!memcmp(core.palette, palette, sizeof(palette)));
    core.palette[7] = 64;
    CHECK(fd_vga_core_palette_add(&core, 1, 2, 2) < 0);
    CHECK(core.dac[3] == 247 && core.dac[6] == 12);

    /* 边界值保护与共享显示配置映射。 */
    fd_vga_core_palette_fade_to(NULL, 0, 20, 0, 0, 0);
    core.palette[7] = 4;
    fd_vga_core_palette_fade_to(&core, -5, 100, 0, 0, 0);
    CHECK(core.dac[3] == 255);
    fd_vga_core_palette_fade_to(&core, 0, -10, 63, 0, 0);
    CHECK(core.dac[0] == 255 && core.dac[1] == 0);
    fd_vga_core_set_palette(&core, palette);
    CHECK(fd_vga_core_palette_subtract(&core, 1, 1, 2) == 0);
    CHECK(fd_vga_core_palette_add(&core, 2, 2, 1) == 0);
    CHECK(fd_display_logical_height(0) == VGA_H && fd_display_logical_height(1) == 240);
    CHECK(fd_display_scale_mode(0) == SDL_LOGICAL_PRESENTATION_INTEGER_SCALE &&
          fd_display_scale_mode(1) == SDL_LOGICAL_PRESENTATION_LETTERBOX &&
          fd_display_scale_mode(2) == SDL_LOGICAL_PRESENTATION_STRETCH &&
          fd_display_scale_mode(99) == SDL_LOGICAL_PRESENTATION_INTEGER_SCALE);
    CHECK(fd_display_pixel_filter(0) == SDL_SCALEMODE_NEAREST &&
          fd_display_pixel_filter(1) == SDL_SCALEMODE_LINEAR &&
          fd_display_pixel_filter(2) == SDL_SCALEMODE_NEAREST);
    CHECK(!fd_display_shader_linear(0, "bilinear.glsl") &&
          fd_display_shader_linear(1, "other.glsl") &&
          fd_display_shader_linear(2, "shaders/bilinear.glsl") &&
          !fd_display_shader_linear(2, "shaders/crt.glsl"));

    fd_vga_core_clear(&core, 1);
    core.framebuffer[VGA_W * VGA_H - 1] = 2;
    fd_vga_core_upload(&core);
    CHECK(!fd_vga_core_output_error(&core));
    CHECK(output[0][0] == 0xfff73800u && output[1][0] == 0xfff73800u);
    CHECK(output[VGA_H - 1][VGA_W - 1] == 0xff0c1424u);
    CHECK(output[0][VGA_W] == 0x7e7e7e7eu && output[VGA_H - 1][VGA_W] == 0x7e7e7e7eu);

    SDL_ScaleMode filter;
    CHECK(fd_vga_core_reset_texture(&core, SDL_SCALEMODE_LINEAR));
    CHECK(SDL_GetTextureScaleMode(core.texture, &filter) && filter == SDL_SCALEMODE_LINEAR);
    fd_vga_core_upload(&core);
    CHECK(!fd_vga_core_output_error(&core) && output[VGA_H - 1][VGA_W - 1] == 0xff0c1424u);
    result = 0;
    puts("vga_core: indexed pixels, palette shifts, surface stride and texture reset passed");
done:
    fd_vga_core_close(&core);
    fd_vga_core_close(&failed);
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
    return result;
}
