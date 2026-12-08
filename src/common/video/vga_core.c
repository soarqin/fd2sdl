/* VGA 索引帧与调色。等待保留 bios_tick_delay @0x17aa9（原 FUN_000151f1）的读钟顺序。 */
#include "vga_core.h"
#include "common/clock/bios_clock.h"
#include "common/settings/options.h"
#include "palette.h"
#include <string.h>

int fd_display_logical_height(int aspect_4_3) {
    return aspect_4_3 ? 240 : VGA_H;
}

SDL_RendererLogicalPresentation fd_display_scale_mode(int scale_mode) {
    static const SDL_RendererLogicalPresentation modes[] = {
        SDL_LOGICAL_PRESENTATION_INTEGER_SCALE, SDL_LOGICAL_PRESENTATION_LETTERBOX,
        SDL_LOGICAL_PRESENTATION_STRETCH
    };
    return (unsigned)scale_mode < SDL_arraysize(modes) ? modes[scale_mode] : modes[0];
}

SDL_ScaleMode fd_display_pixel_filter(int filter) {
    return filter == FD_FILTER_LINEAR ? SDL_SCALEMODE_LINEAR : SDL_SCALEMODE_NEAREST;
}

bool fd_display_shader_linear(int filter, const char *shader_path) {
    /* cnc-ddraw 用着色器路径中的 bilinear.glsl 选择线性采样。 */
    return filter == FD_FILTER_LINEAR ||
           (filter == FD_FILTER_AUTO && shader_path && SDL_strstr(shader_path, "bilinear.glsl") != NULL);
}

static bool create_texture(fd_vga_core *core, SDL_ScaleMode filter) {
    core->texture = SDL_CreateTexture(core->renderer, SDL_PIXELFORMAT_ARGB8888,
                                      SDL_TEXTUREACCESS_STREAMING, VGA_W, VGA_H);
    return core->texture && SDL_SetTextureScaleMode(core->texture, filter);
}

int fd_vga_core_init(fd_vga_core *core, SDL_Renderer *renderer, fd2_glsl *shader, SDL_ScaleMode filter) {
    memset(core, 0, sizeof(*core));
    core->renderer = renderer;
    core->shader = shader;
    if (!shader && !create_texture(core, filter)) {
        fd_vga_core_close(core);
        core->output_error = FD_VGA_OUTPUT_CREATE;
        return -1;
    }
    return 0;
}

bool fd_vga_core_reset_texture(fd_vga_core *core, SDL_ScaleMode filter) {
    if (core->shader) return true;
    SDL_DestroyTexture(core->texture);
    if (create_texture(core, filter)) return true;
    core->output_error = FD_VGA_OUTPUT_CREATE;
    return false;
}

void fd_vga_core_close(fd_vga_core *core) {
    if (core->texture) SDL_DestroyTexture(core->texture);
    core->texture = NULL;
#ifdef FD2_DESKTOP_GLSL
    if (!core->shader_borrowed) fd2_glsl_close(core->shader);
    core->shader = NULL;
#endif
}

void fd_vga_core_clear(fd_vga_core *core, uint8_t fill) {
    memset(core->framebuffer, fill, sizeof(core->framebuffer));
}

void fd_vga_core_set_palette(fd_vga_core *core, const uint8_t pal6[VGA_PALETTE_SIZE]) {
    /* FD2 的基色写入与 DAC 输出分别留存，后继暗度只改 DAC。 */
    memmove(core->palette, pal6, VGA_PALETTE_SIZE);
    for (size_t i = 0; i < VGA_PALETTE_SIZE; ++i)
        core->dac[i] = fd2_pal_expand6(core->palette[i]);
}

int fd_vga_core_palette_add(fd_vga_core *core, int first, int last, int32_t raw_add) {
    /* pal_partial_set @0x11df2（原登记同名），包括 1951f 共享返回尾。 */
    if (!core || first < 0 || first > 255 || last < 0 || last > 255 || raw_add < 0 || raw_add > 255) return -1;
    for (int i = first * 3; i < (last + 1) * 3; ++i) if (core->palette[i] > 63) return -1;
    for (int i = first * 3; i < (last + 1) * 3; ++i) {
        int32_t value = (int32_t)core->palette[i] + raw_add;
        if (value > 63) value = 63;
        core->dac[i] = fd2_pal_expand6((uint8_t)value);
    }
    return 0;
}

int fd_vga_core_palette_subtract(fd_vga_core *core, int first, int last, int32_t darkness) {
    /* dac_apply_darkness @0x11d40（原登记同名）及 1951f 只读返回尾。 */
    if (!core || first < 0 || first > 255 || last < 0 || last > 255 || darkness < 0 || darkness > 64) return -1;
    for (int i = first * 3; i < (last + 1) * 3; ++i) if (core->palette[i] > 63) return -1;
    for (int i = first * 3; i < (last + 1) * 3; ++i) {
        int32_t value = (int32_t)core->palette[i] - darkness;
        if (value < 0) value = 0;
        core->dac[i] = fd2_pal_expand6((uint8_t)value);
    }
    return 0;
}

void fd_vga_core_palette_fade_to(fd_vga_core *core, int start, int steps, uint8_t r, uint8_t g, uint8_t b) {
    /* palette_fade_to @0x2df01（原 FUN_0002b649）：用 40 步在两个 6-bit 色值间插值。 */
    if (!core || start >= 256) return;
    if (start < 0) start = 0;
    const int total = 0x28;
    steps = SDL_clamp(steps, 0, total);
    for (int i = start; i < 256; ++i) {
        int idx = i * 3;
        int dr = (((int)core->palette[idx]     - r) * steps) / total + r;
        int dg = (((int)core->palette[idx + 1] - g) * steps) / total + g;
        int db = (((int)core->palette[idx + 2] - b) * steps) / total + b;
        core->dac[idx]     = fd2_pal_expand6((uint8_t)SDL_clamp(dr, 0, 63));
        core->dac[idx + 1] = fd2_pal_expand6((uint8_t)SDL_clamp(dg, 0, 63));
        core->dac[idx + 2] = fd2_pal_expand6((uint8_t)SDL_clamp(db, 0, 63));
    }
}

static void write_display_pixels(const uint8_t *indices, const uint8_t *palette, size_t components,
                                 uint8_t *pixels, size_t pitch) {
    uint32_t colors[256];
    for (int i = 0; i < 256; ++i)
        colors[i] = 0xff000000u | (uint32_t)palette[i * components] << 16 |
                    (uint32_t)palette[i * components + 1] << 8 | palette[i * components + 2];
    for (int y = 0; y < VGA_H; ++y) {
        uint32_t *dst = (uint32_t *)(pixels + (size_t)y * pitch);
        const uint8_t *src = indices + (size_t)y * VGA_STRIDE;
        for (int x = 0; x < VGA_W; ++x) dst[x] = colors[src[x]];
    }
}

#ifdef FD2_DESKTOP_GLSL
bool fd_vga_glsl_upload(fd2_glsl *shader, const uint8_t *indices, const uint8_t *palette, size_t components) {
    write_display_pixels(indices, palette, components, (uint8_t *)fd2_glsl_pixels(shader), VGA_W * sizeof(uint32_t));
    return fd2_glsl_present(shader);
}
#endif

void fd_vga_core_upload(fd_vga_core *core) {
    if (!core || core->output_error) return;
#ifdef FD2_DESKTOP_GLSL
    if (core->shader) {
        if (!fd_vga_glsl_upload(core->shader, core->framebuffer, core->dac, 3)) {
            SDL_LogError(SDL_LOG_CATEGORY_RENDER, "%s", SDL_GetError());
            core->output_error = FD_VGA_OUTPUT_PRESENT;
        }
        return;
    }
#endif
    if (!core->renderer || !core->texture) return;
    void *pixels;
    int pitch;
    if (!SDL_LockTexture(core->texture, NULL, &pixels, &pitch)) {
        core->output_error = FD_VGA_OUTPUT_LOCK;
        return;
    }
    if (!pixels || pitch < VGA_W * (int)sizeof(uint32_t)) {
        core->output_error = FD_VGA_OUTPUT_PITCH;
        SDL_UnlockTexture(core->texture);
        return;
    }
    write_display_pixels(core->framebuffer, core->dac, 3, pixels, (size_t)pitch);
    SDL_UnlockTexture(core->texture);
    if (!SDL_RenderTexture(core->renderer, core->texture, NULL, NULL)) {
        core->output_error = FD_VGA_OUTPUT_RENDER;
        return;
    }
    if (!SDL_RenderPresent(core->renderer)) core->output_error = FD_VGA_OUTPUT_PRESENT;
}

int fd_vga_core_output_error(const fd_vga_core *core) {
    return core ? core->output_error : 0;
}

int fd_vga_core_observe_checked(const fd_vga_core *core, uint64_t now, uint64_t *actual) {
    if (!actual || fd2_bios_clock_error() < 0 || fd_vga_core_output_error(core) < 0) return -1;
    uint64_t completed;
    int status = fd2_bios_clock_observe_checked(now, &completed);
    if (status < 0) return status;
    if (fd_vga_core_output_error(core) < 0) return -1;
    *actual = completed;
    return 0;
}

static void poll_events(const fd_vga_events *events) {
    if (events && events->poll) events->poll();
}

static bool host_quit(const fd_vga_events *events) {
    return events && events->quit_requested && events->quit_requested();
}

static int present_frame(fd_vga_core *core, const fd_vga_events *events, void *input) {
    if (fd_vga_core_output_error(core) < 0) return -1;
    uint64_t actual;
    if (fd_vga_core_observe_checked(core, SDL_GetTicksNS(), &actual) < 0) return -1;
    /* 输出失败保留已经完成的时钟观察与输入采样。 */
    if (events && events->begin_frame) events->begin_frame(input);
    fd_vga_core_upload(core);
    return fd_vga_core_output_error(core) < 0 ? -1 : 0;
}

int fd_vga_core_delay_until(fd_vga_core *core, const fd_vga_events *events, uint64_t deadline_ns) {
    const uint64_t ns_per_ms = 1000000u;
    if (fd2_bios_clock_error() < 0 || fd_vga_core_output_error(core) < 0) return -1;
    for (;;) {
        poll_events(events);
        if (host_quit(events)) break;
        uint64_t now;
        if (fd_vga_core_observe_checked(core, SDL_GetTicksNS(), &now) < 0) return -1;
        if (now >= deadline_ns) break;
        uint64_t remain = deadline_ns - now;
        if (remain > 2u * ns_per_ms) {
            uint64_t sleep_ms = remain / ns_per_ms - 1u;
            if (sleep_ms > 8u) sleep_ms = 8u;
            SDL_Delay((uint32_t)sleep_ms);
        } else SDL_DelayPrecise(remain);
    }
    poll_events(events);
    return 0;
}

int fd_vga_core_present(fd_vga_core *core, const fd_vga_events *events, void *input) {
    if (!core || fd2_bios_clock_error() < 0 || fd_vga_core_output_error(core) < 0) return -1;
    if (core->frame_deadline_ns && SDL_GetTicksNS() < core->frame_deadline_ns &&
        fd_vga_core_delay_until(core, events, core->frame_deadline_ns) < 0) return -1;
    if (present_frame(core, events, input) < 0) return -1;
    core->frame_deadline_ns = 0;
    core->frame_interval_ns = 0;
    return 0;
}

int fd_vga_core_wait_frame_deadline(fd_vga_core *core, const fd_vga_events *events) {
    if (!core || fd2_bios_clock_error() < 0 || fd_vga_core_output_error(core) < 0) return -1;
    if (core->frame_deadline_ns && SDL_GetTicksNS() < core->frame_deadline_ns &&
        fd_vga_core_delay_until(core, events, core->frame_deadline_ns) < 0) return -1;
    core->frame_deadline_ns = 0;
    core->frame_interval_ns = 0;
    return 0;
}

int fd_vga_core_present_timed(fd_vga_core *core, const fd_vga_events *events, void *input, uint32_t frame_ms) {
    if (!core || fd2_bios_clock_error() < 0 || fd_vga_core_output_error(core) < 0) return -1;
    if (!frame_ms) return fd_vga_core_present(core, events, input);
    uint64_t interval = (uint64_t)frame_ms * 1000000u;
    uint64_t now = SDL_GetTicksNS(), target = core->frame_deadline_ns;
    bool continuing = target && core->frame_interval_ns == interval && now <= target + interval;
    if (target && now < target && fd_vga_core_delay_until(core, events, target) < 0) return -1;
    if (present_frame(core, events, input) < 0) return -1;
    now = SDL_GetTicksNS();
    core->frame_deadline_ns = continuing ? target + interval : now + interval;
    core->frame_interval_ns = interval;
    return 0;
}

int fd_vga_core_delay_ms(fd_vga_core *core, const fd_vga_events *events, uint32_t ms) {
    if (fd2_bios_clock_error() < 0 || fd_vga_core_output_error(core) < 0) return -1;
    if (!ms) {
        uint64_t actual;
        if (fd_vga_core_observe_checked(core, SDL_GetTicksNS(), &actual) < 0) return -1;
        poll_events(events);
        return 0;
    }
    return fd_vga_core_delay_until(core, events, SDL_GetTicksNS() + (uint64_t)ms * 1000000u);
}

int32_t fd_vga_core_bios_tick_elapsed(uint16_t start, uint16_t now) {
    int32_t first = start < 0x8000u ? (int32_t)start : (int32_t)start - 65536;
    int32_t current = now < 0x8000u ? (int32_t)now : (int32_t)now - 65536;
    int32_t delta = current - first;
    return delta < 0 ? delta + 65536 : delta;
}

int fd_vga_core_wait_ticks(fd_vga_core *core, const fd_vga_events *events, uint32_t ticks) {
    if (fd2_bios_clock_error() < 0 || fd_vga_core_output_error(core) < 0) return -1;
    uint64_t actual;
    if (fd_vga_core_observe_checked(core, SDL_GetTicksNS(), &actual) < 0) return -1;
    uint16_t started = fd2_bios_tick_low_ns(actual);
    for (;;) {
        poll_events(events);
        if (host_quit(events)) return 0;
        uint64_t now = SDL_GetTicksNS();
        if (fd_vga_core_observe_checked(core, now, &actual) < 0) return -1;
        if (fd_vga_core_bios_tick_elapsed(started, fd2_bios_tick_low_ns(actual)) >= (int64_t)ticks) break;
        uint64_t deadline = fd2_bios_clock_deadline_ns(now, 1);
        if (deadline == UINT64_MAX || fd_vga_core_delay_until(core, events, deadline) < 0) return -1;
    }
    /* 17ae4 源尾独立读取，保证调用者得到最后一次时钟观察的结果。 */
    return fd_vga_core_observe_checked(core, SDL_GetTicksNS(), &actual) < 0 ? -1 : 0;
}
