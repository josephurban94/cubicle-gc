/* Loading and saving text files, and changing what is in a folder. */
#ifndef CUBICLE_FILE_H
#define CUBICLE_FILE_H

#include "buffer.h"

#define FILE_MAX_SIZE (4 * 1024 * 1024)
#define FILE_PATH_SIZE 1024

/* A power cut while renaming can leave one file under two names. Deleting or
   replacing either would free the other's space. Returns a message if a and b
   are such names; files that are empty or on FlippyDrive are never found. */
const char *file_twins(const char *a, const char *b);

/* Finds an unused name for a file that will later be renamed to path: the same
   with ~ added, and a number if needed. A very long name is cut short first. A
   file that already has such a name may be someone's only copy, so it is never
   reused, and if it is another name for path, a message is returned. Returns
   NULL, or a message. */
const char *temporary_name(const char *path, char name[FILE_PATH_SIZE]);

/* These return NULL on success, or a short message for the user. */

/* Fills an uninitialized buffer. Refuses files that are not text. Windows line endings are converted, and crlf
   tells file_save() to put them back. */
const char *file_load(const char *path, Buffer *b, bool *crlf);

/* The old file is only removed once the new one has been read back from the drive
   and is right. This reconnects the drive. */
const char *file_save(const char *path, const Buffer *b, bool crlf);

/* The caller must check that nothing has the new name yet. */
const char *file_create(const char *path);
const char *folder_create(const char *path);
const char *item_rename(const char *from, const char *to); /* file or folder */

/* Deletes a file, or a folder and everything in it. Stops at the first error. A
   file is refused if it is the same file as its name with or without ~. */
const char *item_delete(const char *path, bool is_dir);

#endif
