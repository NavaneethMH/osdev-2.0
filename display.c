#include "display.h"
#include "font8x16.h"

#define VGA_WIDTH 80U
#define VGA_HEIGHT 25U
#define VGA_CELLS (VGA_WIDTH * VGA_HEIGHT)
#define VGA_ATTRIBUTE 0x0F00U
#define TEXT_CELL_WIDTH (FONT_WIDTH + 1U)
#define TEXT_CELL_HEIGHT FONT_HEIGHT

static volatile unsigned short *const vga_video =
    (volatile unsigned short *)0xB8000U;
static volatile unsigned char *framebuffer_pixels;
static unsigned int framebuffer_width;
static unsigned int framebuffer_height;
static unsigned int framebuffer_pitch;
static unsigned int framebuffer_bits_per_pixel;
static unsigned char red_position;
static unsigned char red_size;
static unsigned char green_position;
static unsigned char green_size;
static unsigned char blue_position;
static unsigned char blue_size;
static int graphical = 0;
static unsigned int vga_cursor = 0U;
static unsigned int text_column = 0U;
static unsigned int text_row = 0U;
static unsigned int text_columns = 0U;
static unsigned int text_rows = 0U;

static const unsigned char *glyph_for(char character)
{
    unsigned char code = (unsigned char)character;
    if (code < 32U || code > 126U) {
        code = (unsigned char)'?';
    }
    return tinyos_font8x16[code - 32U];
}

static unsigned long long scale_channel(unsigned int value,
                                        unsigned char size)
{
    unsigned long long maximum = (1ULL << size) - 1ULL;
    return ((unsigned long long)value * maximum + 127ULL) / 255ULL;
}

static unsigned int packed_color(unsigned int color)
{
    unsigned int red = (color >> 16) & 0xFFU;
    unsigned int green = (color >> 8) & 0xFFU;
    unsigned int blue = color & 0xFFU;
    unsigned long long packed =
        (scale_channel(red, red_size) << red_position) |
        (scale_channel(green, green_size) << green_position) |
        (scale_channel(blue, blue_size) << blue_position);
    return (unsigned int)packed;
}

static void put_pixel_unchecked(unsigned int x, unsigned int y,
                                unsigned int color)
{
    unsigned int bytes_per_pixel = (framebuffer_bits_per_pixel + 7U) / 8U;
    unsigned long long offset =
        (unsigned long long)y * framebuffer_pitch +
        (unsigned long long)x * bytes_per_pixel;
    unsigned int value = packed_color(color);
    volatile unsigned char *destination = framebuffer_pixels + offset;
    for (unsigned int byte = 0U; byte < bytes_per_pixel; ++byte) {
        destination[byte] = (unsigned char)(value >> (byte * 8U));
    }
}

void display_draw_pixel(unsigned int x, unsigned int y, unsigned int color)
{
    if (!graphical || x >= framebuffer_width || y >= framebuffer_height) {
        return;
    }
    put_pixel_unchecked(x, y, color);
}

void display_fill_rect(unsigned int x, unsigned int y,
                       unsigned int width, unsigned int height,
                       unsigned int color)
{
    if (!graphical || x >= framebuffer_width || y >= framebuffer_height ||
        width == 0U || height == 0U) {
        return;
    }
    if (width > framebuffer_width - x) {
        width = framebuffer_width - x;
    }
    if (height > framebuffer_height - y) {
        height = framebuffer_height - y;
    }
    for (unsigned int row = 0U; row < height; ++row) {
        for (unsigned int column = 0U; column < width; ++column) {
            put_pixel_unchecked(x + column, y + row, color);
        }
    }
}

static void draw_glyph(unsigned int x, unsigned int y, char character,
                       unsigned int foreground, unsigned int background)
{
    const unsigned char *glyph = glyph_for(character);
    display_fill_rect(x, y, TEXT_CELL_WIDTH, TEXT_CELL_HEIGHT, background);
    for (unsigned int row = 0U; row < FONT_HEIGHT; ++row) {
        for (unsigned int column = 0U; column < FONT_WIDTH; ++column) {
            if ((glyph[row] & (1U << (7U - column))) == 0U) {
                continue;
            }
            display_draw_pixel(x + column, y + row, foreground);
        }
    }
}

void display_draw_text(unsigned int x, unsigned int y, const char *text,
                       unsigned int foreground, unsigned int background)
{
    if (!graphical || text == 0) {
        return;
    }
    while (*text != '\0' && x < framebuffer_width) {
        if (*text == '\n') {
            y += TEXT_CELL_HEIGHT;
            x = 0U;
        } else {
            draw_glyph(x, y, *text, foreground, background);
            if (x > 0xFFFFFFFFU - TEXT_CELL_WIDTH) {
                break;
            }
            x += TEXT_CELL_WIDTH;
        }
        if (y >= framebuffer_height) {
            break;
        }
        ++text;
    }
}

static void framebuffer_scroll(void)
{
    if (text_row < text_rows) {
        return;
    }
    unsigned int scroll_rows = TEXT_CELL_HEIGHT;
    if (scroll_rows > framebuffer_height) {
        scroll_rows = framebuffer_height;
    }
    unsigned int copy_bytes = framebuffer_height - scroll_rows;
    for (unsigned int row = 0U; row < copy_bytes; ++row) {
        volatile unsigned char *destination =
            framebuffer_pixels + (unsigned long long)row * framebuffer_pitch;
        volatile unsigned char *source = framebuffer_pixels +
            (unsigned long long)(row + scroll_rows) * framebuffer_pitch;
        for (unsigned int byte = 0U; byte < framebuffer_pitch; ++byte) {
            destination[byte] = source[byte];
        }
    }
    display_fill_rect(0U, copy_bytes, framebuffer_width,
                      framebuffer_height - copy_bytes, DISPLAY_COLOR_BLACK);
    text_row = text_rows == 0U ? 0U : text_rows - 1U;
}

static void vga_scroll(void)
{
    if (vga_cursor < VGA_CELLS) {
        return;
    }
    for (unsigned int i = 0U; i < VGA_WIDTH * (VGA_HEIGHT - 1U); ++i) {
        vga_video[i] = vga_video[i + VGA_WIDTH];
    }
    for (unsigned int i = VGA_WIDTH * (VGA_HEIGHT - 1U);
         i < VGA_CELLS; ++i) {
        vga_video[i] = (unsigned short)(VGA_ATTRIBUTE | ' ');
    }
    vga_cursor = VGA_WIDTH * (VGA_HEIGHT - 1U);
}

void display_initialize(const struct framebuffer_info *framebuffer,
                        unsigned int mapped_address)
{
    graphical = framebuffer != 0 &&
                framebuffer->status == FRAMEBUFFER_VALID &&
                mapped_address != 0U && framebuffer->width >= TEXT_CELL_WIDTH &&
                framebuffer->height >= TEXT_CELL_HEIGHT;
    if (graphical) {
        framebuffer_pixels = (volatile unsigned char *)mapped_address;
        framebuffer_width = framebuffer->width;
        framebuffer_height = framebuffer->height;
        framebuffer_pitch = framebuffer->pitch;
        framebuffer_bits_per_pixel = framebuffer->bits_per_pixel;
        red_position = framebuffer->red_position;
        red_size = framebuffer->red_size;
        green_position = framebuffer->green_position;
        green_size = framebuffer->green_size;
        blue_position = framebuffer->blue_position;
        blue_size = framebuffer->blue_size;
        text_columns = framebuffer_width / TEXT_CELL_WIDTH;
        text_rows = framebuffer_height / TEXT_CELL_HEIGHT;
        text_column = 0U;
        text_row = 0U;
        display_clear();
    } else {
        vga_cursor = 0U;
        display_clear();
    }
}

int display_is_graphical(void)
{
    return graphical;
}

void display_clear(void)
{
    if (graphical) {
        display_fill_rect(0U, 0U, framebuffer_width, framebuffer_height,
                          DISPLAY_COLOR_BLACK);
        text_column = 0U;
        text_row = 0U;
        return;
    }
    for (unsigned int i = 0U; i < VGA_CELLS; ++i) {
        vga_video[i] = (unsigned short)(VGA_ATTRIBUTE | ' ');
    }
    vga_cursor = 0U;
}

void display_put_char(char character)
{
    if (!graphical) {
        if (character == '\n') {
            vga_cursor = (vga_cursor / VGA_WIDTH + 1U) * VGA_WIDTH;
        } else if (character == '\b') {
            if (vga_cursor > 0U) {
                --vga_cursor;
                vga_video[vga_cursor] = (unsigned short)(VGA_ATTRIBUTE | ' ');
            }
        } else {
            vga_video[vga_cursor] = (unsigned short)(VGA_ATTRIBUTE |
                                                   (unsigned char)character);
            ++vga_cursor;
        }
        vga_scroll();
        return;
    }

    if (character == '\n') {
        text_column = 0U;
        ++text_row;
        framebuffer_scroll();
        return;
    }
    if (character == '\b') {
        if (text_column > 0U) {
            --text_column;
        } else if (text_row > 0U) {
            --text_row;
            text_column = text_columns - 1U;
        } else {
            return;
        }
        draw_glyph(text_column * TEXT_CELL_WIDTH,
                   text_row * TEXT_CELL_HEIGHT, ' ',
                   DISPLAY_COLOR_WHITE, DISPLAY_COLOR_BLACK);
        return;
    }
    draw_glyph(text_column * TEXT_CELL_WIDTH,
               text_row * TEXT_CELL_HEIGHT, character,
               DISPLAY_COLOR_WHITE, DISPLAY_COLOR_BLACK);
    ++text_column;
    if (text_column >= text_columns) {
        text_column = 0U;
        ++text_row;
        framebuffer_scroll();
    }
}
