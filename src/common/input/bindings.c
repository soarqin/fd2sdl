/* 设置文件与运行期共用物理源到虚拟键的映射。 */
#include "bindings.h"
#include <string.h>

static const SDL_Keymod mod_bits[] = {SDL_KMOD_LSHIFT, SDL_KMOD_LCTRL, SDL_KMOD_LALT};
static const char *const mod_names[] = {"Shift+", "Ctrl+", "Alt+"};

const fd_virtual_key *fd_virtual_keys(const fd_bindings *bindings, size_t *count) {
    *count = bindings->profile->target_count;
    return bindings->profile->targets;
}
fd_binding fd_binding_parse(const fd_bindings *bindings, const char *name) {
    SDL_Keymod mods = 0;
    while (strchr(name, '+')) {
        size_t i = 0;
        for (; i < SDL_arraysize(mod_bits); ++i) {
            size_t n = strlen(mod_names[i]);
            if (!SDL_strncasecmp(name, mod_names[i], n) && !(mods & mod_bits[i])) {
                mods |= mod_bits[i]; name += n; break;
            }
        }
        if (i == SDL_arraysize(mod_bits)) return (fd_binding){0};
    }
    size_t count;
    const fd_virtual_key *targets = fd_virtual_keys(bindings, &count);
    for (size_t i = 0; i < count; ++i)
        if (!SDL_strcasecmp(name, targets[i].name)) return (fd_binding){targets[i].key, mods};
    return (fd_binding){0};
}
void fd_binding_name(const fd_bindings *bindings, fd_binding binding, char text[64]) {
    text[0] = 0;
    for (size_t i = 0; i < SDL_arraysize(mod_bits); ++i)
        if (binding.mods & mod_bits[i]) SDL_strlcat(text, mod_names[i], 64);
    size_t count;
    const fd_virtual_key *targets = fd_virtual_keys(bindings, &count);
    for (size_t i = 0; i < count; ++i)
        if (targets[i].key == binding.key) { SDL_strlcat(text, targets[i].name, 64); return; }
}

static bool bindable(SDL_Scancode s) {
    return s > SDL_SCANCODE_UNKNOWN && s < SDL_SCANCODE_COUNT &&
        (s < SDL_SCANCODE_LCTRL || s > SDL_SCANCODE_RGUI) &&
        s != SDL_SCANCODE_CAPSLOCK && s != SDL_SCANCODE_NUMLOCKCLEAR &&
        s != SDL_SCANCODE_SCROLLLOCK && s != SDL_SCANCODE_PAUSE && *SDL_GetScancodeName(s);
}
fd_binding fd_keyboard_binding(const fd_bindings *bindings, SDL_Scancode source) {
    if ((unsigned)source >= SDL_SCANCODE_COUNT) return (fd_binding){0};
    fd_binding target = bindings->keyboard[source];
    return target.key ? target : (fd_binding){source, 0};
}
bool fd_keyboard_bind(fd_bindings *bindings, SDL_Scancode source, fd_binding target) {
    if (!bindable(source) || (unsigned)target.key >= SDL_SCANCODE_COUNT) return false;
    bindings->keyboard[source] = target;
    return true;
}
void fd_keyboard_defaults(fd_bindings *bindings) {
    memset(bindings->keyboard, 0, sizeof(bindings->keyboard));
}
static bool same(fd_binding a, fd_binding b) {
    return a.key == b.key && a.mods == b.mods;
}

/* SDL 有同名 Return，也有含列表分隔符的 Keypad ,；数字写法可无损往返。 */
static SDL_Scancode physical_key(const char *name) {
    if (!SDL_strcasecmp(name, "Comma")) return SDL_SCANCODE_COMMA;
    if (!SDL_strncasecmp(name, "Scancode:", 9)) {
        char *end;
        long code = SDL_strtol(name + 9, &end, 10);
        return !*end && code > 0 && code < SDL_SCANCODE_COUNT ? (SDL_Scancode)code : SDL_SCANCODE_UNKNOWN;
    }
    return SDL_GetScancodeFromName(name);
}

void fd_keyboard_read(fd_bindings *bindings, fd_binding target, char *sources) {
    if ((unsigned)target.key >= SDL_SCANCODE_COUNT) return;
    bool selected[SDL_SCANCODE_COUNT] = {false};
    char *at = sources;
    bool valid = true;
    while (*at) {
        char *next = strchr(at, ',');
        if (next) *next = 0;
        at += strspn(at, " \t");
        size_t n = strlen(at);
        while (n && (at[n-1] == ' ' || at[n-1] == '\t')) at[--n] = 0;
        SDL_Scancode key = physical_key(at);
        if (!bindable(key)) {
            SDL_LogWarn(SDL_LOG_CATEGORY_INPUT, "Invalid keyboard source '%s'; using passthrough", at);
            valid = false;
            break;
        }
        selected[key] = true;
        if (!next) break;
        at = next + 1;
    }
    for (int i = 1; i < SDL_SCANCODE_COUNT; ++i) {
        if (valid && selected[i]) bindings->keyboard[i] = target;
        else if (same(bindings->keyboard[i], target)) bindings->keyboard[i] = (fd_binding){0};
    }
}

bool fd_keyboard_list(const fd_bindings *bindings, fd_binding target, char *buffer, size_t size) {
    if (!size) return false;
    size_t used = 0;
    buffer[0] = 0;
    for (int i = 1; i < SDL_SCANCODE_COUNT; ++i) {
        if (!same(fd_keyboard_binding(bindings, (SDL_Scancode)i), target)) continue;
        const char *name = i == SDL_SCANCODE_COMMA ? "Comma" : SDL_GetScancodeName((SDL_Scancode)i);
        char numeric[24];
        if (strchr(name, ',') || physical_key(name) != (SDL_Scancode)i) {
            SDL_snprintf(numeric, sizeof(numeric), "Scancode:%d", i);
            name = numeric;
        }
        int written = SDL_snprintf(buffer + used, size - used, "%s%s", used ? ", " : "", name);
        if (written < 0 || (size_t)written >= size - used) return false;
        used += (size_t)written;
    }
    return true;
}
bool fd_keyboard_write(const fd_bindings *bindings, SDL_IOStream *out) {
    char names[8192], target_name[64];
    size_t count;
    const fd_virtual_key *targets = fd_virtual_keys(bindings, &count);
    for (unsigned bits = 0; bits < 8; ++bits) {
        SDL_Keymod mods = 0;
        for (unsigned b = 0; b < SDL_arraysize(mod_bits); ++b)
            if (bits & (1u << b)) mods |= mod_bits[b];
        for (size_t i = 0; i < count; ++i) {
            fd_binding target = {targets[i].key, mods};
            if (!fd_keyboard_list(bindings, target, names, sizeof(names))) return false;
            if (mods && !*names) continue;
            fd_binding_name(bindings, target, target_name);
            if (!SDL_IOprintf(out, "%s = %s\n", target_name, names)) return false;
        }
    }
    return true;
}

void fd_pad_defaults(fd_bindings *bindings) {
    for (int i = 0; i < FD_PAD_SOURCES; ++i)
        bindings->pad[i] = (fd_binding){bindings->profile->pad_defaults[i], 0};
}
fd_binding fd_pad_binding(const fd_bindings *bindings, int source) {
    return (unsigned)source < FD_PAD_SOURCES ? bindings->pad[source] : (fd_binding){0};
}
void fd_pad_bind(fd_bindings *bindings, int source, fd_binding target) {
    if ((unsigned)source < FD_PAD_SOURCES && (unsigned)target.key < SDL_SCANCODE_COUNT)
        bindings->pad[source] = target;
}
const char *fd_pad_name(int source) {
    static const char *const stick[] = {"stick_up", "stick_down", "stick_left", "stick_right"};
    if ((unsigned)source >= FD_PAD_SOURCES) return NULL;
    return source < FD_STICK_UP ? SDL_GetGamepadStringForButton((SDL_GamepadButton)source)
                               : stick[source - FD_STICK_UP];
}
int fd_pad_source(const char *name) {
    for (int i = 0; i < FD_PAD_SOURCES; ++i) {
        const char *source = fd_pad_name(i);
        if (source && !SDL_strcasecmp(source, name)) return i;
    }
    return -1;
}
void fd_pad_read(fd_bindings *bindings, int source, const char *value) {
    const char *name = fd_pad_name(source);
    if (!name) return;
    fd_binding target = fd_binding_parse(bindings, value);
    if (!target.key && *value && SDL_strcasecmp(value, "none")) {
        SDL_LogWarn(SDL_LOG_CATEGORY_INPUT, "Invalid gamepad binding %s = %s", name, value);
        target.key = bindings->profile->pad_defaults[source];
    }
    fd_pad_bind(bindings, source, target);
}
bool fd_pad_write(const fd_bindings *bindings, SDL_IOStream *out) {
    for (int i = 0; i < FD_PAD_SOURCES; ++i) {
        const char *source = fd_pad_name(i);
        if (!source) continue;
        char value[64];
        fd_binding_name(bindings, bindings->pad[i], value);
        if (!SDL_IOprintf(out, "%s = %s\n", source, *value ? value : "none")) return false;
    }
    return true;
}

/* 四向只保留一个主轴。退出死区及切轴各有 8% 回差，中心总是释放。 */
int fd_stick_direction(int x, int y, int previous, int deadzone) {
    int level = 32767 * deadzone / 100;
    const int margin = 32767 * 8 / 100;
    int ax = SDL_abs(x), ay = SDL_abs(y);
    int horizontal = x < 0 ? FD_STICK_LEFT : FD_STICK_RIGHT;
    int vertical = y < 0 ? FD_STICK_UP : FD_STICK_DOWN;
    int release = SDL_max(1, level - margin);
    if (previous == horizontal && ax >= release && ay < ax + margin) return horizontal;
    if (previous == vertical && ay >= release && ax < ay + margin) return vertical;
    if (SDL_max(ax, ay) < SDL_max(1, level)) return -1;
    return ax >= ay ? horizontal : vertical;
}
SDL_Gamepad *fd_first_gamepad(SDL_JoystickID excluded) {
    int count = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&count);
    SDL_Gamepad *pad_handle = NULL;
    for (int i = 0; ids && i < count && !pad_handle; ++i)
        if (ids[i] != excluded) pad_handle = SDL_OpenGamepad(ids[i]);
    SDL_free(ids);
    return pad_handle;
}
