#ifndef FD_ASSET_IO_H
#define FD_ASSET_IO_H
#include <SDL3/SDL.h>

/* 目录文件和内存中的 ZIP 成员均提供独立的只读游标。 */
SDL_IOStream *fd_open_asset(const char *path);
static inline int fd_asset_get_byte(SDL_IOStream *file) {
    Uint8 byte;
    return SDL_ReadU8(file, &byte) ? byte : -1;
}

bool fd_asset_present(const char *path);
#endif
