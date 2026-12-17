#include "video.h"

#include <gccore.h>
#include <malloc.h>
#include <stdlib.h>

#define FRAMEBUFFER_SIZE (CANVAS_MAX_W * CANVAS_MAX_H * 2)

static GXRModeObj mode;
static u32 *framebuffers[2];
static int back;
static bool interlaced;

void video_init(void) {
	VIDEO_Init();
	canvas_init_palette();
	for (int i = 0; i < 2; i++) {
		framebuffers[i] = memalign(32, FRAMEBUFFER_SIZE);
		if (!framebuffers[i])
			exit(EXIT_FAILURE);
	}
}

/* The mode the loader or console settings ask for: 480i, 480p or 576i. */
static GXRModeObj choose_mode(void) {
	GXRModeObj preferred = *VIDEO_GetPreferredMode(NULL);
	if (preferred.xfbHeight >= 480)
		return preferred;
	/* 240p has too few lines for the keyboard and text. */
	switch (preferred.viTVMode >> 2) {
	case VI_PAL: return TVPal576IntDfScale;
	case VI_EURGB60: return TVEurgb60Hz480IntDf;
	case VI_MPAL: return TVMpal480IntDf;
	default: return TVNtsc480IntDf;
	}
}

void video_set_shape(Canvas *c, bool wide) {
	VIDEO_SetBlack(true);
	VIDEO_Flush();
	VIDEO_WaitVSync();

	mode = choose_mode();
	if (wide) {
		mode.fbWidth = 720;
		mode.viWidth = 720;
		mode.viXOrigin = 0;
	}
	c->w = mode.fbWidth;
	c->h = mode.xfbHeight;
	interlaced = (mode.viTVMode & 3) == VI_INTERLACE;

	for (int i = 0; i < 2; i++)
		VIDEO_ClearFrameBuffer(&mode, framebuffers[i], COLOR_BLACK);
	VIDEO_Configure(&mode);
	VIDEO_SetNextFramebuffer(framebuffers[back ^ 1]);
	VIDEO_SetBlack(false);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	VIDEO_WaitVSync();
}

void video_present(const Canvas *c) {
	canvas_convert(c, (uint32_t *)framebuffers[back], interlaced);
	/* The video hardware reads memory directly, so empty the CPU cache. */
	DCFlushRange(framebuffers[back], c->w * c->h * 2);
	VIDEO_SetNextFramebuffer(framebuffers[back]);
	VIDEO_Flush();
	VIDEO_WaitVSync();
	back ^= 1;
}
