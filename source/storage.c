#include "storage.h"

#include <fat.h>
#include <gccore.h>
#include <ogc/lwp_watchdog.h>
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

/* The library's own functions, and the same with safer writing. */
static const DvmDiscIface *drive_functions, *cache_functions;
static DvmDiscIface safe_drive, safe_cache;

/* After a failed write, refuses more until the drive is reconnected. What could
   not be written may belong to a card that has since been swapped. */
static bool write_drive(DvmDisc *drive, const void *data, sec_t sector, sec_t count, bool partial) {
	if (!(drive->features & FEATURE_MEDIUM_CANWRITE))
		return false;
	if (drive_functions->write_sectors(drive, data, sector, count, partial))
		return true;
	drive->features &= ~FEATURE_MEDIUM_CANWRITE;
	return false;
}

/* The cache would write its newest changes first, so if the power went out, a file
   being renamed could lose its old name before it had the new one. Writing
   everything at once keeps the order, and the cache still speeds up reading. */
static bool write_cache(DvmDisc *cache, const void *data, sec_t sector, sec_t count, bool partial) {
	return cache_functions->write_sectors(cache, data, sector, count, partial) && cache_functions->flush(cache);
}

static bool connect_interface(const char *name, DISC_INTERFACE *interface) {
	DvmDisc *drive = dvmDiscCreate(interface);
	if (!drive)
		return false;
	drive_functions = drive->vt;
	safe_drive = *drive_functions;
	safe_drive.write_sectors = write_drive;
	drive->vt = &safe_drive;

	/* This returns the drive itself if there is not enough memory. */
	DvmDisc *cache = dvmDiscCacheCreate(drive, CACHE_PAGES, SECTORS_PER_PAGE);
	if (cache != drive) {
		cache_functions = cache->vt;
		safe_cache = *cache_functions;
		safe_cache.write_sectors = write_cache;
		cache->vt = &safe_cache;
	}
	if (dvmProbeMountDisc(name, cache))
		return true;
	cache->vt->destroy(cache);
	return false;
}

static bool connect(int place) {
	char name[16];
	drive_name(place, name);
	for (int i = 0; i < 2 && interfaces[place][i]; i++)
		if (connect_interface(name, interfaces[place][i]))
			return true;
	return false;
}

/* With nothing on the disc port, looking for a GC Loader takes 10 seconds or
   more to fail. After that, only the user's own refresh looks again. An open
   lid fails at once and is not remembered. */
static bool no_loader;

void storage_look_again(void) {
	no_loader = false;
}

void storage_refresh(const char *path) {
	dvmRegisterFsDriver(&g_vfatFsDriver);
	dvmRegisterFsDriver(&g_exfatFsDriver);
	for (int i = 0; i < DISK_COUNT; i++) {
		const char *root = storage_places[i].path;
		if (!path[0] || strncmp(path, root, strlen(root)) == 0) {
			bool loader = interfaces[i][0] == &__io_gcode;
			disconnect(i);
			if (loader && no_loader && !path[0])
				continue;
			uint64_t start = gettime();
			if (!connect(i) && loader && diff_sec(start, gettime()) >= 5)
				no_loader = true;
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
