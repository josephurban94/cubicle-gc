/* Drawing surface with one palette index per pixel, and its conversion to the
   GameCube's framebuffer format. Hardware independent. */
#ifndef CUBICLE_CANVAS_H
#define CUBICLE_CANVAS_H

#include <stdbool.h>
#include <stdint.h>

#include "font.h"

#define CANVAS_MAX_W 720
#define CANVAS_MAX_H 576

typedef enum {
	COLOR_DESK,
	COLOR_PAGE,
	COLOR_INK,
	COLOR_BAR,
	COLOR_KEY,
	COLOR_KEY_SPECIAL,
	COLOR_ACTIVE,
	COLOR_HIGHLIGHT,
	COLOR_HIGHLIGHT_INK,
	COLOR_COUNT
} PaletteColor;

typedef struct {
	int w, h; /* w must be even */
	uint8_t pixels[CANVAS_MAX_W * CANVAS_MAX_H];
} Canvas;

void draw_rect(Canvas *c, int x, int y, int w, int h, PaletteColor color);
void draw_char(Canvas *c, int x, int y, const Font *font, char ch, PaletteColor fg, PaletteColor bg);
/* Draws at most max characters. */
void draw_text(Canvas *c, int x, int y, const Font *font, const char *text, int max, PaletteColor fg, PaletteColor bg);

/* Call once before canvas_convert(). */
void canvas_init_palette(void);

/* Writes w * h / 2 words, each holding two pixels as Y1 Cb Y2 Cr.

   An interlaced TV shows odd and even lines in turn, so a stroke one line tall
   flickers. With deflicker set, each line is mixed with its neighbours 1:2:1,
   which gives both fields the same total brightness. */
void canvas_convert(const Canvas *c, uint32_t *out, bool deflicker);

#endif
