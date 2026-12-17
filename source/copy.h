/* Copies and moves files and folders, and proves that they arrived intact. */
#ifndef CUBICLE_COPY_H
#define CUBICLE_COPY_H

#include <stdbool.h>

/* Called often while copying. Returns false to stop. */
typedef bool (*CopyProgress)(void *context, bool checking, int percent);

/* Reconnects the drives that hold both paths, the same drive only once. */
void refresh_drives(const char *a, const char *b);

/* True if path is somewhere inside the folder. */
bool path_is_inside(const char *path, const char *folder);

/* Copies a file, or a folder and everything in it. The caller must refresh the
   drives first, and check that nothing has the new name yet. With replace, a file
   has that name, and it is deleted once the copy is known to be right.

   The copy has a temporary name until all of it has been read back from the
   drive and compared with the original. If anything goes wrong it is deleted,
   and a message for the user is returned. Returns NULL on success. */
const char *copy_item(const char *from, const char *to, bool is_dir, bool replace, CopyProgress progress, void *context);

/* The same for moving within one drive, which only changes where the item is
   listed. Its contents are read before and after to prove that they survived. If
   moved is set to true, the item has moved even if there is a message. */
const char *move_item(const char *from, const char *to, bool is_dir, bool replace, CopyProgress progress, void *context, bool *moved);

#endif
