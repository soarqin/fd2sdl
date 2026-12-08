#ifndef FD_SETTINGS_TEXT_H
#define FD_SETTINGS_TEXT_H
#include "common/input/bindings.h"
#include "settings_core.h"

void fd_settings_defaults(const fd_setting *items, size_t count, fd_bindings *bindings,
                          const char *(*initial)(const fd_setting *));
bool fd_settings_gameplay_is_default(const fd_setting *items, size_t count);
/* out 为 NULL 时读取，其他情况保留未知行并写回已知设置。 */
bool fd_settings_process(const char *source, SDL_IOStream *out, const fd_setting *items, size_t count,
                         fd_bindings *bindings, const char *(*initial)(const fd_setting *));
#endif
