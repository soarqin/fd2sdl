/* FD2 的显示与输入适配，保留 field_movement_tick_edge_wait @0x13460（原 sub_13460）。 */
#include "pacing.h"
#include "vga.h"
#include "settings.h"
#include "common/clock/bios_clock.h"
#include <string.h>

static void poll_host_events(void) {
    fd2_input_poll_host_events(NULL);
}

static void sample_input(void *input) {
    fd2_input_begin_frame(input);
}

static const fd_vga_events input_events = {
    poll_host_events, fd2_input_host_quit_requested, sample_input
};

static SDL_ScaleMode display_filter(void) {
    return fd_display_pixel_filter(fd2_get_settings()->filter);
}

#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
#include "platform/mobile/display.h"
static void refresh_mobile_display(void *owner, bool reset) {
    fd2_vga *vga = owner;
    if (reset && !fd_vga_core_reset_texture(&vga->video, display_filter())) return;
    fd2_vga_upload_current_frame(vga);
    int error = fd2_vga_output_error(vga);
    if (error) SDL_Log("Cannot restore game display (%d): %s", error, SDL_GetError());
}
#endif

int fd2_vga_init(fd2_vga *vga, SDL_Renderer *ren, fd2_glsl *shader) {
    memset(vga, 0, sizeof(*vga));
    fd2_input_init(&vga->input);
    fd2_input_connect_gamepad(&vga->input);
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
    vga->input.refresh_display = refresh_mobile_display;
    vga->input.display_owner = vga;
    SDL_AddEventWatch(fd2_mobile_foreground, NULL);
#endif
    if (fd_vga_core_init(&vga->video, ren, shader, display_filter()) != 0) {
        fd2_vga_close(vga);
        return -1;
    }
    vga->field_page = fd2_field_page_create();
    if (!vga->field_page) {
        fd2_vga_close(vga);
        return -1;
    }
    return 0;
}

void fd2_vga_clear(fd2_vga *vga, uint8_t fill) {
    fd_vga_core_clear(&vga->video, fill);
}

void fd2_vga_set_palette(fd2_vga *vga, const uint8_t pal6[VGA_PALETTE_SIZE]) {
    fd_vga_core_set_palette(&vga->video, pal6);
}

void fd2_vga_set_brightness(fd2_vga *vga, int brightness) {
    if (brightness < 0) brightness = 0;
    if (brightness > 0x40) brightness = 0x40;
    (void)fd2_vga_palette_subtract(vga, 0, 255, brightness);
}

int fd2_vga_palette_add(fd2_vga *vga, int first, int last, int32_t raw_add) {
    return fd_vga_core_palette_add(vga ? &vga->video : NULL, first, last, raw_add);
}

int fd2_vga_palette_subtract(fd2_vga *vga, int first, int last, int32_t darkness) {
    return fd_vga_core_palette_subtract(vga ? &vga->video : NULL, first, last, darkness);
}

void fd2_vga_palette_fade_to(fd2_vga *vga, int start, int steps,
                            uint8_t r, uint8_t g, uint8_t b) {
    fd_vga_core_palette_fade_to(&vga->video, start, steps, r, g, b);
}

int32_t fd2_vga_bios_tick_elapsed(uint16_t start, uint16_t now) {
    return fd_vga_core_bios_tick_elapsed(start, now);
}

void fd2_vga_upload_current_frame(fd2_vga *vga) {
    fd_vga_core_upload(vga ? &vga->video : NULL);
}

int fd2_vga_output_error(const fd2_vga *vga) {
    return fd_vga_core_output_error(vga ? &vga->video : NULL);
}

int fd2_vga_observe_checked(const fd2_vga *vga, uint64_t now, uint64_t *actual) {
    return vga ? fd_vga_core_observe_checked(&vga->video, now, actual) : -1;
}

int fd2_vga_present(fd2_vga *vga) {
    return vga ? fd_vga_core_present(&vga->video, &input_events, &vga->input) : -1;
}

int fd2_vga_wait_frame_deadline(fd2_vga *vga) {
    return vga ? fd_vga_core_wait_frame_deadline(&vga->video, &input_events) : -1;
}

int fd2_vga_present_timed(fd2_vga *vga, uint32_t frame_ms) {
    return vga ? fd_vga_core_present_timed(&vga->video, &input_events, &vga->input, frame_ms) : -1;
}

/* 无 VGA 入口供独立时钟诊断，正式游戏使用下面的显式输出对象。 */
int fd2_delay_ms(uint32_t ms) {
    return fd_vga_core_delay_ms(NULL, &input_events, ms);
}

int fd2_wait_ticks(uint32_t ticks) {
    return fd_vga_core_wait_ticks(NULL, &input_events, ticks);
}

int fd2_vga_delay_ms(fd2_vga *vga, uint32_t ms) {
    return vga ? fd_vga_core_delay_ms(&vga->video, &input_events, ms) : -1;
}

int fd2_vga_wait_ticks(fd2_vga *vga, uint32_t ticks) {
    return vga ? fd_vga_core_wait_ticks(&vga->video, &input_events, ticks) : -1;
}

int fd2_vga_wait_movement_tick(fd2_vga *vga) {
    if (vga && fd2_get_settings()->animation_speed != 100) {
        if (fd2_animation_wait_ticks(vga, 1) < 0) return -1;
        return fd2_input_take_quit(&vga->input) ? 1 : 0;
    }
    if (!vga || fd2_bios_clock_error() < 0 || fd2_vga_output_error(vga) < 0) return -1;
    for (;;) {
        fd2_input_poll_host_events(NULL);
        if (fd2_input_take_quit(&vga->input)) return 1;
        uint64_t now = SDL_GetTicksNS(), actual;
        if (fd2_vga_observe_checked(vga, now, &actual) < 0) return -1;
        if (fd2_bios_tick_signed_ns(actual) != vga->movement_tick) break;
        uint64_t deadline = fd2_bios_clock_deadline_ns(now, 1);
        if (deadline == UINT64_MAX || fd_vga_core_delay_until(&vga->video, &input_events, deadline) < 0) return -1;
    }
    uint64_t actual;
    if (fd2_vga_observe_checked(vga, SDL_GetTicksNS(), &actual) < 0) return -1;
    vga->movement_tick = fd2_bios_tick_signed_ns(actual);
    return 0;
}

int fd2_input_check(fd2_vga *vga) {
    /* 对应 10620，只观察同一输入队列。 */
    return vga && fd2_input_has_any_key(&vga->input);
}

void fd2_vga_close(fd2_vga *vga) {
    if (!vga) return;
#if defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
    SDL_RemoveEventWatch(fd2_mobile_foreground, NULL);
#endif
    fd2_input_close(&vga->input);
    fd2_field_page_destroy(vga->field_page);
    vga->field_page = NULL;
#ifdef FD2_DESKTOP_GLSL
    fd2_glsl_close(vga->video.shader);
#endif
    fd_vga_core_close(&vga->video);
}
