#include "keyboard.h"

#define CHAR_ROWS (KB_ROWS - 1)

/* Every row is KB_COLS wide so moving up and down is predictable. Together
   the layers cover all printable ASCII characters. */
static const char letters[CHAR_ROWS][KB_COLS + 1] = {
	"1234567890",
	"qwertyuiop",
	"asdfghjkl'",
	"zxcvbnm,.?",
};

static const char letters_shifted[CHAR_ROWS][KB_COLS + 1] = {
	"!@#$%^&*()",
	"QWERTYUIOP",
	"ASDFGHJKL\"",
	"ZXCVBNM;:!",
};

static const char symbols[CHAR_ROWS][KB_COLS + 1] = {
	"1234567890",
	"!@#$%^&*()",
	"-_=+[]{}\\|",
	";:'\"<>/?`~",
};

static const Key bottom_row[] = {
	{ KEY_SHIFT, 0, 0, 2 },
	{ KEY_LAYER, 0, 2, 2 },
	{ KEY_MENU, 0, 4, 1 },
	{ KEY_SPACE, ' ', 5, 1 },
	{ KEY_TAB, '\t', 6, 1 },
	{ KEY_DELETE, 0, 7, 1 },
	{ KEY_ENTER, '\n', 8, 2 },
};

void kb_init(Keyboard *kb) {
	kb->row = 2;
	kb->col = 4;
	kb->shift = SHIFT_OFF;
	kb->layer = LAYER_LETTERS;
}

Key kb_key_at(const Keyboard *kb, int row, int col) {
	if (row == CHAR_ROWS) {
		int i = 0;
		while (col >= bottom_row[i].col + bottom_row[i].span)
			i++;
		return bottom_row[i];
	}

	const char (*rows)[KB_COLS + 1] = letters;
	if (kb->layer == LAYER_SYMBOLS)
		rows = symbols;
	else if (kb->shift != SHIFT_OFF)
		rows = letters_shifted;
	return (Key){ KEY_CHAR, rows[row][col], col, 1 };
}

Key kb_selected(const Keyboard *kb) {
	return kb_key_at(kb, kb->row, kb->col);
}

void kb_move(Keyboard *kb, int dx, int dy) {
	if (dx) {
		Key key = kb_selected(kb);
		int next = dx > 0 ? key.col + key.span : key.col - 1;
		next = (next + KB_COLS) % KB_COLS;
		/* Land on the first cell of the key, whatever its width. */
		kb->col = kb_key_at(kb, kb->row, next).col;
	}
	kb->row = (kb->row + dy + KB_ROWS) % KB_ROWS;
}

Key kb_press(Keyboard *kb) {
	Key key = kb_selected(kb);
	if (key.type == KEY_SHIFT)
		kb_cycle_shift(kb);
	else if (key.type == KEY_LAYER)
		kb_toggle_layer(kb);
	else if (key.type == KEY_CHAR && kb->layer == LAYER_LETTERS && kb->shift == SHIFT_ONCE)
		kb->shift = SHIFT_OFF;
	return key;
}

void kb_cycle_shift(Keyboard *kb) {
	/* Shift has no effect on symbols, so use it to get back to letters. */
	if (kb->layer == LAYER_SYMBOLS) {
		kb->layer = LAYER_LETTERS;
		kb->shift = SHIFT_ONCE;
		return;
	}
	kb->shift = (kb->shift + 1) % 3;
}

void kb_toggle_layer(Keyboard *kb) {
	kb->layer = kb->layer == LAYER_LETTERS ? LAYER_SYMBOLS : LAYER_LETTERS;
}
