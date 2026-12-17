/* Parts of app.c that paste.c also uses. */
#ifndef CUBICLE_APP_INTERNAL_H
#define CUBICLE_APP_INTERNAL_H

#include "app.h"

/* Shows the folder being browsed. Falls back to the list of devices if it is gone. */
void show_folder(App *app);
/* The same, after reading the drive again. */
void browse(App *app, Task task);
void select_name(App *app, const char *name);
void ask_name(App *app, Naming naming, const char *suggestion);

/* Which device a path is on, or -1 for the list of devices. */
int device_of(const char *path);

/* Only ENOENT from stat() means that a name is free. After any other error
   something may have it, and must not be replaced without asking. */
#define NAME_UNKNOWN "The drive could not check that name"

bool same_item(const struct stat *a, const struct stat *b);
/* False if the card was swapped or something else changed the open file. */
bool file_is_same(const App *app);
/* Call after moving something, with what file_is_same() said before. */
void follow_move(App *app, const char *from, const char *to, bool own_file);

#endif
