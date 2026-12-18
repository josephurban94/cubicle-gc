/* Drives where files can be stored. */
#ifndef CUBICLE_STORAGE_H
#define CUBICLE_STORAGE_H

typedef struct {
	const char *path; /* ends in a slash */
	const char *label;
} Place;

extern const Place storage_places[];
extern const int storage_place_count;

/* Reconnects the drive that holds path, or every drive if path is empty. This
   notices a swapped card and forgets everything remembered about the old one,
   so the next read comes from the card itself. */
void storage_refresh(const char *path);

/* Call when the user asks for a refresh. Until then, the disc port is not
   asked again what is on it, because asking can spin up a disc drive and takes
   10 seconds with nothing there. */
void storage_look_again(void);

/* Disconnects every drive. */
void storage_close(void);

#endif
