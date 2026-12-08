#ifndef FD_VGA_CORE_H
#define FD_VGA_CORE_H

#include <stdint.h>
#include "common/video/glsl.h"

#define VGA_W 320
#define VGA_H 200
#define VGA_STRIDE 320
#define VGA_PALETTE_SIZE 768

enum {
    FD_VGA_OUTPUT_CREATE = -1, FD_VGA_OUTPUT_LOCK = -2, FD_VGA_OUTPUT_PITCH = -3,
    FD_VGA_OUTPUT_RENDER = -4, FD_VGA_OUTPUT_PRESENT = -5
};

typedef struct {
    uint8_t framebuffer[VGA_W * VGA_H];
    uint8_t palette[VGA_PALETTE_SIZE]; /* 6-bit RGB 基色。 */
    uint8_t dac[VGA_PALETTE_SIZE];     /* 8-bit RGB 当前输出。 */
    SDL_Renderer *renderer;
    SDL_Texture *texture;
    fd2_glsl *shader;
    bool shader_borrowed;
    int output_error;
    uint64_t frame_deadline_ns, frame_interval_ns;
} fd_vga_core;

/* 等待只泵宿主事件。提交帧在时钟观察后采样同一个输入所有者。 */
typedef struct {
    void (*poll)(void);
    int (*quit_requested)(void);
    void (*begin_frame)(void *input);
} fd_vga_events;

int fd_display_logical_height(int aspect_4_3);
SDL_RendererLogicalPresentation fd_display_scale_mode(int scale_mode);
SDL_ScaleMode fd_display_pixel_filter(int filter);
bool fd_display_shader_linear(int filter, const char *shader_path);

/* 接管 shader 和流式纹理，借用 renderer。零值对象可用于离屏绘制。 */
int fd_vga_core_init(fd_vga_core *core, SDL_Renderer *renderer, fd2_glsl *shader, SDL_ScaleMode filter);
bool fd_vga_core_reset_texture(fd_vga_core *core, SDL_ScaleMode filter);
void fd_vga_core_close(fd_vga_core *core);
void fd_vga_core_clear(fd_vga_core *core, uint8_t fill);
void fd_vga_core_set_palette(fd_vga_core *core, const uint8_t pal6[VGA_PALETTE_SIZE]);
int fd_vga_core_palette_add(fd_vga_core *core, int first, int last, int32_t raw_add);
int fd_vga_core_palette_subtract(fd_vga_core *core, int first, int last, int32_t darkness);
void fd_vga_core_palette_fade_to(fd_vga_core *core, int start, int steps, uint8_t r, uint8_t g, uint8_t b);

void fd_vga_core_upload(fd_vga_core *core);
#ifdef FD2_DESKTOP_GLSL
/* 使用 RGB 或 RGBA 输出调色板提交一帧 320×200 索引画面。 */
bool fd_vga_glsl_upload(fd2_glsl *shader, const uint8_t *indices, const uint8_t *palette, size_t components);
#endif
int fd_vga_core_output_error(const fd_vga_core *core);
int fd_vga_core_observe_checked(const fd_vga_core *core, uint64_t now, uint64_t *actual);
int fd_vga_core_present(fd_vga_core *core, const fd_vga_events *events, void *input);
int fd_vga_core_present_timed(fd_vga_core *core, const fd_vga_events *events, void *input, uint32_t frame_ms);
int fd_vga_core_wait_frame_deadline(fd_vga_core *core, const fd_vga_events *events);

int fd_vga_core_delay_until(fd_vga_core *core, const fd_vga_events *events, uint64_t deadline_ns);
int fd_vga_core_delay_ms(fd_vga_core *core, const fd_vga_events *events, uint32_t ms);
int fd_vga_core_wait_ticks(fd_vga_core *core, const fd_vga_events *events, uint32_t ticks);
int32_t fd_vga_core_bios_tick_elapsed(uint16_t start, uint16_t now);

#endif
