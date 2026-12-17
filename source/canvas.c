#include "canvas.h"

#include <string.h>

/* Muted colours and no pure white: saturated colours smear over composite and
   very bright areas bloom on a CRT. */
static const uint8_t palette[COLOR_COUNT][3] = {
	[COLOR_DESK] = { 12, 11, 20 },
	[COLOR_PAGE] = { 24, 22, 40 },
	[COLOR_INK] = { 225, 225, 232 },
	[COLOR_BAR] = { 78, 68, 140 },
	[COLOR_KEY] = { 62, 58, 86 },
	[COLOR_KEY_SPECIAL] = { 42, 39, 62 },
	[COLOR_ACTIVE] = { 40, 120, 104 },
	[COLOR_HIGHLIGHT] = { 235, 190, 100 },
	[COLOR_HIGHLIGHT_INK] = { 20, 18, 30 },
};

/* Framebuffer word for each pair of palette colours. */
static uint32_t pairs[256];

void draw_rect(Canvas *c, int x, int y, int w, int h, PaletteColor color) {
	for (int row = y; row < y + h; row++)
		memset(c->pixels + row * c->w + x, color, w);
}

void draw_char(Canvas *c, int x, int y, const Font *font, char ch, PaletteColor fg, PaletteColor bg) {
	int glyph = ch >= ' ' && ch <= '~' ? ch - ' ' : '~' - ' ' + 1;
	const uint16_t *rows = font->rows + glyph * font->h;
	for (int row = 0; row < font->h; row++) {
		uint8_t *p = c->pixels + (y + row) * c->w + x;
		for (int i = 0; i < font->w; i++)
			p[i] = rows[row] & 0x8000 >> i ? fg : bg;
	}
}

void draw_text(Canvas *c, int x, int y, const Font *font, const char *text, int max, PaletteColor fg, PaletteColor bg) {
	for (; *text && max > 0; text++, max--, x += font->w)
		draw_char(c, x, y, font, *text, fg, bg);
}

void canvas_init_palette(void) {
	int y[COLOR_COUNT], cb[COLOR_COUNT], cr[COLOR_COUNT];
	for (int i = 0; i < COLOR_COUNT; i++) {
		int r = palette[i][0], g = palette[i][1], b = palette[i][2];
		y[i] = 16 + (66 * r + 129 * g + 25 * b + 128) / 256;
		cb[i] = (32768 - 38 * r - 74 * g + 112 * b + 128) / 256;
		cr[i] = (32768 + 112 * r - 94 * g - 18 * b + 128) / 256;
	}
	for (int a = 0; a < COLOR_COUNT; a++)
		for (int b = 0; b < COLOR_COUNT; b++)
			pairs[a << 4 | b] = (uint32_t)y[a] << 24 | (uint32_t)(cb[a] + cb[b]) / 2 << 16 |
			                    (uint32_t)y[b] << 8 | (uint32_t)(cr[a] + cr[b]) / 2;
}

static void convert_row(const Canvas *c, int y, uint32_t *out) {
	const uint8_t *p = c->pixels + y * c->w;
	for (int i = 0; i < c->w / 2; i++, p += 2)
		out[i] = pairs[p[0] << 4 | p[1]];
}

/* Averages four bytes at once. */
static inline uint32_t average(uint32_t a, uint32_t b) {
	return (a & b) + (((a ^ b) & 0xfefefefe) >> 1);
}

void canvas_convert(const Canvas *c, uint32_t *out, bool deflicker) {
	int words = c->w / 2;
	if (!deflicker) {
		for (int y = 0; y < c->h; y++)
			convert_row(c, y, out + y * words);
		return;
	}

	static uint32_t lines[3][CANVAS_MAX_W / 2];
	uint32_t *above = lines[0], *line = lines[1], *below = lines[2];
	convert_row(c, 0, above);
	convert_row(c, 0, line);
	for (int y = 0; y < c->h; y++, out += words) {
		convert_row(c, y + 1 < c->h ? y + 1 : y, below);
		for (int i = 0; i < words; i++)
			out[i] = average(line[i], average(above[i], below[i]));
		uint32_t *oldest = above;
		above = line;
		line = below;
		below = oldest;
	}
}
