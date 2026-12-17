#include "storage.h"

#include <fat.h>
#include <gccore.h>
#include <ogc/mmce.h>
#include <stdio.h>
#include <string.h>

/* The library prefers get_io_gcsda() and so on, but those remember the first
   device they find, which would miss one swapped for a different kind. */
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#include <sdcard/gcsd.h>

#include "flippydrive.h"

#define CACHE_PAGES 32
#define SECTORS_PER_PAGE 8
#define MAX_PARTITIONS 4

static char flash_label[64] = "FlippyDrive internal flash";

const Place storage_places[] = {
	{ "carda:/", "Slot A / Serial Port 1" },
	{ "cardb:/", "Slot B" },
	{ "sd:/", "Serial Port 2 (SD2SP2)" },
	{ "dvd:/", "Disc drive (GC Loader)" },
	{ "fldrv:/", "FlippyDrive SD card" },
	{ "fdffs:/", flash_label },
};
const int storage_place_count = sizeof storage_places / sizeof storage_places[0];

/* What may be connected at each place, except those of the FlippyDrive, which
   come last and have a driver of their own. Smart memory cards such as FlipperMCE
   are tried before SD adapters, a group that includes USB Dolphin. */
static DISC_INTERFACE *const interfaces[][2] = {
	{ &__io_mmcea, &__io_gcsda },
	{ &__io_mmceb, &__io_gcsdb },
	{ &__io_mmce2, &__io_gcsd2 },
	{ &__io_gcode, NULL },
};
#define DISK_COUNT ((int)(sizeof interfaces / sizeof interfaces[0]))

/* The drive name without ":/". */
static void drive_name(int place, char name[16]) {
	size_t len = strcspn(storage_places[place].path, ":");
	memcpy(name, storage_places[place].path, len);
	name[len] = '\0';
}

static void disconnect(int place) {
	char name[16];
	drive_name(place, name);
	size_t len = strlen(name);
	fatUnmount(name);
	/* Further partitions are called sd2, sd3 and so on. */
	for (int i = 2; i <= MAX_PARTITIONS; i++) {
		name[len] = '0' + i;
		name[len + 1] = '\0';
		fatUnmount(name);
	}
}

static void connect(int place) {
	char name[16];
	drive_name(place, name);
	for (int i = 0; i < 2 && interfaces[place][i]; i++)
		if (dvmProbeMountDiscIface(name, interfaces[place][i], CACHE_PAGES, SECTORS_PER_PAGE))
			return;
}

void storage_refresh(const char *path) {
	dvmRegisterFsDriver(&g_vfatFsDriver);
	dvmRegisterFsDriver(&g_exfatFsDriver);
	for (int i = 0; i < DISK_COUNT; i++) {
		const char *root = storage_places[i].path;
		if (!path[0] || strncmp(path, root, strlen(root)) == 0) {
			disconnect(i);
			connect(i);
		}
	}
	const char *version = path[0] ? NULL : flippydrive_connect();
	if (version)
		snprintf(flash_label, sizeof flash_label, "FlippyDrive internal flash (firmware %s)", version);
}

void storage_close(void) {
	for (int i = 0; i < DISK_COUNT; i++)
		disconnect(i);
}
