/* On-screen keyboard: layout, selection and shift state. No drawing here. */
#ifndef CUBICLE_KEYBOARD_H
#define CUBICLE_KEYBOARD_H

#include <stdbool.h>

#define KB_ROWS 5
#define KB_COLS 10

typedef enum {
	KEY_CHAR,
	KEY_SPACE,
	KEY_TAB,
	KEY_ENTER,
	KEY_DELETE,
	KEY_SHIFT,
	KEY_LAYER,
	KEY_MENU,
} KeyType;

typedef enum { SHIFT_OFF, SHIFT_ONCE, SHIFT_LOCK } ShiftState;
typedef enum { LAYER_LETTERS, LAYER_SYMBOLS } Layer;

typedef struct {
	int row;
	int col; /* grid cell; stays put when crossing wide keys */
	ShiftState shift;
	Layer layer;
} Keyboard;

typedef struct {
	KeyType type;
	char ch; /* character typed by KEY_CHAR, SPACE, TAB and ENTER, else 0 */
	int col; /* first grid cell covered */
	int span; /* number of grid cells covered */
} Key;

void kb_init(Keyboard *kb);

/* The key covering a grid cell, as it would type right now. */
Key kb_key_at(const Keyboard *kb, int row, int col);
Key kb_selected(const Keyboard *kb);

/* Moves the selection one key, wrapping at the edges. */
void kb_move(Keyboard *kb, int dx, int dy);

/* Presses the selected key. Shift and layer keys are handled internally;
   the caller acts on the rest. */
Key kb_press(Keyboard *kb);

/* Off -> next letter only -> locked -> off. */
void kb_cycle_shift(Keyboard *kb);
void kb_toggle_layer(Keyboard *kb);

#endif
