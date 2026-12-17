/* Draws the current screen. Hardware independent. */
#ifndef CUBICLE_UI_H
#define CUBICLE_UI_H

#include "app.h"
#include "canvas.h"

void ui_draw(Canvas *c, App *app, bool cursor_on);

#endif
