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
void list_add(List *l, const char *name, bool is_dir);
/* Moves one step with wrapping, or several steps stopping at the ends. */
void list_move(List *l, int steps);
/* Adds the contents of a folder, sorted with folders first. */
bool list_add_folder(List *l, const char *path);

#endif
