#include "storage.h"

#include <fat.h>
#include <gccore.h>
#include <ogc/dvd.h>
#include <ogc/mmce.h>
#include <stdio.h>
#include <string.h>

/* The library prefers get_io_gcsda() and so on, but those remember the first
   device they find, which would miss one swapped for a different kind. */
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"
#include <sdcard/card_cmn.h>
#include <sdcard/card_io.h>
#include <sdcard/gcsd.h>

#include "flippydrive.h"

#define CACHE_PAGES 32
#define SECTORS_PER_PAGE 8
#define MAX_PARTITIONS 4

static char flash_label[64] = "FlippyDrive internal flash";

const Place storage_places[] = {
	{ "carda:/", "Slot A" },
	{ "sp1:/", "Serial Port 1" },
	{ "cardb:/", "Slot B" },
	{ "sp2:/", "Serial Port 2" },
	{ "dvd:/", "Disc drive (GC Loader)" },
	{ "fldrv:/", "FlippyDrive SD card" },
	{ "fdffs:/", flash_label },
};
const int storage_place_count = sizeof storage_places / sizeof storage_places[0];

/* Slot A and Serial Port 1 come first and are connected together, see
   connect_shared(). */
enum { SLOT_A, PORT_1, SHARED_COUNT };

/* What may be connected at each place after those, except those of the
   FlippyDrive, which come last and have a driver of their own. Smart memory
   cards such as FlipperMCE are tried before SD adapters, a group that includes
   USB Dolphin. */
static DISC_INTERFACE *const interfaces[][2] = {
	{ &__io_mmceb, &__io_gcsdb },
	{ &__io_mmce2, &__io_gcsd2 },
	{ &__io_gcode, NULL },
};
#define DISK_COUNT (SHARED_COUNT + (int)(sizeof interfaces / sizeof interfaces[0]))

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
	/* Further partitions are called carda2, carda3 and so on. */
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
	DISC_INTERFACE *const *tried = interfaces[place - SHARED_COUNT];
	char name[16];
	drive_name(place, name);
	for (int i = 0; i < 2 && tried[i]; i++)
		if (connect_interface(name, tried[i]))
			return true;
	return false;
}

/* The library has one SD driver for Slot A and Serial Port 1. It finds a card
   in one of them, Slot A first, and says which. A smart memory card in Slot A
   has a driver of its own, so it can be used beside an SD card in Serial
   Port 1. Both drives must be disconnected before this, or the same card could
   be connected under two names. */
static void connect_shared(void) {
	char slot_a[16], port_1[16];
	drive_name(SLOT_A, slot_a);
	drive_name(PORT_1, port_1);
	bool smart = connect_interface(slot_a, &__io_mmcea);

	/* The port can only be chosen while the driver is stopped, and a failed
	   connection can leave it running. */
	__io_gcsda.shutdown(&__io_gcsda);
	sdgecko_setDevice(EXI_CHANNEL_0, EXI_DEVICE_0);
	if (!__io_gcsda.startup(&__io_gcsda))
		return;
	bool in_port_1 = __io_gcsda.features & FEATURE_GAMECUBE_PORT1;
	if ((smart && !in_port_1) || !connect_interface(in_port_1 ? port_1 : slot_a, &__io_gcsda))
		__io_gcsda.shutdown(&__io_gcsda);
}

static bool holds(int place, const char *path) {
	const char *root = storage_places[place].path;
	return !path[0] || strncmp(path, root, strlen(root)) == 0;
}

/* What the disc port answered when asked: a GC Loader, a FlippyDrive, or
   neither. Asking can spin up an ordinary disc drive, and with nothing on the
   port it takes 10 seconds to fail, so the answer is kept until the user
   refreshes. The lid is not looked at: a GC Loader's own start-up still refuses
   an open lid, so closing it and refreshing is enough. */
static enum { NOT_ASKED, NEITHER, GC_LOADER, FLIPPYDRIVE } disc_port;

static void ask_disc_port(void) {
	static dvddrvinfo info ATTRIBUTE_ALIGN(32);
	dvdcmdblk block;
	DVD_Init();
	DVD_Reset(DVD_RESETNONE);
	disc_port = NEITHER;
	if (DVD_Inquiry(&block, &info) < 0)
		return;
	/* The dates libogc2 and the FlippyDrive driver look for. */
	if (info.rel_date == 0x20196c64)
		disc_port = GC_LOADER;
	else if (info.rel_date == 0x20220426)
		disc_port = FLIPPYDRIVE;
}

void storage_look_again(void) {
	disc_port = NOT_ASKED;
}

void storage_refresh(const char *path) {
	dvmRegisterFsDriver(&g_vfatFsDriver);
	dvmRegisterFsDriver(&g_exfatFsDriver);
	if (holds(SLOT_A, path) || holds(PORT_1, path)) {
		disconnect(SLOT_A);
		disconnect(PORT_1);
		connect_shared();
	}
	for (int i = SHARED_COUNT; i < DISK_COUNT; i++) {
		if (holds(i, path)) {
			bool loader = interfaces[i - SHARED_COUNT][0] == &__io_gcode;
			disconnect(i);
			if (loader && disc_port == NOT_ASKED)
				ask_disc_port();
			if (!loader || disc_port == GC_LOADER)
				connect(i);
		}
	}
	/* The disc port was asked above, as an empty path holds dvd:/ too. */
	const char *version = !path[0] && disc_port == FLIPPYDRIVE ? flippydrive_connect() : NULL;
	if (version)
		snprintf(flash_label, sizeof flash_label, "FlippyDrive internal flash (firmware %s)", version);
}

void storage_close(void) {
	for (int i = 0; i < DISK_COUNT; i++)
		disconnect(i);
}
