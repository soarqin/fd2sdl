#ifndef FD_SETUP_FONT_H
#define FD_SETUP_FONT_H
#include <SDL3/SDL.h>
bool fd_setup_prefers_simplified_chinese(void);
SDL_Texture *fd_setup_font(SDL_Renderer *renderer);
int fd_setup_glyph_width(Uint32 code);
void fd_setup_text(SDL_Renderer *renderer, SDL_Texture *atlas, int x, int y,
                   int width, int scale, SDL_Color color, const char *text);
#endif
