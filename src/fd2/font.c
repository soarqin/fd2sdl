/* 炎龙骑士团 2 SDL3 重写 - FDTXT 字模渲染
 * 逆向依据：text_dialog_render_tokens @0x15f84（原登记 FUN_000136cc）与
 * font_glyph_blit_16x16 @0x4ed7a（原登记 FUN_0004c4c2）。
 */

#include "font.h"
#include "common/font/glyph16.h"

#include <string.h>

int fd2_font_open_fdother(fd2_font *font, const fd2_archive *fdother, size_t entry_idx) {
    memset(font, 0, sizeof(*font));
    if (!fdother) return -1;

    const uint8_t *data;
    size_t size;
    if (fd2_archive_get(fdother, entry_idx, &data, &size) != 0) return -1;
    if (size < FD_GLYPH16_SIZE || (size % FD_GLYPH16_SIZE) != 0) return -1;

    font->glyphs = data;
    font->size = size;
    font->glyph_count = size / FD_GLYPH16_SIZE;
    return 0;
}

static int draw_glyph(const fd_glyph16_target *target, const fd2_font *font,
                     uint32_t glyph_idx, uint8_t fg, uint8_t shadow, int bg) {
    if (bg >= 0 && fd_glyph16_clear(target, (uint8_t)bg) != 0) return -1;
    /* 4edeb/4edf0：按原 DWORD 判断空白，再以低 32 位计算偏移。 */
    if (glyph_idx == 10u) return 0;
    uint32_t offset = glyph_idx << 5;
    if (!font || !font->glyphs || offset >= font->size) return -1;
    return fd_glyph16_draw(target, font->glyphs + offset, font->size - offset, fg, shadow);
}

void fd2_font_draw_glyph(fd2_vga *vga, const fd2_font *font,
                         uint16_t glyph_idx, int x, int y,
                         uint8_t fg, uint8_t shadow, int bg) {
    if (!vga || !font || !font->glyphs || glyph_idx >= font->glyph_count) return;
    fd_glyph16_target target = {
        .pixels = vga->video.framebuffer, .size = sizeof(vga->video.framebuffer),
        .stride = VGA_STRIDE, .x = x, .y = y, .width = VGA_W, .height = VGA_H,
    };
    (void)draw_glyph(&target, font, glyph_idx, fg, shadow, bg);
}

int fd2_font_draw_glyph_linear(uint8_t *pixels, size_t size, const fd2_font *font,
                              uint32_t glyph_idx, int64_t offset, uint32_t stride,
                              uint8_t fg, uint8_t shadow, uint8_t background) {
    if (!pixels || !size) return -1;
    fd_glyph16_target target = {
        .pixels = pixels, .size = size, .offset = offset, .stride = (uint16_t)stride,
    };
    return draw_glyph(&target, font, glyph_idx, fg, shadow, background ? background : -1);
}
