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
static bool ended, watch_action, watch_scene, capture_failed;
static unsigned presented;
static unsigned pending_frames;
static struct { Uint32 crc; bool saved; } watch_targets[360];
static int watch_step;
static unsigned target_count, watch_frame;
static struct { int x[2], y[2], w, h; Uint32 crc; bool saved; } panel_pairs[8];
static unsigned pair_count;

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
        {"SPACE", SDL_SCANCODE_SPACE}, {"G", SDL_SCANCODE_G}, {"INSERT", SDL_SCANCODE_INSERT},
        {"DELETE", SDL_SCANCODE_DELETE}, {"KPENTER", SDL_SCANCODE_KP_ENTER},
        {"HOME", SDL_SCANCODE_HOME},
        {"F1", SDL_SCANCODE_F1},
        {"EXTRA_LT_GT", SDL_SCANCODE_NONUSBACKSLASH}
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

void replay_watch_scene(void) { watch_scene = true; }

static Uint32 region_crc(Uint32 crc, int x, int y, int w, int h) {
    for (int row = y; row < y + h; ++row)
        crc = SDL_crc32(crc, (const Uint8 *)surface->pixels + row * surface->pitch + x * 4, w * 4);
    return crc;
}

static Uint32 frame_crc(void) {
    return region_crc(0, 0, 0, VGA_W, VGA_H);
}

/* 同一帧上两条血条的位置和尺寸都取自原版采样。另存整帧，由比较器复核两个区域。 */
static bool read_pairs(FILE *file) {
    if (fscanf(file, "%d%u", &watch_step, &pair_count) != 2 || watch_step <= 0 || watch_step >= length ||
        pair_count > SDL_arraysize(panel_pairs)) return false;
    for (unsigned i = 0; i < pair_count; ++i) {
        int *x = panel_pairs[i].x, *y = panel_pairs[i].y;
        int w, h;
        unsigned crc;
        if (fscanf(file, "%d%d%d%d%d%d%8x", x, y, x+1, y+1, &w, &h, &crc) != 7 ||
            w <= 0 || w > VGA_W || h <= 0 || h > VGA_H) return false;
        for (int n = 0; n < 2; ++n)
            if (x[n] < 0 || x[n] > VGA_W-w || y[n] < 0 || y[n] > VGA_H-h) return false;
        panel_pairs[i].w = w;
        panel_pairs[i].h = h;
        panel_pairs[i].crc = crc;
    }
    return true;
}

bool replay_watch_frames(bool intro) {
    FILE *file = fopen(intro ? "intro.txt" : "turn.txt", "r");
    if (!file) return false;
    if (!intro && !read_pairs(file)) {
        fclose(file);
        return false;
    }
    unsigned value;
    while (target_count < SDL_arraysize(watch_targets) && fscanf(file, "%8x", &value) == 1)
        watch_targets[target_count++].crc = value;
    const bool ok = target_count && fscanf(file, "%8x", &value) == EOF && feof(file) && !ferror(file);
    return !fclose(file) && ok;
}

bool replay_scene_prompt(Uint64 now_ns, const char *point) {
    return !watch_scene || replay_frame(now_ns, "%s", point);
}

bool SDLCALL fd_replay_present(SDL_Renderer *target) {
    if (!SDL_RenderPresent(target)) return false;
    if (target_count && frame == watch_step && target == renderer) {
        if (!offscreen()) return false;
        const Uint32 crc = frame_crc();
        for (unsigned i = 0; i < target_count; ++i) {
            if (watch_targets[i].saved || watch_targets[i].crc != crc) continue;
            if (!save_frame(watch_step ? "turn-" : "intro-", i)) {
                capture_failed = true;
                return false;
            }
            printf("%s %u %u\n", watch_step ? "turn" : "intro", i, watch_frame);
            watch_targets[i].saved = true;
        }
        for (unsigned i = 0; i < pair_count; ++i) {
            if (panel_pairs[i].saved) continue;
            Uint32 pair = 0;
            for (int n = 0; n < 2; ++n)
                pair = region_crc(pair, panel_pairs[i].x[n], panel_pairs[i].y[n], panel_pairs[i].w, panel_pairs[i].h);
            if (pair != panel_pairs[i].crc) continue;
            if (!save_frame("pair-", i)) {
                capture_failed = true;
                return false;
            }
            printf("pair %u %u\n", i, watch_frame);
            panel_pairs[i].saved = true;
        }
        ++watch_frame;
    }
    if (watch_action && frame == length - 1 && target == renderer) {
        if (capture_failed || presented >= 600 || !save_frame("action-", presented++)) {
            capture_failed = true;
            return false;
        }
    }
    return true;
}

static bool replay_checkpoint(Uint64 now_ns, const char *state, int rng) {
    const size_t n = strlen(state);
    const char *step = frame < length ? script[frame] : "";
    const bool at_point = !ended && !strncmp(step, state, (size_t)n) && step[n] == '=';
    const char *key = at_point ? step + n + 1 : "";
    char name[16];
    const char *targets = strchr(key, '@');
    if (targets) {
        /* KEY@CRC,CRC 只列同一次操作后、下次按键前的原版帧。命中后另核对完整 RGBA。 */
        size_t len = (size_t)(targets - key);
        if (!len || len >= sizeof(name) || !offscreen()) return false;
        memcpy(name, key, len);
        name[len] = 0;
        Uint32 actual = frame_crc();
        bool matched = false;
        do {
            ++targets;
            unsigned expected;
            if (strspn(targets, "0123456789abcdefABCDEF") != 8 || sscanf(targets, "%8x", &expected) != 1) return false;
            if (actual == expected) matched = true;
            targets += 8;
        } while (*targets == ',');
        /* 转职的成长和肖像眨眼共用随机流。只延后送键，不能改写游戏的随机状态。 */
        if (*targets == '#') {
            unsigned expected;
            int used = 0;
            if (rng < 0 || sscanf(targets + 1, "%5u%n", &expected, &used) != 1 || expected > UINT16_MAX)
                return false;
            targets += 1 + used;
            matched = matched && expected == (unsigned)rng;
            if (matched) printf("menu random %d %d\n", frame, rng);
        }
        if (*targets) return false;
        if (!matched) {
            /* 多帧清单用于地形、步态、范围底色和光标独立变化的战场。 */
            if (++pending_frames < (strchr(key, ',') ? 1800u : 360u)) return true;
            (void)save_frame("miss-", (unsigned)frame);
            fprintf(stderr, "no matching RGBA at step %d: %s (rng=%d)\n", frame, step, rng);
            return false;
        }
        printf("matched %d after %u idle frames\n", frame, pending_frames);
        pending_frames = 0;
        key = name;
    }
    printf("frame %d %s\n", frame, state);
    fflush(stdout);
    if (!save_frame("", (unsigned)frame)) {
        fprintf(stderr, "cannot save frame %d at %s\n", frame, state);
        return false;
    }
    if (!at_point) {
        fprintf(stderr, "unexpected game state at frame %d: got %s, expected %s\n", frame, state, step);
        return false;
    }
    if (!tap(key, now_ns)) {
        fprintf(stderr, "failed replay step %d: %s (%s)\n", frame, step, SDL_GetError());
        return false;
    }
    if (!strcmp(key, "IDLE")) printf("idle %d\n", frame);
    else printf("delivered %d %s\n", frame, key);
    fflush(stdout);
    ++frame;
    return true;
}

bool replay_frame(Uint64 now_ns, const char *format, ...) {
    char state[96];
    va_list args;
    va_start(args, format);
    int n = vsnprintf(state, sizeof(state), format, args);
    va_end(args);
    return n >= 0 && n < (int)sizeof(state) && replay_checkpoint(now_ns, state, -1);
}

bool replay_menu_frame(Uint64 now_ns, const char *point, int mode, Uint16 rng) {
    char state[96];
    int n = snprintf(state, sizeof(state), "%s/%d", point, mode);
    return n >= 0 && n < (int)sizeof(state) && replay_checkpoint(now_ns, state, rng);
}

bool replay_game_exited(void) {
    if (ended || !frame || frame != length) return false;
    ended = true;
    puts("game exited");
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
