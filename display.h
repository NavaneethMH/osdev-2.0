#ifndef TINYOS_DISPLAY_H
#define TINYOS_DISPLAY_H

#include "framebuffer.h"

#define DISPLAY_COLOR_BLACK 0x000000U
#define DISPLAY_COLOR_WHITE 0xFFFFFFU
#define DISPLAY_COLOR_RED   0xFF3030U
#define DISPLAY_COLOR_GREEN 0x30D070U
#define DISPLAY_COLOR_BLUE  0x4080FFU

void display_initialize(const struct framebuffer_info *framebuffer,
                        unsigned int mapped_address);
void display_clear(void);
void display_put_char(char character);
void display_draw_pixel(unsigned int x, unsigned int y, unsigned int color);
void display_fill_rect(unsigned int x, unsigned int y,
                       unsigned int width, unsigned int height,
                       unsigned int color);
void display_draw_text(unsigned int x, unsigned int y, const char *text,
                       unsigned int foreground, unsigned int background);
void display_pointer_move(unsigned int x, unsigned int y);
int display_is_graphical(void);

#endif
