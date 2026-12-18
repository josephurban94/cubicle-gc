/* A list to choose from: the menu, a folder or a question. */
#ifndef CUBICLE_LIST_H
#define CUBICLE_LIST_H

#include <stdbool.h>

typedef struct {
	char *name;
	bool is_dir;
} ListItem;

typedef struct {
	ListItem *items;
	int count;
	int capacity;
	int selected;
} List;

void list_clear(List *l);
/* False if there is not enough memory. */
bool list_add(List *l, const char *name, bool is_dir);
/* Moves one step with wrapping, or several steps stopping at the ends. */
void list_move(List *l, int steps);
/* Adds the contents of a folder, sorted with folders first. False if it cannot
   be opened. Sets complete to false if anything in it is missing from the list. */
bool list_add_folder(List *l, const char *path, bool *complete);
/* The card's library drops dots and spaces from the end of a name when looking
   it up, so such a name would reach a different item. */
bool name_is_unusable(const char *name);
#define INSIDE_UNUSABLE "Something inside has a name ending in a dot or space"

#endif
