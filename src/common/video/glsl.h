#ifndef FD2_GLSL_H
#define FD2_GLSL_H

#include <SDL3/SDL.h>

typedef struct fd2_glsl fd2_glsl;

#if defined(SDL_PLATFORM_WINDOWS) || defined(SDL_PLATFORM_LINUX) || defined(SDL_PLATFORM_MACOS)
#define FD2_DESKTOP_GLSL

/* 成功时窗口交给调用方，GL 上下文须先于窗口销毁。 */
fd2_glsl *fd2_glsl_open(SDL_Window **window, const char *title, const char *path,
                       int scale, int logical_height, bool linear,
                       SDL_WindowFlags flags, SDL_RendererLogicalPresentation mode);
Uint32 *fd2_glsl_pixels(fd2_glsl *shader);
bool fd2_glsl_present(fd2_glsl *shader);
void fd2_glsl_close(fd2_glsl *shader);
#endif

#endif
