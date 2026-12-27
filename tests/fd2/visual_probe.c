/* 0x1297d、0x11eee 的时钟门及 0x4e016、0x4e0a2 的两种 LUT 写入。
 * 输入由 verify_fd2_domains.py 同时交给原版和实际工作页。 */
#include "common/clock/bios_clock.h"
#include "field_page.h"
#include "field_visual_state.h"
#include <inttypes.h>
#include <stdio.h>

static int clocks(unsigned kind) {
    unsigned tick;
    int override;
    fd2_field_visual_state state;
    if (scanf("%u%d%" SCNu32 "%" SCNu32 "%" SCNu32 "%" SCNu32 "%" SCNu32 "%" SCNu32 "%" SCNu32,
              &tick, &override, &state.actor_idle_phase, &state.actor_idle_tick, &state.cursor_phase,
              &state.terrain_phase, &state.terrain_tick, &state.range_phase, &state.range_tick) != 9 ||
        tick > UINT16_MAX) return 1;
    fd2_bios_clock_reset(tick, 0);
    if ((kind ? fd2_field_visual_tiles_step(&state, 0, override) : fd2_field_visual_actor_step(&state, 0)) < 0)
        return 1;
    printf("%" PRIu32 " %" PRIu32 " %" PRIu32 " %" PRIu32 " %" PRIu32 " %" PRIu32 " %" PRIu32 "\n",
           state.actor_idle_phase, state.actor_idle_tick, state.cursor_phase, state.terrain_phase,
           state.terrain_tick, state.range_phase, state.range_tick);
    return 0;
}

static int read_bytes(uint8_t *buffer, size_t length) {
    for (size_t i = 0; i < length; ++i) {
        unsigned value;
        if (scanf("%u", &value) != 1 || value > 255) return 1;
        buffer[i] = (uint8_t)value;
    }
    return 0;
}

static int pixels(unsigned kind) {
    uint8_t source[24*24*2], lut[256], tile[24*24];
    unsigned length;
    if (scanf("%u", &length) != 1 || length > sizeof(source) || read_bytes(source, length) ||
        read_bytes(lut, sizeof(lut)) || read_bytes(tile, sizeof(tile))) return 1;
    fd2_field_page *page = fd2_field_page_create();
    if (!page) return 1;
    int error = fd2_field_page_write(page, 0, 0, 24, 24, tile, sizeof(tile), 24) ||
        (kind ? fd2_field_page_blit_rle(page, 0, 0, 24, 24, source, length, lut)
              : fd2_field_page_blit_base_lut_24(page, 0, 0, source, length, lut)) ||
        fd2_field_page_read(page, 0, 0, 24, 24, tile, sizeof(tile), 24);
    fd2_field_page_destroy(page);
    if (error) return 1;
    for (size_t i = 0; i < sizeof(tile); ++i) printf("%u%c", (unsigned)tile[i], i+1 == sizeof(tile) ? '\n' : ' ');
    return 0;
}

int main(void) {
    unsigned mode;
    while (scanf("%u", &mode) == 1)
        if (mode > 3 || (mode < 2 ? clocks(mode) : pixels(mode-2))) return 1;
    return !feof(stdin) || fflush(stdout) || ferror(stdout);
}
