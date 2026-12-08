#include "settings_text.h"
#include "ini.h"

void fd_settings_defaults(const fd_setting *items, size_t count, fd_bindings *bindings,
                          const char *(*initial)(const fd_setting *)) {
    for (size_t i = 0; i < count; ++i)
        fd_setting_assign(&items[i], initial ? initial(&items[i]) : items[i].initial);
    if (bindings) {
        fd_keyboard_defaults(bindings);
        fd_pad_defaults(bindings);
    }
}

bool fd_settings_gameplay_is_default(const fd_setting *items, size_t count) {
    char number[32];
    for (size_t i = 0; i < count; ++i)
        if (items[i].grade != 'H' && SDL_strcmp(fd_setting_text(&items[i], number), items[i].initial))
            return false;
    return true;
}

static bool finish_header(SDL_IOStream *out, const fd_ini_line *line) {
    return line->raw[line->size - 1] == '\n' || SDL_WriteU8(out, '\n');
}

static bool write_item(SDL_IOStream *out, const fd_setting *item) {
    char number[32];
    return SDL_IOprintf(out, "%s = %s\n", item->key, fd_setting_text(item, number)) > 0;
}

/* 同一词法用于读取和更新。未知行（包括注释和未知节）按原字节复制。 */
static bool process_lines(const char *source, char *scratch, SDL_IOStream *out,
                          const fd_setting *items, size_t count, fd_bindings *bindings,
                          const char *(*initial)(const fd_setting *), bool *seen) {
    fd_ini_reader reader;
    size_t bom = fd_ini_begin(&reader, source, scratch);
    if (out && bom && SDL_WriteIO(out, source, bom) != bom) return false;
    bool wrote_keyboard = false, wrote_pad = false;
    fd_ini_line line;
    while (fd_ini_next(&reader, &line)) {
        const char *section = reader.section;
        bool known = false;
        if (line.key) {
            if (bindings && !SDL_strcasecmp(section, "keyboard")) {
                fd_binding target = fd_binding_parse(bindings, line.key);
                known = target.key != SDL_SCANCODE_UNKNOWN;
                if (known && !out) fd_keyboard_read(bindings, target, line.value);
            } else if (bindings && !SDL_strcasecmp(section, "gamepad")) {
                int index = fd_pad_source(line.key);
                known = index >= 0;
                if (known && !out) fd_pad_read(bindings, index, line.value);
            } else for (size_t i = 0; i < count; ++i) {
                if (!SDL_strcasecmp(items[i].section, section) && !SDL_strcasecmp(items[i].key, line.key)) {
                    known = true;
                    if (!out && !fd_setting_assign(&items[i], line.value)) {
                        const char *fallback = initial ? initial(&items[i]) : items[i].initial;
                        fd_setting_assign(&items[i], fallback);
                        SDL_LogWarn(SDL_LOG_CATEGORY_APPLICATION, "[%s] %s: invalid value, using '%s'",
                                    section, line.key, fallback);
                    }
                    break;
                }
            }
        }
        if (out && !known && SDL_WriteIO(out, line.raw, line.size) != line.size) return false;
        if (out && line.header && *section) {
            /* 每个已知节原地写全，用户的部分配置也不会产生重复节头。 */
            if (bindings && !wrote_keyboard && !SDL_strcasecmp(section, "keyboard")) {
                if (!finish_header(out, &line) || !fd_keyboard_write(bindings, out)) return false;
                wrote_keyboard = true;
            } else if (bindings && !wrote_pad && !SDL_strcasecmp(section, "gamepad")) {
                if (!finish_header(out, &line) || !fd_pad_write(bindings, out)) return false;
                wrote_pad = true;
            } else {
                bool wrote_header = false;
                for (size_t i = 0; i < count; ++i) {
                    if (seen[i] || SDL_strcasecmp(items[i].section, section)) continue;
                    if ((!wrote_header && !finish_header(out, &line)) || !write_item(out, &items[i])) return false;
                    seen[i] = wrote_header = true;
                }
            }
        }
    }
    if (out) {
        if (bindings && !wrote_keyboard && (!SDL_IOprintf(out, "\n[keyboard]\n") || !fd_keyboard_write(bindings, out)))
            return false;
        if (bindings && !wrote_pad && (!SDL_IOprintf(out, "\n[gamepad]\n") || !fd_pad_write(bindings, out)))
            return false;
        const char *group = NULL;
        for (size_t i = 0; i < count; ++i) {
            if (seen[i]) continue;
            if (!group || SDL_strcmp(group, items[i].section)) {
                group = items[i].section;
                if (!SDL_IOprintf(out, "\n[%s]\n", group)) return false;
            }
            if (!write_item(out, &items[i])) return false;
        }
    }
    return true;
}

bool fd_settings_process(const char *source, SDL_IOStream *out, const fd_setting *items, size_t count,
                         fd_bindings *bindings, const char *(*initial)(const fd_setting *)) {
    if (!source) source = "";
    char *scratch = SDL_strdup(source);
    bool *seen = (out && count) ? SDL_calloc(count, sizeof(*seen)) : NULL;
    if (!scratch || (out && count && !seen)) {
        SDL_free(scratch);
        SDL_free(seen);
        return false;
    }
    /* 读回前备齐解析缓冲，以免分配失败只还原了部分选项或绑定。 */
    if (!out) fd_settings_defaults(items, count, bindings, initial);
    bool ok = process_lines(source, scratch, out, items, count, bindings, initial, seen);
    SDL_free(scratch);
    SDL_free(seen);
    return ok;
}
