/* Makes the FlippyDrive's storage available to the standard file functions:
   its SD card as fldrv:/ and its internal flash as fdffs:/. */
#ifndef CUBICLE_FLIPPYDRIVE_H
#define CUBICLE_FLIPPYDRIVE_H

/* Looks for a FlippyDrive and returns its firmware version, such as "1.4.6", or
   NULL if there is none. May be called again to look once more. Nothing read
   from the drive is remembered, so a swapped card needs no refreshing. */
const char *flippydrive_connect(void);

#endif
