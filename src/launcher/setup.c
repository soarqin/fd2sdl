/* 独立的 SDL 启动窗口。关闭后才建立游戏 VGA、BIOS 时钟和音频 owner。 */
#include "setup.h"
#include "common/audio/output.h"
#ifdef FD2_FOLDER_PICKER
#include "launcher/folder.h"
#include "common/fs/game_zip.h"
#ifdef FD2_MOBILE
#include "platform/mobile/display.h"
#include "platform/mobile/imports.h"
#endif
#endif
#include "common/input/events.h"
#include "launcher/setup_font.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

enum { WIDTH = 800, HEIGHT = 540, ROW_Y = 125, ROW_H = 40, VISIBLE = 6, PATH_SIZE = 4096 };
enum page { PATHS, VIDEO, SOUND, KEYBOARD, GAMEPAD, PACING, PAGE_COUNT };
enum focus { NAV, ROWS, FOOT };
enum kind { SETTING, PREVIEW, MODIFIERS, BIND, RESET_BINDINGS, FOLDER, ZIP_FILE, SHADER_FILE, SHADER_OFF, RECHECK, PATH_DEFAULT };
enum action { START, SAVE, RESET, EXIT, ACTION_COUNT };
typedef struct { enum kind kind; const fd_setting *setting; const fd_virtual_key *key; } row;
typedef struct {
    SDL_Window *window;
    SDL_Renderer *renderer;
    SDL_Texture *font;
    SDL_Gamepad *pad;
    SDL_AudioStream *preview;
    fd_config_file *config;
    const fd_setup_profile *profile;
    enum page page;
    enum focus focus;
    enum action action;
    row rows[64];
    int count, index, top, chord, result;
    bool traditional, done, capture, editing, selected_all;
    char edit[PATH_SIZE], status[256], missing[128];
    size_t caret;
#ifdef FD2_FOLDER_PICKER
    fd2_folder_request *pending, *imported;
    const fd_setting *pick_target;
    bool source_is_zip;
#endif
#ifdef FD2_IOS_LAUNCHER
    char saved_game_dir[PATH_SIZE];
#endif
    SDL_FingerID finger;
    bool touching;
    float touch_x, touch_y;
    size_t available;
    bool invalid_pack;
    int stick, x, y, pad_char;
} setup;

static const char *const pages[][2] = {
    {"路径", "路徑"}, {"画面", "畫面"}, {"声音", "聲音"},
    {"键盘", "鍵盤"}, {"手柄", "手把"}, {"节奏与规则", "節奏與規則"}
};
static const char *const buttons[][2] = {
    {"启动游戏", "啟動遊戲"}, {"仅保存", "僅儲存"}, {"恢复默认", "恢復預設"},
#ifdef FD2_IOS_LAUNCHER
    {"放弃修改", "放棄修改"}
#else
    {"退出", "離開"}
#endif
};
static const char pad_chars[] = "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789:/\\._- ";
static const SDL_Color canvas = {24, 31, 37, 255}, panel = {35, 44, 51, 255},
    rule = {74, 88, 92, 255}, highlight = {49, 66, 70, 255}, ink = {236, 231, 211, 255}, muted = {174, 187, 180, 255},
    gold = {238, 195, 118, 255}, mint = {128, 199, 169, 255}, alert = {246, 169, 128, 255};

static const char *tr(const setup *ui, const char *simplified, const char *traditional) {
    return ui->traditional ? traditional : simplified;
}
static const fd_setting *setting(const setup *ui, const char *key) {
    for (size_t i = 0; i < ui->profile->count; ++i)
        if (!strcmp(ui->profile->items[i].key, key)) return &ui->profile->items[i];
    return NULL;
}
static const char *game_dir(const setup *ui) {
    return setting(ui, "game_dir")->value;
}
static void window_title(const setup *ui, char title[128]) {
    SDL_snprintf(title, 128, "%s %s %s", ui->profile->title, ui->profile->version, tr(ui, "启动设置", "啟動設定"));
}
static void toggle_language(setup *ui) {
    ui->traditional = !ui->traditional;
    char title[128];
    window_title(ui, title);
    SDL_SetWindowTitle(ui->window, title);
    ui->status[0] = 0;
}
static void message(setup *ui, const char *simplified, const char *traditional) {
    SDL_strlcpy(ui->status, tr(ui, simplified, traditional), sizeof(ui->status));
}
static void fill(setup *ui, int x, int y, int w, int h, SDL_Color color) {
    SDL_FRect r = {(float)x, (float)y, (float)w, (float)h};
    SDL_SetRenderDrawColor(ui->renderer, color.r, color.g, color.b, 255);
    SDL_RenderFillRect(ui->renderer, &r);
}
static void text(setup *ui, int x, int y, int width, SDL_Color color, const char *s) {
    fd_setup_text(ui->renderer, ui->font, x, y, width, 1, color, s);
}

static bool inspect_assets(setup *ui, const char *path, bool start_game) {
    if (ui->profile->inspect) {
#ifdef FD2_FOLDER_PICKER
        ui->source_is_zip = ui->profile->zip && fd2_asset_source_is_file(path);
#endif
        bool ok = ui->profile->inspect(ui->profile->data, path, start_game);
        if (!ok) SDL_strlcpy(ui->missing, SDL_GetError(), sizeof(ui->missing));
        else ui->missing[0] = 0;
        return ok;
    }
    const fd_game_profile *game = ui->profile->game;
    ui->invalid_pack = false;
#ifdef FD2_FOLDER_PICKER
    ui->source_is_zip = ui->profile->zip && fd2_asset_source_is_file(path);
    if (ui->source_is_zip) {
        bool ok = fd2_zip_load_assets(path, start_game, game->required_assets, (int)game->required_asset_count);
        ui->invalid_pack = !ok;
        SDL_strlcpy(ui->missing, ok ? "" : SDL_GetError(), sizeof(ui->missing));
        ui->available = ok ? game->required_asset_count : 0;
        return ok;
    }
    if (start_game && ui->profile->zip) fd2_zip_unmount();
#else
    (void)start_game;
#endif
    const char *missing;
    ui->available = fd_game_probe_assets(game, path, NULL, &missing);
    SDL_strlcpy(ui->missing, missing ? missing : "", sizeof(ui->missing));
    return ui->available == game->required_asset_count;
}
static void visibility(setup *ui) {
    ui->index = SDL_clamp(ui->index, 0, ui->count - 1);
    ui->top = SDL_clamp(ui->top, ui->index - VISIBLE + 1, ui->index);
    ui->top = SDL_clamp(ui->top, 0, SDL_max(0, ui->count - VISIBLE));
}
static void append_row(setup *ui, row r) {
    if (ui->count < (int)SDL_arraysize(ui->rows)) ui->rows[ui->count++] = r;
}
static void open_page(setup *ui, enum page page) {
    ui->page = page;
    ui->index = ui->top = ui->count = 0;
    ui->status[0] = 0;
#ifdef FD2_FOLDER_PICKER
    /* 单盘安装目录或双盘的三个目录之后，提供整包导入。 */
    const char *last_directory = setting(ui, "cd2_dir") ? "cd2_dir" : "game_dir";
#endif
    static const char *const sections[] = {"paths", "video", "audio", "keyboard", "input", "pacing"};
    const fd_setting *settings = ui->profile->items;
    for (size_t i = 0; i < ui->profile->count; ++i) {
        const char *key = settings[i].key;
#ifdef FD2_FOLDER_PICKER
        if (!strcmp(key, "game_dir") || !strcmp(key, "cd1_dir") || !strcmp(key, "cd2_dir")) {
            if (page == PATHS) {
#ifndef FDPS_IOS_ZIP
                append_row(ui, (row){FOLDER, &settings[i], NULL});
#endif
                if (ui->profile->zip && !strcmp(key, last_directory))
                    append_row(ui, (row){.kind = ZIP_FILE});
            }
            continue;
        }
#endif
        if (!strcmp(key, "shader")) {
#if defined(FD2_FOLDER_PICKER) && !defined(FD2_MOBILE)
            if (page == VIDEO) {
                append_row(ui, (row){SHADER_FILE, &settings[i], NULL});
                append_row(ui, (row){.kind = SHADER_OFF});
            }
#endif
            continue;
        }
#if defined(FD2_MOBILE) || defined(SDL_PLATFORM_EMSCRIPTEN)
        if (!strcmp(key, "save_path") || !strcmp(key, "show_on_start") ||
            !strcmp(key, "renderer") || !strcmp(key, "device") ||
            !strcmp(key, "window_scale") || !strcmp(key, "fullscreen")) continue;
#endif
        if (!strcmp(settings[i].section, sections[page]) ||
            (page == PATHS && !strcmp(settings[i].section, "launcher")) ||
            (page == PACING && !strcmp(settings[i].section, "rules")))
            append_row(ui, (row){SETTING, &settings[i], NULL});
    }
    if (page == PATHS && ui->profile->inspect) {
        append_row(ui, (row){.kind = RECHECK});
#if !defined(FDPS_IOS_ZIP) && !defined(SDL_PLATFORM_EMSCRIPTEN)
        append_row(ui, (row){PATH_DEFAULT, setting(ui, "cd1_dir"), NULL});
        append_row(ui, (row){PATH_DEFAULT, setting(ui, "cd2_dir"), NULL});
#endif
    }
    if (page == SOUND) append_row(ui, (row){.kind = PREVIEW});
    if (page == KEYBOARD || page == GAMEPAD) {
        append_row(ui, (row){.kind = RESET_BINDINGS});
        append_row(ui, (row){.kind = MODIFIERS});
        size_t count;
        const fd_virtual_key *keys = fd_virtual_keys(ui->profile->bindings, &count);
        for (size_t i = 0; i < count; ++i) append_row(ui, (row){BIND, NULL, &keys[i]});
    }
    if (page == PATHS) inspect_assets(ui, game_dir(ui), false);
}
static fd_binding row_binding(const setup *ui, const row *r) {
    SDL_Keymod mods = 0;
    if (ui->chord & 1) mods |= SDL_KMOD_LSHIFT;
    if (ui->chord & 2) mods |= SDL_KMOD_LCTRL;
    if (ui->chord & 4) mods |= SDL_KMOD_LALT;
    return (fd_binding){r->key->key, mods};
}
static void pad_list(const setup *ui, fd_binding target, char *value, size_t size) {
    value[0] = 0;
    for (int i = 0; i < FD_PAD_SOURCES; ++i) {
        fd_binding b = fd_pad_binding(ui->profile->bindings, i);
        if (b.key == target.key && b.mods == target.mods) {
            if (*value) SDL_strlcat(value, ", ", size);
            SDL_strlcat(value, fd_pad_name(i), size);
        }
    }
}
static const char *choice_label(const setup *ui, const char *value) {
    static const char *const labels[][3] = {
        {"off", "关闭", "關閉"}, {"on", "开启", "開啟"}, {"desktop", "桌面全屏", "桌面全螢幕"},
        {"integer", "整数倍", "整數倍"}, {"letterbox", "等比留边", "等比留邊"}, {"stretch", "拉伸", "拉伸"},
        {"nearest", "最近邻", "最鄰近"}, {"linear", "线性", "線性"}, {"auto", "自动", "自動"},
        {"normal", "正常", "正常"},
        {"fast", "快速", "快速"}, {"instant", "即时", "即時"}, {"full", "完整", "完整"}, {"short", "简短", "簡短"},
        {"random", "原版随机", "原版隨機"}, {"max", "最大成长+1", "最大成長+1"},
        {"max_minus_one", "最大成长", "最大成長"}, {"min", "最小成长", "最小成長"},
        {"without_mitty", "蜜蒂不加入则罗德曼加入", "蜜蒂不加入則羅德曼加入"},
        {"always", "必定加入", "必定加入"}
    };
    for (size_t i = 0; i < SDL_arraysize(labels); ++i)
        if (!strcmp(labels[i][0], value)) return tr(ui, labels[i][1], labels[i][2]);
    return value;
}
static bool device_row(const row *r) {
    return r->kind == SETTING && !strcmp(r->setting->key, "device");
}
static bool adjustable(const row *r) {
    return r->kind == MODIFIERS || (r->kind == SETTING && (!r->setting->capacity || device_row(r)));
}
static void row_text(setup *ui, const row *r, char label[96], char *value, size_t size) {
    value[0] = 0;
    switch (r->kind) {
    case SETTING: {
        const fd_setting *s = r->setting;
        SDL_strlcpy(label, tr(ui, s->label_simplified, s->label_traditional), 96);
        char number[32];
        const char *v = fd_setting_text(s, number);
        if (!strcmp(s->key, "save_path")) {
            const char *override = fd_game_save_override(ui->profile->game);
            if (ui->profile->inspect && override) v = override;
        }
        SDL_strlcpy(value, *v ? (s->choices ? choice_label(ui, v) : v) :
                    tr(ui, "系统默认", "系統預設"), size);
        break;
    }
    case SHADER_FILE: {
        const fd_setting *s = r->setting;
        const char *path = s->value;
        const char *slash = strrchr(path, '/');
#ifdef SDL_PLATFORM_WINDOWS
        const char *backslash = strrchr(path, '\\');
        if (backslash && (!slash || slash < backslash)) slash = backslash;
#endif
        SDL_strlcpy(label, tr(ui, s->label_simplified, s->label_traditional), 96);
        SDL_strlcpy(value, *path ? (slash ? slash + 1 : path) : choice_label(ui, "off"), size);
        break;
    }
    case SHADER_OFF: SDL_strlcpy(label, tr(ui, "关闭 GLSL", "關閉 GLSL"), 96); break;
    case FOLDER:
    case ZIP_FILE:
        if (ui->profile->zip && (r->kind == ZIP_FILE || (!ui->profile->inspect && !strcmp(r->setting->key, "game_dir")))) {
            SDL_strlcpy(label, r->kind == FOLDER ? tr(ui, "选择游戏数据目录", "選擇遊戲資料目錄") :
                        tr(ui, "选择游戏数据 ZIP", "選擇遊戲資料 ZIP"), 96);
#if defined(FD2_FOLDER_PICKER) && !defined(FD2_MOBILE)
            if ((r->kind == ZIP_FILE) == ui->source_is_zip) SDL_strlcpy(value, game_dir(ui), size);
#endif
        } else {
            SDL_strlcpy(label, tr(ui, r->setting->label_simplified, r->setting->label_traditional), 96);
            const char *path = r->setting->value;
            SDL_strlcpy(value, *path ? path : tr(ui, "使用默认目录", "使用預設目錄"), size);
        }
        break;
    case RECHECK: SDL_strlcpy(label, tr(ui, "重新检查资源", "重新檢查資源"), 96); break;
    case PATH_DEFAULT:
        SDL_snprintf(label, 96, tr(ui, "恢复 %s 默认路径", "恢復 %s 預設路徑"),
                     !strcmp(r->setting->key, "cd1_dir") ? "CD1" : "CD2");
        break;
    case PREVIEW: SDL_strlcpy(label, tr(ui, "试听", "試聽"), 96); break;
    case RESET_BINDINGS:
        SDL_strlcpy(label, tr(ui, "恢复本页绑定", "恢復本頁綁定"), 96);
        break;
    case MODIFIERS: {
        static const char *const mods[] = {"-", "Shift", "Ctrl", "Shift+Ctrl", "Alt", "Shift+Alt",
                                           "Ctrl+Alt", "Shift+Ctrl+Alt"};
        SDL_strlcpy(label, tr(ui, "虚拟键修饰", "虛擬鍵修飾"), 96);
        SDL_strlcpy(value, mods[ui->chord], size);
        break;
    }
    case BIND: {
        fd_binding target = row_binding(ui, r);
        fd_binding_name(ui->profile->bindings, target, label);
        if (ui->page == KEYBOARD) fd_keyboard_list(ui->profile->bindings, target, value, size);
        else pad_list(ui, target, value, size);
        if (!*value) SDL_strlcpy(value, tr(ui, "未绑定", "未綁定"), size);
        break;
    }
    }
}
static const char *edit_tail(const setup *ui, int *caret_x) {
    const char *end = ui->edit + ui->caret, *at = end;
    int width = 0;
    while (at > ui->edit) {
        const char *prev = at;
        Uint32 cp = SDL_StepBackUTF8(ui->edit, &prev);
        int next = width + fd_setup_glyph_width(cp);
        if (next > 226) break;
        width = next;
        at = prev;
    }
    *caret_x = width;
    return at;
}
static void draw(setup *ui) {
    fill(ui, 0, 0, WIDTH, HEIGHT, canvas);
    const char *heading = tr(ui, "启动设置", "啟動設定");
    fd_setup_text(ui->renderer, ui->font, 22, 20, 176, 2, ink, heading);
    char version[64];
    SDL_snprintf(version, sizeof(version), "%s  /  v%s", ui->profile->title, ui->profile->version);
    text(ui, 202, 27, 200, muted, version);
    bool default_gameplay = fd_settings_gameplay_is_default(ui->profile->items, ui->profile->count);
    text(ui, 465, 27, 194, default_gameplay ? mint : alert, default_gameplay ?
         tr(ui, "默认节奏与规则", "預設節奏與規則") : tr(ui, "自定义节奏与规则", "自訂節奏與規則"));
    fill(ui, 685, 17, 94, 35, panel);
    text(ui, 700, 26, 64, ink, tr(ui, "繁體中文", "简体中文"));
    fill(ui, 20, 70, 760, 1, rule);
    for (int i = 0; i < PAGE_COUNT; ++i) {
        int y = 88 + i * 43;
        if ((int)ui->page == i) {
            fill(ui, 20, y, 150, 36, highlight);
            fill(ui, 20, y, 3, 36, ui->focus == NAV ? gold : mint);
        }
        text(ui, 37, y + 10, 128, (int)ui->page == i ? ink : muted, pages[i][ui->traditional]);
    }
    fill(ui, 185, 88, 1, 356, panel);
    text(ui, 206, 93, 330, gold, pages[ui->page][ui->traditional]);
    if (ui->count > VISIBLE) {
        char range[64];
        SDL_snprintf(range, sizeof(range), "%d-%d / %d", ui->top + 1,
                     SDL_min(ui->count, ui->top + VISIBLE), ui->count);
        text(ui, 675, 93, 100, muted, range);
    }
    for (int i = ui->top; i < ui->count && i < ui->top + VISIBLE; ++i) {
        int y = ROW_Y + (i - ui->top) * ROW_H;
        row *r = &ui->rows[i];
        bool focus = ui->focus == ROWS && ui->index == i;
        fill(ui, 202, y, 577, 36, focus ? highlight : panel);
        if (focus) fill(ui, 202, y, 3, 36, gold);
        char label[96], value[1024];
        row_text(ui, r, label, value, sizeof(value));
        text(ui, 214, y + 10, 238, focus ? gold : ink, label);
        if (focus && ui->editing) {
            int caret_x;
            const char *value_start = edit_tail(ui, &caret_x);
            text(ui, 464, y + 10, 302, ui->selected_all ? gold : ink, value_start);
            fill(ui, 464 + caret_x, y + 9, 1, 18, gold);
        } else if (focus && ui->capture) {
            text(ui, 464, y + 10, 300, gold, tr(ui, "等待输入……", "等待輸入……"));
        } else {
            text(ui, 464, y + 10, adjustable(r) ? 249 : 307, muted, value);
            if (adjustable(r)) {
                text(ui, 721, y + 10, 16, gold, "-");
                text(ui, 755, y + 10, 16, gold, "+");
            }
        }
    }
    char lines[2][256] = {{0}};
    char *detail = lines[0];
    const size_t size = sizeof(lines[0]);
    if (ui->page == PATHS) {
        size_t total = ui->profile->game->required_asset_count;
        if (ui->profile->describe)
            ui->profile->describe(ui->profile->data, ui->rows[ui->index].setting, ui->traditional, lines);
        else if (ui->available == total)
            SDL_snprintf(detail, size, tr(ui, "资源齐全  %zu/%zu", "資源齊全  %zu/%zu"), ui->available, total);
        else if (ui->invalid_pack) SDL_strlcpy(detail, ui->missing, size);
        else SDL_snprintf(detail, size, tr(ui, "已找到 %zu/%zu  缺少 %s", "已找到 %zu/%zu  缺少 %s"),
                          ui->available, total, ui->missing);
    } else if (ui->page == GAMEPAD) {
        const char *name = ui->pad ? SDL_GetGamepadName(ui->pad) : NULL;
        SDL_snprintf(detail, size, "%s  X %d  Y %d", name ? name :
                     tr(ui, "未连接手柄", "未連接手把"), ui->x, ui->y);
        fill(ui, 733, 369, 40, 40, panel);
        fill(ui, 750 + ui->x / 2250, 386 + ui->y / 2250, 5, 5, mint);
    } else if (ui->page == PACING) {
        const char *key = ui->rows[ui->index].setting->key;
        if (!strcmp(key, "level_up_growth")) SDL_strlcpy(detail,
            tr(ui, "原版随机关闭成长补丁。固定档位适用于升级。",
                   "原版隨機關閉成長補丁。固定檔位適用於升級。"), size);
        else if (!strcmp(key, "rodman_recruitment")) SDL_strlcpy(detail,
            tr(ui, "两种招募方式均须在第 15 回合前获胜。",
                   "兩種招募方式均須在第 15 回合前獲勝。"), size);
    } else if (ui->page == KEYBOARD) SDL_strlcpy(detail,
        tr(ui, "选择虚拟键后按下物理键。Delete 清除该行绑定。",
               "選擇虛擬鍵後按下實體鍵。Delete 清除該列綁定。"), size);
    text(ui, 206, 380, ui->page == GAMEPAD ? 510 : 568, mint, detail);
    text(ui, 206, 398, 568, muted, lines[1]);
    text(ui, 206, 415, 568, gold, ui->status);
    fill(ui, 20, 449, 760, 1, rule);
#ifdef FDPS_MOBILE_ZIP
    text(ui, 22, 460, 757, muted, tr(ui, "游戏中点按确认，滑动选择方向，长按返回。在主画面长按可打开设置",
                                         "遊戲中點按確認，滑動選擇方向，長按返回。在主畫面長按可開啟設定"));
#elif defined(FD2_MOBILE)
    text(ui, 22, 460, 757, muted, tr(ui, "点击选择，滑动列表翻页", "點擊選擇，滑動列表換頁"));
#else
    text(ui, 22, 460, 757, muted, ui->editing ?
        tr(ui, "Enter 确定   Esc 取消   Ctrl+V 粘贴", "Enter 確定   Esc 取消   Ctrl+V 貼上") :
        tr(ui, "Tab 切换区域   方向键选择或调整   Enter 确定   PgUp/PgDn 切页",
               "Tab 切換區域   方向鍵選擇或調整   Enter 確定   PgUp/PgDn 換頁"));
#endif
    for (int i = 0; i < ACTION_COUNT; ++i) {
        int x = 20 + i * 192;
        bool focus = ui->focus == FOOT && (int)ui->action == i;
        fill(ui, x, 489, 184, 36, i == START ? mint : focus ? highlight : panel);
        if (focus) fill(ui, x, 522, 184, 3, gold);
        text(ui, x + 14, 499, 162, i == START ? canvas : ink, buttons[i][ui->traditional]);
    }
    SDL_RenderPresent(ui->renderer);
}

static void stop_preview(setup *ui) {
    if (ui->preview) SDL_DestroyAudioStream(ui->preview);
    ui->preview = NULL;
}
static void preview_sound(setup *ui) {
    stop_preview(ui);
    int volume = *(const int *)setting(ui, "volume")->value;
    char name[64];
    SDL_snprintf(name, sizeof(name), "%s_TEST_AUDIO_QUIET", ui->profile->game->environment_prefix);
    const char *quiet = SDL_getenv(name);
    if (*(const int *)setting(ui, "mute")->value || !volume || (quiet && !strcmp(quiet, "1"))) {
        message(ui, "当前输出已静音", "目前輸出已靜音");
        return;
    }
    SDL_AudioSpec spec = {.freq = 48000, .format = SDL_AUDIO_F32, .channels = 1};
    ui->preview = SDL_OpenAudioDeviceStream(fd2_output_device(setting(ui, "device")->value), &spec, NULL, NULL);
    float tone[9600];
    for (size_t i = 0; i < SDL_arraysize(tone); ++i) {
        float t = (float)i / (float)SDL_arraysize(tone);
        tone[i] = 0.15f * sinf(6.2831853f * 440.0f * (float)i / 48000.0f) *
                  SDL_min(t * 40.0f, 1.0f) * (1.0f - t);
    }
    if (!ui->preview || !SDL_SetAudioStreamGain(ui->preview, (float)volume / 100.0f) ||
        !SDL_PutAudioStreamData(ui->preview, tone, sizeof(tone)) ||
        !SDL_FlushAudioStream(ui->preview) || !SDL_ResumeAudioStreamDevice(ui->preview)) {
        stop_preview(ui);
        message(ui, "无法试听，请检查输出设备", "無法試聽，請檢查輸出裝置");
    } else message(ui, "已播放试听音", "已播放試聽音");
}
static void cycle_device(const fd_setting *setting, int step) {
    int count = 0;
    SDL_AudioDeviceID *devices = SDL_GetAudioPlaybackDevices(&count);
    int selected = 0;
    for (int i = 0; devices && i < count; ++i) {
        const char *name = SDL_GetAudioDeviceName(devices[i]);
        if (name && !strcmp(name, setting->value)) selected = i + 1;
    }
    selected = (selected + step + count + 1) % (count + 1);
    const char *name = selected ? SDL_GetAudioDeviceName(devices[selected - 1]) : "";
    if (name) fd_setting_assign(setting, name);
    SDL_free(devices);
}
static void adjust(setup *ui, int direction) {
    const row *r = &ui->rows[ui->index];
    ui->status[0] = 0;
    if (r->kind == MODIFIERS) ui->chord = (ui->chord + direction + 8) % 8;
    else if (device_row(r)) { stop_preview(ui); cycle_device(r->setting, direction); }
    else if (r->kind == SETTING && !r->setting->capacity) {
        const fd_setting *s = r->setting;
        int value = *(int *)s->value;
        if (s->choices) value = (value + direction + s->max + 1) % (s->max + 1);
        else value = SDL_clamp(value + direction, s->min, s->max);
        *(int *)s->value = value;
        if (ui->page == SOUND) stop_preview(ui);
    }
}

static void insert_text(setup *ui, const char *value) {
    size_t n = strlen(value), len = ui->selected_all ? 0 : strlen(ui->edit);
    const fd_setting *s = ui->rows[ui->index].setting;
    size_t capacity = s->capacity ? s->capacity : 32;
    if (strpbrk(value, "\r\n") || n >= capacity - len) {
        message(ui, "内容过长或含换行", "內容過長或含換行");
        return;
    }
    if (ui->selected_all) { ui->edit[0] = 0; ui->caret = 0; ui->selected_all = false; }
    memmove(ui->edit + ui->caret + n, ui->edit + ui->caret, len - ui->caret + 1);
    memcpy(ui->edit + ui->caret, value, n);
    ui->caret += n;
}
static void erase_text(setup *ui, bool back) {
    if (ui->selected_all) { insert_text(ui, ""); return; }
    const char *a = ui->edit + ui->caret, *b = a;
    if (back && ui->caret) SDL_StepBackUTF8(ui->edit, &a);
    else if (!back && *b) SDL_StepUTF8(&b, NULL);
    memmove(ui->edit + (a - ui->edit), b, strlen(b) + 1);
    ui->caret = (size_t)(a - ui->edit);
}
static void end_edit(setup *ui, bool accept) {
    const fd_setting *s = ui->rows[ui->index].setting;
    if (accept) {
        size_t length = strlen(ui->edit);
        const bool trimmed = length && !strcmp(s->section, "paths") &&
            (strchr(" \t", ui->edit[0]) || strchr(" \t", ui->edit[length - 1]));
        if (trimmed || !fd_setting_assign(s, ui->edit)) {
            message(ui, "值无效，请重新输入", "數值無效，請重新輸入");
            return;
        }
    }
    SDL_StopTextInput(ui->window);
    ui->editing = false;
    ui->status[0] = 0;
}
static void edit_key(setup *ui, SDL_Scancode key, SDL_Keymod mods) {
    if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER) end_edit(ui, true);
    else if (key == SDL_SCANCODE_ESCAPE) end_edit(ui, false);
    else if ((mods & SDL_KMOD_CTRL) && key == SDL_SCANCODE_A) ui->selected_all = true;
    else if ((mods & SDL_KMOD_CTRL) && key == SDL_SCANCODE_V) {
        char *clip = SDL_GetClipboardText();
        if (clip) insert_text(ui, clip);
        SDL_free(clip);
    } else if (key == SDL_SCANCODE_BACKSPACE || key == SDL_SCANCODE_DELETE) {
        erase_text(ui, key == SDL_SCANCODE_BACKSPACE);
    } else {
        const char *at = ui->edit + ui->caret;
        if (key == SDL_SCANCODE_HOME) at = ui->edit;
        else if (key == SDL_SCANCODE_END) at = ui->edit + strlen(ui->edit);
        else if (key == SDL_SCANCODE_LEFT && at != ui->edit) SDL_StepBackUTF8(ui->edit, &at);
        else if (key == SDL_SCANCODE_RIGHT && *at) SDL_StepUTF8(&at, NULL);
        else return;
        ui->selected_all = false;
        ui->caret = (size_t)(at - ui->edit);
    }
}
static void activate_row(setup *ui) {
    const row *r = &ui->rows[ui->index];
    ui->status[0] = 0;
#ifdef FD2_FOLDER_PICKER
    if (r->kind == FOLDER || r->kind == ZIP_FILE || r->kind == SHADER_FILE) {
        if (!ui->pending) {
            fd2_picker_kind kind = r->kind == SHADER_FILE ? FD2_PICK_SHADER :
                                  r->kind == ZIP_FILE ? FD2_PICK_ZIP : FD2_PICK_DIRECTORY;
            const char *path = r->kind == FOLDER ? r->setting->value : game_dir(ui);
            ui->pick_target = r->kind == FOLDER ? r->setting : setting(ui, "game_dir");
            ui->pending = fd2_folder_open(ui->window, kind, *path ? path : game_dir(ui));
        }
        if (!ui->pending) SDL_strlcpy(ui->status, SDL_GetError(), sizeof(ui->status));
        return;
    }
    if (r->kind == SHADER_OFF) {
        if (!ui->pending) fd_setting_assign(setting(ui, "shader"), "");
        return;
    }
#endif
    if (r->kind == RECHECK || r->kind == PATH_DEFAULT) {
        if (r->kind == PATH_DEFAULT) fd_setting_assign(r->setting, r->setting->initial);
        inspect_assets(ui, game_dir(ui), false);
        return;
    }
#ifdef SDL_PLATFORM_EMSCRIPTEN
    if (r->kind == SETTING && (!strcmp(r->setting->key, "game_dir") ||
                               !strcmp(r->setting->key, "cd1_dir") ||
                               !strcmp(r->setting->key, "cd2_dir"))) {
        message(ui, "请在启动页选择目录或 ZIP", "請在啟動頁選擇目錄或 ZIP");
        return;
    }
#endif
    if (r->kind == PREVIEW) preview_sound(ui);
    else if (r->kind == RESET_BINDINGS) {
        if (ui->page == KEYBOARD) fd_keyboard_defaults(ui->profile->bindings); else fd_pad_defaults(ui->profile->bindings);
        message(ui, "已恢复本页绑定", "已恢復本頁綁定");
    } else if (r->kind == BIND) {
        ui->capture = true;
        message(ui, "按键或推动摇杆录入，Esc 取消", "按鍵或推動搖桿設定，Esc 取消");
    } else if (r->kind == MODIFIERS || r->setting->choices || device_row(r)) adjust(ui, 1);
    else {
        char number[32];
        SDL_strlcpy(ui->edit, fd_setting_text(r->setting, number), sizeof(ui->edit));
        ui->caret = strlen(ui->edit);
        ui->selected_all = true;
        ui->editing = SDL_StartTextInput(ui->window);
        if (!ui->editing) message(ui, "无法启动文字输入", "無法啟動文字輸入");
    }
}
static void clear_binding(setup *ui) {
    row *r = &ui->rows[ui->index];
    if (r->kind != BIND) return;
    fd_binding target = row_binding(ui, r);
    if (ui->page == KEYBOARD) {
        char empty[] = "";
        fd_keyboard_read(ui->profile->bindings, target, empty);
    } else {
        for (int i = 0; i < FD_PAD_SOURCES; ++i) {
            fd_binding b = fd_pad_binding(ui->profile->bindings, i);
            if (b.key == target.key && b.mods == target.mods) fd_pad_bind(ui->profile->bindings, i, (fd_binding){0});
        }
    }
    message(ui, "已清除自定义绑定", "已清除自訂綁定");
}
#ifdef FD2_FOLDER_PICKER
static bool poll_folder(setup *ui) {
    fd2_folder_request *request = ui->pending;
    if (!request || !SDL_GetAtomicInt(&request->done)) return false;
    ui->pending = NULL;
    if (*request->error) SDL_strlcpy(ui->status, request->error, sizeof(ui->status));
    else if (request->kind == FD2_PICK_SHADER) {
        if (*request->path && !fd_setting_assign(setting(ui, "shader"), request->path))
            message(ui, "无法使用所选路径", "無法使用所選路徑");
    } else if (*request->path) {
        const fd_setting *target = ui->pick_target;
        const bool needs_validation = ui->profile->zip &&
            (request->kind == FD2_PICK_ZIP || *request->staging);
        size_t length = strlen(request->path);
        if ((!needs_validation || inspect_assets(ui, request->path, false)) &&
            !strchr(" \t", request->path[0]) && !strchr(" \t", request->path[length - 1]) &&
            fd_setting_assign(target, request->path)) {
            inspect_assets(ui, game_dir(ui), false);
            if (*request->staging) {
                fd2_folder_release(ui->imported);
                ui->imported = request;
                return true;
            }
        } else {
            if (needs_validation && *ui->missing) SDL_strlcpy(ui->status, ui->missing, sizeof(ui->status));
            else message(ui, "无法使用所选路径", "無法使用所選路徑");
            inspect_assets(ui, game_dir(ui), false);
        }
    }
    fd2_folder_release(request);
    return true;
}
#endif
static void perform(setup *ui, enum action action) {
    if (action == EXIT) {
#ifdef FD2_IOS_LAUNCHER
        if (!ui->profile->restore || !ui->profile->restore(ui->config, ui->profile->data)) {
            message(ui, "无法恢复设置", "無法恢復設定");
            return;
        }
        /* 拷贝可能还在后台进行。回调持有自己的引用，完成后清理暂存目录。 */
        fd2_folder_release(ui->pending);
        ui->pending = NULL;
        fd2_folder_release(ui->imported);
        ui->imported = NULL;
        stop_preview(ui);
        ui->chord = 0;
        inspect_assets(ui, game_dir(ui), false);
        message(ui, "已放弃修改", "已放棄修改");
#else
        ui->done = true;
#endif
        return;
    }
#ifdef FD2_FOLDER_PICKER
    if (ui->pending) return;
#endif
    if (action == RESET) {
#ifdef FD2_MOBILE
        char directory[PATH_SIZE];
        SDL_strlcpy(directory, game_dir(ui), sizeof(directory));
#endif
        ui->profile->reset(ui->profile->data, false);
#ifdef FD2_MOBILE
        fd_setting_assign(setting(ui, "game_dir"), directory);
#endif
        stop_preview(ui);
        inspect_assets(ui, game_dir(ui), false);
        ui->chord = 0;
        message(ui, "已恢复默认值", "已恢復預設值");
        return;
    }
    if (!ui->config->path) {
        if (action == SAVE) {
            message(ui, "无配置模式不可保存", "未載入設定檔，無法儲存");
            return;
        }
        ui->profile->reset(ui->profile->data, true);
    }
    if (action == START) {
        if (!inspect_assets(ui, game_dir(ui), true)) {
            if (ui->page != PATHS) open_page(ui, PATHS);
            ui->focus = ROWS;
            message(ui, "请检查游戏数据路径", "請檢查遊戲資料路徑");
            return;
        }
    }
    if (ui->config->path) {
        fd2_replace_result result = ui->profile->write(ui->config, ui->profile->data);
#ifdef FD2_FOLDER_PICKER
        if (ui->profile->zip && !ui->profile->inspect && action == START && result != FD2_REPLACE_OK) fd2_zip_unmount();
#endif
#ifdef FD2_MOBILE
        const char *directory = game_dir(ui);
        /* 只有配置已经指向本次导入，才能把资源交给配置持有。 */
        if (result != FD2_REPLACE_FAILED && ui->imported && !strcmp(ui->imported->staging, directory))
            ui->imported->staging[0] = 0;
#endif
        if (result == FD2_REPLACE_UNSYNCED) {
            SDL_Log("Cannot sync directory after replacing %s", ui->config->path);
            message(ui, "配置已写入，同步失败，请重试", "設定已寫入，同步失敗，請重試");
            return;
        }
        if (result == FD2_REPLACE_FAILED) {
            SDL_Log("Cannot save %s: %s", ui->config->path, SDL_GetError());
            message(ui, "保存失败，请检查配置文件大小、路径和权限", "儲存失敗，請檢查設定檔大小、路徑和權限");
            return;
        }
#ifdef FD2_IOS_LAUNCHER
        if (strcmp(ui->saved_game_dir, directory)) {
            fd2_discard_import(ui->saved_game_dir);
            SDL_strlcpy(ui->saved_game_dir, directory, sizeof(ui->saved_game_dir));
        }
#endif
    }
#ifdef FD2_IOS_LAUNCHER
    if (action == SAVE) {
        message(ui, "已保存设置", "已儲存設定");
        return;
    }
#endif
    ui->done = true;
    ui->result = action == START;
}
static void command(setup *ui, SDL_Scancode key, SDL_Keymod mods) {
    if (ui->editing) { edit_key(ui, key, mods); return; }
    if (ui->capture) {
        if (key == SDL_SCANCODE_ESCAPE) { ui->capture = false; ui->status[0] = 0; }
        else if (ui->page == KEYBOARD) {
            if (fd_keyboard_bind(ui->profile->bindings, key, row_binding(ui, &ui->rows[ui->index]))) {
                ui->capture = false;
                message(ui, "已录入键位", "已設定按鍵");
            } else message(ui, "请选择普通键", "請選擇一般按鍵");
        }
        return;
    }
    if (key == SDL_SCANCODE_F2) { toggle_language(ui); return; }
    if (key == SDL_SCANCODE_ESCAPE) { perform(ui, EXIT); return; }
    if (key == SDL_SCANCODE_TAB) {
        ui->focus = (enum focus)((ui->focus + ((mods & SDL_KMOD_SHIFT) ? 2 : 1)) % 3);
        return;
    }
    if (key == SDL_SCANCODE_PAGEUP || key == SDL_SCANCODE_PAGEDOWN) {
        open_page(ui, (enum page)((ui->page + (key == SDL_SCANCODE_PAGEUP ? -1 : 1) + PAGE_COUNT) % PAGE_COUNT));
        return;
    }
    if (key == SDL_SCANCODE_RETURN || key == SDL_SCANCODE_KP_ENTER || key == SDL_SCANCODE_SPACE) {
        if (ui->focus == NAV) ui->focus = ROWS;
        else if (ui->focus == ROWS) activate_row(ui);
        else perform(ui, ui->action);
        return;
    }
    int d = key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_UP ? -1 : 1;
    if (key == SDL_SCANCODE_UP || key == SDL_SCANCODE_DOWN) {
        if (ui->focus == NAV) open_page(ui, (enum page)((ui->page + d + PAGE_COUNT) % PAGE_COUNT));
        else if (ui->focus == ROWS) { ui->index += d; visibility(ui); }
        else ui->focus = ROWS;
    } else if (key == SDL_SCANCODE_LEFT || key == SDL_SCANCODE_RIGHT) {
        if (ui->focus == ROWS) adjust(ui, d);
        else if (ui->focus == FOOT) ui->action = (enum action)((ui->action + d + ACTION_COUNT) % ACTION_COUNT);
        else ui->focus = ROWS;
    } else if (ui->focus == ROWS && (key == SDL_SCANCODE_HOME || key == SDL_SCANCODE_END)) {
        ui->index = key == SDL_SCANCODE_HOME ? 0 : ui->count - 1;
        visibility(ui);
    } else if (ui->focus == ROWS && key == SDL_SCANCODE_DELETE) clear_binding(ui);
}

static void click(setup *ui, int x, int y) {
    enum action footer = ACTION_COUNT;
    if (x >= 20 && x < 780 && y >= 489 && y < 525 && (x - 20) % 192 < 184)
        footer = (enum action)((x - 20) / 192);
    if (ui->editing) {
        end_edit(ui, footer != EXIT);
        if (ui->editing) return;
    }
    ui->capture = false;
    ui->status[0] = 0;
    if (x >= 685 && x < 779 && y >= 17 && y < 52) toggle_language(ui);
    else if (x >= 20 && x < 170 && y >= 88 && y < 88 + PAGE_COUNT * 43) {
        if ((y - 88) % 43 < 36) {
            open_page(ui, (enum page)((y - 88) / 43));
            ui->focus = NAV;
        }
    } else if (x >= 202 && x < 779 && y >= ROW_Y && y < ROW_Y + VISIBLE * ROW_H) {
        int i = ui->top + (y - ROW_Y) / ROW_H;
        if (i >= ui->count || (y - ROW_Y) % ROW_H >= 36) return;
        ui->focus = ROWS;
        ui->index = i;
        if (adjustable(&ui->rows[i]) && x >= 710) adjust(ui, x < 742 ? -1 : 1);
        else activate_row(ui);
    } else if (footer != ACTION_COUNT) {
        ui->focus = FOOT;
        ui->action = footer;
        perform(ui, ui->action);
    }
}
static void pad_command(setup *ui, int source) {
    if (ui->capture && ui->page == GAMEPAD) {
        fd_pad_bind(ui->profile->bindings, source, row_binding(ui, &ui->rows[ui->index]));
        ui->capture = false;
        message(ui, "已录入手柄绑定", "已設定手把綁定");
        return;
    }
    if (ui->editing) {
        if (source == SDL_GAMEPAD_BUTTON_SOUTH) {
            char c[2] = {pad_chars[ui->pad_char], 0};
            insert_text(ui, c);
        } else if (source == SDL_GAMEPAD_BUTTON_EAST) end_edit(ui, false);
        else if (source == SDL_GAMEPAD_BUTTON_NORTH) end_edit(ui, true);
        else if (source == SDL_GAMEPAD_BUTTON_WEST) erase_text(ui, true);
        else {
            int step = source == SDL_GAMEPAD_BUTTON_DPAD_LEFT || source == FD_STICK_LEFT ? -1 :
                       source == SDL_GAMEPAD_BUTTON_DPAD_RIGHT || source == FD_STICK_RIGHT ? 1 :
                       source == SDL_GAMEPAD_BUTTON_DPAD_UP || source == FD_STICK_UP ? -8 :
                       source == SDL_GAMEPAD_BUTTON_DPAD_DOWN || source == FD_STICK_DOWN ? 8 : 0;
            int n = (int)strlen(pad_chars);
            ui->pad_char = (ui->pad_char + n + step) % n;
        }
        if (ui->editing) SDL_snprintf(ui->status, sizeof(ui->status),
            tr(ui, "字符 [%c]    A 输入   X 删除   Y 确定   B 取消",
               "字元 [%c]    A 輸入   X 刪除   Y 確定   B 取消"), pad_chars[ui->pad_char]);
        return;
    }
    SDL_Scancode key;
    switch (source) {
    case SDL_GAMEPAD_BUTTON_SOUTH: key = SDL_SCANCODE_RETURN; break;
    case SDL_GAMEPAD_BUTTON_EAST: key = SDL_SCANCODE_ESCAPE; break;
    case SDL_GAMEPAD_BUTTON_BACK: case SDL_GAMEPAD_BUTTON_WEST: key = SDL_SCANCODE_TAB; break;
    case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: key = SDL_SCANCODE_PAGEUP; break;
    case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: key = SDL_SCANCODE_PAGEDOWN; break;
    case SDL_GAMEPAD_BUTTON_DPAD_UP: case FD_STICK_UP: key = SDL_SCANCODE_UP; break;
    case SDL_GAMEPAD_BUTTON_DPAD_DOWN: case FD_STICK_DOWN: key = SDL_SCANCODE_DOWN; break;
    case SDL_GAMEPAD_BUTTON_DPAD_LEFT: case FD_STICK_LEFT: key = SDL_SCANCODE_LEFT; break;
    case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: case FD_STICK_RIGHT: key = SDL_SCANCODE_RIGHT; break;
    case SDL_GAMEPAD_BUTTON_START:
        if (!ui->capture) { ui->focus = FOOT; ui->action = START; }
        return;
    default: return;
    }
    command(ui, key, 0);
}
static bool setup_layout(setup *ui) {
#ifdef FD2_MOBILE
    SDL_Rect safe;
    int w, h, pixels_w, pixels_h;
    if (!SDL_GetWindowSafeArea(ui->window, &safe) || !SDL_GetWindowSize(ui->window, &w, &h) ||
        !SDL_GetRenderOutputSize(ui->renderer, &pixels_w, &pixels_h)) return false;
    if (w <= 0 || h <= 0 || safe.w <= 0 || safe.h <= 0) return false;
    float sx = (float)pixels_w / w, sy = (float)pixels_h / h;
    float scale = SDL_min(safe.w * sx / WIDTH, safe.h * sy / HEIGHT);
    if (scale <= 0) return false;
    SDL_Rect viewport = {(int)((safe.x + safe.w * 0.5f) * sx / scale - WIDTH * 0.5f),
                         (int)((safe.y + safe.h * 0.5f) * sy / scale - HEIGHT * 0.5f), WIDTH, HEIGHT};
    return SDL_SetRenderScale(ui->renderer, scale, scale) && SDL_SetRenderViewport(ui->renderer, &viewport);
#else
    return SDL_SetRenderLogicalPresentation(ui->renderer, WIDTH, HEIGHT, SDL_LOGICAL_PRESENTATION_LETTERBOX);
#endif
}

static bool handle_event(setup *ui, SDL_Event *e) {
    if (!fd_input_event_for_window(e, SDL_GetWindowID(ui->window))) return false;
    if (fd_input_window_close(e)) {
        ui->done = true;
        return true;
    }
    switch (e->type) {
    case SDL_EVENT_FINGER_DOWN:
        if (e->tfinger.touchID == SDL_MOUSE_TOUCHID || ui->touching || !SDL_ConvertEventToRenderCoordinates(ui->renderer, e)) break;
        ui->touching = true;
        ui->finger = e->tfinger.fingerID;
        ui->touch_x = e->tfinger.x;
        ui->touch_y = e->tfinger.y;
        break;
    case SDL_EVENT_FINGER_CANCELED:
        if (ui->finger == e->tfinger.fingerID) ui->touching = false;
        break;
    case SDL_EVENT_FINGER_UP: {
        if (!ui->touching || ui->finger != e->tfinger.fingerID) break;
        ui->touching = false;
        if (!SDL_ConvertEventToRenderCoordinates(ui->renderer, e)) break;
        float dy = e->tfinger.y - ui->touch_y;
        if (SDL_fabsf(dy) >= ROW_H / 2 && ui->touch_x >= 202 && !ui->editing) {
            ui->focus = ROWS;
            ui->index = SDL_clamp(ui->top - (int)SDL_roundf(dy / ROW_H), 0, SDL_max(ui->count - VISIBLE, 0));
            ui->top = ui->index;
        } else if (SDL_fabsf(dy) < ROW_H / 2 && SDL_fabsf(e->tfinger.x - ui->touch_x) < ROW_H / 2) {
            click(ui, (int)e->tfinger.x, (int)e->tfinger.y);
        }
        break;
    }
    case SDL_EVENT_WINDOW_FOCUS_LOST:
    case SDL_EVENT_WILL_ENTER_BACKGROUND:
        ui->touching = false;
        break;
    case SDL_EVENT_KEY_DOWN:
#ifdef FD2_FOLDER_PICKER
        if (ui->pending && e->key.scancode != SDL_SCANCODE_ESCAPE) break;
#endif
        if (fd_input_key_pressed(e) || (!ui->capture && (ui->editing ||
            (e->key.scancode >= SDL_SCANCODE_RIGHT && e->key.scancode <= SDL_SCANCODE_UP)) ))
            command(ui, e->key.scancode, e->key.mod);
        break;
    case SDL_EVENT_TEXT_INPUT:
        if (ui->editing) insert_text(ui, e->text.text);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (e->button.which != SDL_TOUCH_MOUSEID && e->button.button == SDL_BUTTON_LEFT && SDL_ConvertEventToRenderCoordinates(ui->renderer, e))
            click(ui, (int)e->button.x, (int)e->button.y);
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        if (!ui->editing && !ui->capture && e->wheel.y) {
            ui->focus = ROWS;
            ui->index += e->wheel.y > 0 ? -1 : 1;
            visibility(ui);
        }
        break;
    case SDL_EVENT_GAMEPAD_ADDED:
        if (!ui->pad) ui->pad = fd_first_gamepad(0);
        break;
    case SDL_EVENT_GAMEPAD_REMOVED:
        if (ui->pad && e->gdevice.which == SDL_GetGamepadID(ui->pad)) {
            SDL_CloseGamepad(ui->pad);
            ui->pad = fd_first_gamepad(e->gdevice.which);
            ui->stick = -1; ui->x = ui->y = 0;
        }
        break;
    case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        if (ui->pad && e->gbutton.which == SDL_GetGamepadID(ui->pad)) pad_command(ui, e->gbutton.button);
        break;
    case SDL_EVENT_GAMEPAD_AXIS_MOTION: {
        if (!ui->pad || e->gaxis.which != SDL_GetGamepadID(ui->pad)) return false;
        if (e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTX) ui->x = e->gaxis.value;
        else if (e->gaxis.axis == SDL_GAMEPAD_AXIS_LEFTY) ui->y = e->gaxis.value;
        else return false;
        int direction = fd_stick_direction(ui->x, ui->y, ui->stick, *(const int *)setting(ui, "gamepad_deadzone")->value);
        if (direction != ui->stick && direction >= 0) pad_command(ui, direction);
        ui->stick = direction;
        break;
    }
    case SDL_EVENT_RENDER_DEVICE_RESET:
        SDL_DestroyTexture(ui->font);
        ui->font = fd_setup_font(ui->renderer);
        if (!ui->font) { ui->result = -1; ui->done = true; }
        break;
    case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
    case SDL_EVENT_WINDOW_SAFE_AREA_CHANGED:
    case SDL_EVENT_DID_ENTER_FOREGROUND:
        setup_layout(ui);
        break;
    default: return fd_input_window_redraw(e);
    }
    return true;
}

static bool confirm_held(const setup *ui) {
    const bool *keys = SDL_GetKeyboardState(NULL);
    return keys[SDL_SCANCODE_RETURN] || keys[SDL_SCANCODE_KP_ENTER] || keys[SDL_SCANCODE_SPACE] ||
           (ui->pad && SDL_GetGamepadButton(ui->pad, SDL_GAMEPAD_BUTTON_SOUTH));
}
int fd_setup_run(const fd_setup_profile *profile, fd_config_file *config, SDL_Window **game_window) {
    if (game_window) *game_window = NULL;
    setup ui = {.config = config, .profile = profile, .stick = -1};
    if (!SDL_Init(SDL_INIT_VIDEO)) return -1;
#ifdef FD2_IOS_LAUNCHER
    SDL_strlcpy(ui.saved_game_dir, game_dir(&ui), sizeof(ui.saved_game_dir));
#endif
#ifdef FD2_MOBILE
    if (config->found) fd2_clean_old_imports(game_dir(&ui));
    SDL_AddEventWatch(fd2_mobile_foreground, NULL);
#endif
    ui.traditional = !fd_setup_prefers_simplified_chinese();
    SDL_InitFlags initialized = SDL_INIT_VIDEO;
    if (SDL_InitSubSystem(SDL_INIT_GAMEPAD)) initialized |= SDL_INIT_GAMEPAD;
    if (SDL_InitSubSystem(SDL_INIT_AUDIO)) initialized |= SDL_INIT_AUDIO;
    ui.pad = fd_first_gamepad(0);
    char title[128];
    window_title(&ui, title);
    if (!SDL_CreateWindowAndRenderer(title, WIDTH, HEIGHT,
            SDL_WINDOW_RESIZABLE, &ui.window, &ui.renderer) ||
        !setup_layout(&ui) ||
        !(ui.font = fd_setup_font(ui.renderer))) {
        ui.result = -1;
        goto done;
    }
    SDL_SetWindowMinimumSize(ui.window, WIDTH / 2, HEIGHT / 2);
    open_page(&ui, PATHS);
    if (!config->path) message(&ui, "无配置模式，启动时使用默认值", "未載入設定檔，啟動時使用預設值");
    draw(&ui);
    while (!ui.done && !(profile->quit_requested && profile->quit_requested())) {
#ifdef FD2_FOLDER_PICKER
        if (poll_folder(&ui)) draw(&ui);
#endif
        SDL_Event event;
        if (!SDL_WaitEventTimeout(&event, 100)) continue;
        bool redraw = handle_event(&ui, &event);
        while (!ui.done && SDL_PollEvent(&event)) redraw |= handle_event(&ui, &event);
        if (redraw && !ui.done) draw(&ui);
    }
    /* 保留引导窗口直至松开确认键，避免启动者的物理按键进入游戏队列。 */
    while (ui.result == 1 && confirm_held(&ui)) {
        SDL_Event event;
        if (SDL_WaitEventTimeout(&event, 100) &&
            fd_input_event_for_window(&event, SDL_GetWindowID(ui.window)) &&
            fd_input_window_close(&event))
            ui.result = 0;
        if (profile->quit_requested && profile->quit_requested()) ui.result = 0;
    }
done:
#ifdef FD2_MOBILE
    SDL_RemoveEventWatch(fd2_mobile_foreground, NULL);
#endif
    if (ui.result < 0) SDL_Log("launcher: %s", SDL_GetError());
    stop_preview(&ui);
    if (ui.pad) SDL_CloseGamepad(ui.pad);
    SDL_DestroyTexture(ui.font);
#ifdef SDL_PLATFORM_EMSCRIPTEN
    /* 画布只建立一次 WebGL 上下文，调用方要求交接时连同浏览器输入一起交给游戏。 */
    if (ui.result != 1 || !game_window)
#endif
        SDL_DestroyRenderer(ui.renderer);
#ifdef FD2_FOLDER_PICKER
    fd2_folder_release(ui.pending);
    fd2_folder_release(ui.imported);
#endif
#if defined(FD2_MOBILE) || defined(SDL_PLATFORM_EMSCRIPTEN)
    if (ui.result == 1 && game_window) {
        *game_window = ui.window;
        return 1;
    }
#endif
    SDL_DestroyWindow(ui.window);
    if (profile->keep_sdl) SDL_QuitSubSystem(initialized);
    else SDL_Quit();
    return ui.result;
}
