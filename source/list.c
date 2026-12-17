#include "list.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

void list_clear(List *l) {
	for (int i = 0; i < l->count; i++)
		free(l->items[i].name);
	free(l->items);
	memset(l, 0, sizeof *l);
}

void list_add(List *l, const char *name, bool is_dir) {
	if (l->count == l->capacity) {
		int capacity = l->capacity ? l->capacity * 2 : 32;
		ListItem *items = realloc(l->items, capacity * sizeof *items);
		if (!items)
			return;
		l->items = items;
		l->capacity = capacity;
	}
	char *copy = strdup(name);
	if (copy)
		l->items[l->count++] = (ListItem){ copy, is_dir };
}

void list_move(List *l, int steps) {
	if (!l->count)
		return;
	if (steps == 1 || steps == -1) {
		l->selected = (l->selected + steps + l->count) % l->count;
		return;
	}
	l->selected += steps;
	if (l->selected < 0)
		l->selected = 0;
	if (l->selected >= l->count)
		l->selected = l->count - 1;
}

static int compare(const void *a, const void *b) {
	const ListItem *x = a, *y = b;
	if (x->is_dir != y->is_dir)
		return y->is_dir - x->is_dir;
	return strcasecmp(x->name, y->name);
}

bool list_add_folder(List *l, const char *path) {
	DIR *dir = opendir(path);
	if (!dir)
		return false;

	int first = l->count;
	struct dirent *entry;
	while ((entry = readdir(dir))) {
		if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0)
			continue;
		bool is_dir = entry->d_type == DT_DIR;
		if (entry->d_type == DT_UNKNOWN) {
			char full[1024];
			struct stat st;
			snprintf(full, sizeof full, "%s%s", path, entry->d_name);
			is_dir = stat(full, &st) == 0 && S_ISDIR(st.st_mode);
		}
		list_add(l, entry->d_name, is_dir);
	}
	closedir(dir);
	if (l->count > first)
		qsort(l->items + first, l->count - first, sizeof *l->items, compare);
	return true;
}
