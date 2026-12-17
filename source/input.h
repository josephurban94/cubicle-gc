/* Turns raw controller state into discrete steps. Hardware independent. */
#ifndef CUBICLE_INPUT_H
#define CUBICLE_INPUT_H

typedef enum { DIR_NONE, DIR_LEFT, DIR_RIGHT, DIR_UP, DIR_DOWN } Direction;
typedef enum { FIRE_NONE, FIRE_FIRST, FIRE_REPEAT } Fire;

enum {
	BUTTON_A = 1 << 0,
	BUTTON_B = 1 << 1,
	BUTTON_X = 1 << 2,
	BUTTON_Y = 1 << 3,
	BUTTON_Z = 1 << 4,
	BUTTON_L = 1 << 5,
	BUTTON_R = 1 << 6,
	BUTTON_START = 1 << 7,
};

/* What is held on the controller this frame. */
typedef struct {
	unsigned buttons;
	Direction select; /* D-pad or control stick */
	Direction cursor; /* C-stick */
} Input;

typedef struct {
	int code;
	int frames;
} Repeat;

/* Call once per frame with what is held, or 0 for nothing. Fires at once when
   it changes, then repeatedly after a short delay. */
Fire repeat_update(Repeat *r, int code);

/* Direction of an analog stick. prev is last frame's result: a direction is
   kept until the stick clearly leaves it, so noise cannot cause extra steps. */
Direction stick_direction(Direction prev, int x, int y);

#endif
