#include "input.h"

#include <stdlib.h>

/* In frames, so 1/60 s on NTSC and 1/50 s on PAL. */
#define REPEAT_DELAY 18
#define REPEAT_INTERVAL 4

/* Sticks reach roughly 100 in each direction. */
#define STICK_ENGAGE 50
#define STICK_RELEASE 35

Fire repeat_update(Repeat *r, int code) {
	if (code != r->code) {
		r->code = code;
		r->frames = 0;
		return code ? FIRE_FIRST : FIRE_NONE;
	}
	if (!code)
		return FIRE_NONE;
	if (++r->frames < REPEAT_DELAY)
		return FIRE_NONE;
	r->frames -= REPEAT_INTERVAL;
	return FIRE_REPEAT;
}

Direction stick_direction(Direction prev, int x, int y) {
	if ((prev == DIR_LEFT && x <= -STICK_RELEASE) ||
	    (prev == DIR_RIGHT && x >= STICK_RELEASE) ||
	    (prev == DIR_UP && y >= STICK_RELEASE) ||
	    (prev == DIR_DOWN && y <= -STICK_RELEASE))
		return prev;

	if (abs(x) < STICK_ENGAGE && abs(y) < STICK_ENGAGE)
		return DIR_NONE;
	if (abs(x) >= abs(y))
		return x < 0 ? DIR_LEFT : DIR_RIGHT;
	return y < 0 ? DIR_DOWN : DIR_UP;
}
