/* Fixed-width bitmap fonts covering printable ASCII. */
#ifndef CUBICLE_FONT_H
#define CUBICLE_FONT_H

#include <stdint.h>

typedef struct {
	int w, h;
	const uint16_t *rows; /* h rows per glyph, leftmost pixel in bit 15 */
} Font;

/* Both have strokes two pixels wide, which survive composite video. */
extern const Font font_10x20; /* for 4:3 */
extern const Font font_9x18b; /* for 16:9, where pixels are stretched sideways */

#endif
