/* GameCube video output. */
#ifndef CUBICLE_VIDEO_H
#define CUBICLE_VIDEO_H

#include "canvas.h"

void video_init(void);

/* Sets the output mode and resizes the canvas to match. Wide uses the full
   720 pixels of a TV line; otherwise it is the usual 640. */
void video_set_shape(Canvas *c, bool wide);

/* Converts the canvas and shows it, waiting for the next vsync. */
void video_present(const Canvas *c);

#endif
