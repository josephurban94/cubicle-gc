/* Places where files can be stored. */
#ifndef CUBICLE_STORAGE_H
#define CUBICLE_STORAGE_H

typedef struct {
	const char *path;
	const char *label;
} Place;

extern const Place storage_places[];
extern const int storage_place_count;

/* Finds connected devices, including any swapped since the last call. */
void storage_mount(void);

#endif
