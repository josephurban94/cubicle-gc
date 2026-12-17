#include "storage.h"

#include <fat.h>

/* The names libogc2 gives each port. SD adapters and USB Dolphin both appear
   as ordinary drives. */
const Place storage_places[] = {
	{ "carda:/", "Slot A / Serial Port 1" },
	{ "cardb:/", "Slot B" },
	{ "sd:/", "Serial Port 2 (SD2SP2)" },
	{ "dvd:/", "Disc drive (GC Loader)" },
};
const int storage_place_count = sizeof storage_places / sizeof storage_places[0];

void storage_mount(void) {
	fatDeinit();
	fatInitDefault();
}
