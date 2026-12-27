/* 两作共用的离屏输入回放。只链接测试程序，帧号由游戏的读键点推进。 */
#include "replay.h"
#include "common/video/vga_core.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static SDL_Surface *surface;
static SDL_Renderer *renderer;
static char **script;
static int length, frame;
static bool ended, watch_action, capture_failed;
static unsigned presented;

/* 软件渲染器直接写内存。若某条游戏路径初始化了视频，立即停止回放。 */
static bool offscreen(void) {
    return renderer && !SDL_WasInit(SDL_INIT_VIDEO) && !SDL_GetRenderWindow(renderer);
}

SDL_Renderer *replay_open(int count, char **steps) {
    script = steps;
    length = count;
    if (!count || !SDL_Init(SDL_INIT_EVENTS)) return NULL;
    surface = SDL_CreateSurface(VGA_W, VGA_H, SDL_PIXELFORMAT_RGBA32);
    if (surface) renderer = SDL_CreateSoftwareRenderer(surface);
    return offscreen() ? renderer : NULL;
}

static bool tap(const char *name, Uint64 now_ns) {
    /* FD2 战场在读键点不送事件，走正式空等循环，让地形、单位和光标按各自时钟推进。 */
    if (!strcmp(name, "IDLE")) return true;
    static const struct { const char *name; SDL_Scancode code; } keys[] = {
        {"UP", SDL_SCANCODE_UP}, {"DOWN", SDL_SCANCODE_DOWN},
        {"LEFT", SDL_SCANCODE_LEFT}, {"RIGHT", SDL_SCANCODE_RIGHT},
        {"Z", SDL_SCANCODE_Z}, {"ENTER", SDL_SCANCODE_RETURN}, {"ESC", SDL_SCANCODE_ESCAPE},
        {"SPACE", SDL_SCANCODE_SPACE}
    };
    SDL_Event event = {0};
    event.common.timestamp = now_ns;
    if (!strcmp(name, "END")) {
        event.type = SDL_EVENT_QUIT;
        ended = frame + 1 == length && SDL_PushEvent(&event);
        return ended;
    }
    for (size_t i = 0; i < SDL_arraysize(keys); ++i) {
        if (strcmp(name, keys[i].name)) continue;
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.scancode = keys[i].code;
        event.key.down = true;
        if (!SDL_PushEvent(&event)) return false;
        event.type = SDL_EVENT_KEY_UP;
        event.key.down = false;
        return SDL_PushEvent(&event);
    }
    return false;
}

/* 软件渲染器已提交到本进程的 surface。逐行去掉 pitch 填充，保留完整 RGBA。 */
static bool save_frame(const char *prefix, unsigned index) {
    if (!offscreen()) return false;
    char path[32];
    snprintf(path, sizeof(path), "%s%03u.rgba", prefix, index);
    FILE *out = fopen(path, "wbx");
    if (!out) return false;
    int y = 0;
    for (; y < VGA_H; ++y)
        if (fwrite((const Uint8 *)surface->pixels + y * surface->pitch, VGA_W * 4, 1, out) != 1) break;
    return !fclose(out) && y == VGA_H;
}

/* FD2 回放目标单独编译 VGA。只保存最后一次确认到下一读键点之间的正式提交帧。 */
void replay_watch_last_action(void) { watch_action = true; }

bool SDLCALL fd_replay_present(SDL_Renderer *target) {
    if (!SDL_RenderPresent(target)) return false;
    if (watch_action && frame == length - 1 && target == renderer) {
        if (capture_failed || presented >= 600 || !save_frame("action-", presented++)) {
            capture_failed = true;
            return false;
        }
    }
    return true;
}

bool replay_frame(Uint64 now_ns, const char *format, ...) {
    char state[96];
    va_list args;
    va_start(args, format);
    int n = vsnprintf(state, sizeof(state), format, args);
    va_end(args);
    if (n < 0 || n >= (int)sizeof(state)) return false;
    const char *step = frame < length ? script[frame] : "";
    printf("frame %d %s\n", frame, state);
    fflush(stdout);
    if (!save_frame("", (unsigned)frame)) {
        fprintf(stderr, "cannot save frame %d at %s\n", frame, state);
        return false;
    }
    if (ended || strncmp(step, state, (size_t)n) || step[n] != '=') {
        fprintf(stderr, "unexpected game state at frame %d: got %s, expected %s\n", frame, state, step);
        return false;
    }
    if (!tap(step + n + 1, now_ns)) {
        fprintf(stderr, "failed replay step %d: %s (%s)\n", frame, step, SDL_GetError());
        return false;
    }
    if (!strcmp(step + n + 1, "IDLE")) printf("idle %d\n", frame);
    else printf("delivered %d %s\n", frame, step + n + 1);
    fflush(stdout);
    ++frame;
    return true;
}

bool replay_close(void) {
    const bool clean = offscreen();
    if (clean) puts("offscreen video=0 window=0");
    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
    SDL_Quit();
    if (watch_action) printf("action frames %u\n", presented);
    return clean && ended && frame == length && !capture_failed && (!watch_action || presented);
}
