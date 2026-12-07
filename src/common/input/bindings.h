#ifndef FD_INPUT_BINDINGS_H
#define FD_INPUT_BINDINGS_H
#include <SDL3/SDL.h>

typedef struct { SDL_Scancode key; SDL_Keymod mods; } fd_binding;
typedef struct { const char *name; SDL_Scancode key; } fd_virtual_key;
enum {
    FD_STICK_UP = SDL_GAMEPAD_BUTTON_COUNT, FD_STICK_DOWN, FD_STICK_LEFT, FD_STICK_RIGHT,
    FD_PAD_SOURCES
};

typedef struct {
    const fd_virtual_key *targets;
    size_t target_count;
    const SDL_Scancode *pad_defaults; /* FD_PAD_SOURCES 项。 */
} fd_binding_profile;

/* 游戏持有映射，启动设置和运行期输入共用同一实例。 */
typedef struct {
    const fd_binding_profile *profile;
    fd_binding keyboard[SDL_SCANCODE_COUNT];
    fd_binding pad[FD_PAD_SOURCES];
} fd_bindings;

const fd_virtual_key *fd_virtual_keys(const fd_bindings *bindings, size_t *count);
fd_binding fd_binding_parse(const fd_bindings *bindings, const char *name);
void fd_binding_name(const fd_bindings *bindings, fd_binding binding, char text[64]);
fd_binding fd_keyboard_binding(const fd_bindings *bindings, SDL_Scancode source);
bool fd_keyboard_bind(fd_bindings *bindings, SDL_Scancode source, fd_binding target);
void fd_keyboard_defaults(fd_bindings *bindings);
void fd_keyboard_read(fd_bindings *bindings, fd_binding target, char *sources);
bool fd_keyboard_list(const fd_bindings *bindings, fd_binding target, char *buffer, size_t size);
bool fd_keyboard_write(const fd_bindings *bindings, SDL_IOStream *out);
const char *fd_pad_name(int source);
int fd_pad_source(const char *name);
fd_binding fd_pad_binding(const fd_bindings *bindings, int source);
void fd_pad_bind(fd_bindings *bindings, int source, fd_binding target);
void fd_pad_defaults(fd_bindings *bindings);
void fd_pad_read(fd_bindings *bindings, int source, const char *value);
bool fd_pad_write(const fd_bindings *bindings, SDL_IOStream *out);
int fd_stick_direction(int x, int y, int previous, int deadzone);
SDL_Gamepad *fd_first_gamepad(SDL_JoystickID excluded);
#endif
