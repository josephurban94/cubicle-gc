#include <gccore.h>
#include <stdlib.h>

#include "app.h"
#include "storage.h"
#include "ui.h"
#include "video.h"

#define BLINK_FRAMES 30

static App app;
static Canvas canvas;

static Input read_controller(void) {
	static const struct {
		u32 pad;
		unsigned button;
	} map[] = {
		{ PAD_BUTTON_A, BUTTON_A },  { PAD_BUTTON_B, BUTTON_B },
		{ PAD_BUTTON_X, BUTTON_X },  { PAD_BUTTON_Y, BUTTON_Y },
		{ PAD_TRIGGER_Z, BUTTON_Z }, { PAD_TRIGGER_L, BUTTON_L },
		{ PAD_TRIGGER_R, BUTTON_R }, { PAD_BUTTON_START, BUTTON_START },
	};
	static Direction stick;
	static Input in;

	PAD_ScanPads();
	u32 held = PAD_ButtonsHeld(0);
	in.buttons = 0;
	for (size_t i = 0; i < sizeof map / sizeof map[0]; i++)
		if (held & map[i].pad)
			in.buttons |= map[i].button;

	stick = stick_direction(stick, PAD_StickX(0), PAD_StickY(0));
	in.select = held & PAD_BUTTON_LEFT ? DIR_LEFT
	          : held & PAD_BUTTON_RIGHT ? DIR_RIGHT
	          : held & PAD_BUTTON_UP ? DIR_UP
	          : held & PAD_BUTTON_DOWN ? DIR_DOWN
	          : stick;
	in.cursor = stick_direction(in.cursor, PAD_SubStickX(0), PAD_SubStickY(0));
	return in;
}

static bool redraw(App *app) {
	ui_draw(&canvas, app, true);
	video_present(&canvas);
	PAD_ScanPads();
	return PAD_ButtonsHeld(0) & PAD_BUTTON_B;
}

int main(void) {
	video_init();
	PAD_Init();
	if (!app_init(&app))
		return EXIT_FAILURE;
	app.redraw = redraw;
	video_set_shape(&canvas, app.wide);

	int idle = -1; /* so that the first frame is drawn */
	while (SYS_MainLoop() && !SYS_ResetButtonDown() && !app.quit) {
		bool wide = app.wide;
		Input in = read_controller();
		idle = app_update(&app, &in) ? 0 : idle + 1;
		if (app.wide != wide)
			video_set_shape(&canvas, app.wide);

		/* Draw after input and when the cursor blinks. */
		if (idle % BLINK_FRAMES == 0) {
			ui_draw(&canvas, &app, idle / BLINK_FRAMES % 2 == 0);
			video_present(&canvas);
		} else {
			VIDEO_WaitVSync();
		}
	}
	/* Returning goes back to the loader if it supports that, as Swiss does. */
	storage_close();
	return EXIT_SUCCESS;
}
