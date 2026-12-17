#include "app.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "copy.h"
#include "file.h"
#include "storage.h"

#define SAVE_HERE "[Save in this folder]"
#define PAGE_STEP 10

enum { MENU_OPEN, MENU_SAVE, MENU_SAVE_AS, MENU_NEW, MENU_SHAPE, MENU_EXIT };

const char *path_name(const char *path) {
	const char *slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

bool app_init(App *app) {
	memset(app, 0, sizeof *app);
	kb_init(&app->keyboard);
	app->history_count = 1; /* the list of devices */
	return ed_init(&app->doc) && ed_init(&app->name);
}

static void forget_originals(App *app) {
	for (int i = 0; i < app->original_count; i++) {
		free(app->originals[i].from);
		free(app->originals[i].to);
	}
	free(app->originals);
	app->originals = NULL;
	app->original_count = 0;
}

void app_free(App *app) {
	ed_free(&app->doc);
	ed_free(&app->name);
	list_clear(&app->list);
	list_clear(&app->paste_items);
	forget_originals(app);
}

static void show_menu(App *app) {
	int selected = app->screen == SCREEN_MENU ? app->list.selected : 0;
	app->screen = SCREEN_MENU;
	list_clear(&app->list);
	list_add(&app->list, "Open", false);
	list_add(&app->list, "Save", false);
	list_add(&app->list, "Save as", false);
	list_add(&app->list, "New", false);
	list_add(&app->list, app->wide ? "TV shape: 16:9" : "TV shape: 4:3", false);
	list_add(&app->list, "Exit", false);
	app->list.selected = selected;
}

static void show_devices(App *app) {
	app->folder[0] = '\0';
	list_clear(&app->list);
	for (int i = 0; i < storage_place_count; i++) {
		DIR *dir = opendir(storage_places[i].path);
		if (dir) {
			closedir(dir);
			list_add(&app->list, storage_places[i].label, true);
		}
	}
	if (!app->list.count)
		app->message = "No drives found. Press Y to look again";
}

/* Falls back to the list of devices if the folder is gone. */
static void show_folder(App *app) {
	list_clear(&app->list);
	if (app->folder[0]) {
		if (app->task == TASK_SAVE)
			list_add(&app->list, SAVE_HERE, false);
		bool complete;
		if (list_add_folder(&app->list, app->folder, &complete)) {
			if (!complete)
				app->message = "Some of this folder could not be read";
			return;
		}
		app->message = "That folder is no longer there";
	}
	show_devices(app);
}

static void select_name(App *app, const char *name) {
	for (int i = 0; i < app->list.count; i++)
		if (strcmp(app->list.items[i].name, name) == 0)
			app->list.selected = i;
}

/* Reads the drive again, keeping the same item selected if it still exists. */
static void refresh_browser(App *app) {
	char selected[PATH_SIZE] = "";
	if (app->list.count)
		snprintf(selected, sizeof selected, "%s", app->list.items[app->list.selected].name);
	storage_refresh(app->folder);
	show_folder(app);
	select_name(app, selected);
}

/* Which device a path is on, or -1 for the list of devices. */
static int device_of(const char *path) {
	for (int i = 0; i < storage_place_count; i++)
		if (strncmp(path, storage_places[i].path, strlen(storage_places[i].path)) == 0)
			return i;
	return -1;
}

/* Changes folder. If the old one is somewhere inside the new one, the item that
   leads back to it is selected. */
static void go_to(App *app, const char *path) {
	char old[PATH_SIZE];
	strcpy(old, app->folder);
	strcpy(app->folder, path);
	int old_device = device_of(old);
	if (path[0] && device_of(path) != old_device)
		storage_refresh(path);
	show_folder(app);

	size_t len = strlen(app->folder);
	if (!len && old_device >= 0) {
		select_name(app, storage_places[old_device].label);
	} else if (len && strncmp(old, app->folder, len) == 0) {
		char *child = old + len;
		child[strcspn(child, "/")] = '\0';
		select_name(app, child);
	}
}

/* Goes to a folder the user chose, which Back can return from. */
static void visit(App *app, const char *path) {
	if (app->history_pos == HISTORY_SIZE - 1)
		memmove(app->history[0], app->history[1], sizeof app->history - sizeof app->history[0]);
	else
		app->history_pos++;
	strcpy(app->history[app->history_pos], path);
	app->history_count = app->history_pos + 1;
	go_to(app, path);
}

/* Back is -1 and Forward is 1. */
static void move_in_history(App *app, int step) {
	int pos = app->history_pos + step;
	if (pos < 0 || pos >= app->history_count)
		return;
	app->history_pos = pos;
	go_to(app, app->history[pos]);
}

static void browse(App *app, Task task) {
	app->task = task;
	app->screen = SCREEN_BROWSE;
	storage_refresh(app->folder);
	show_folder(app);
}

/* Remembers what the document's file looks like, to recognise it later. */
static void note_file(App *app) {
	struct stat st;
	bool found = stat(app->path, &st) == 0;
	app->file_size = found ? st.st_size : -1;
	app->file_time = found ? st.st_mtime : 0;
}

/* False if the card was swapped or something else changed the file. */
static bool file_is_same(const App *app) {
	struct stat st;
	return stat(app->path, &st) == 0 && st.st_size == app->file_size && st.st_mtime == app->file_time;
}

static bool target_path(const App *app, char path[PATH_SIZE]) {
	return snprintf(path, PATH_SIZE, "%s%s", app->folder, app->target) < PATH_SIZE;
}

static bool same_item(const struct stat *a, const struct stat *b) {
	return S_ISDIR(a->st_mode) == S_ISDIR(b->st_mode) && a->st_size == b->st_size && a->st_mtime == b->st_mtime;
}

/* False if the card was swapped since the user chose the item. The caller must
   refresh the drive first. */
static bool target_is_same(const App *app, const char *path) {
	struct stat st;
	return stat(path, &st) == 0 && same_item(&st, &app->target_stat);
}

static void add_action(App *app, Action action, const char *label) {
	app->actions[app->list.count] = action;
	list_add(&app->list, label, false);
}

static void show_actions(App *app) {
	if (!app->folder[0]) {
		app->message = "Choose a drive first";
		return;
	}
	bool on_item = app->list.count && !(app->task == TASK_SAVE && app->list.selected == 0);
	snprintf(app->target, sizeof app->target, "%s", on_item ? app->list.items[app->list.selected].name : "");
	app->target_pos = app->list.selected;
	char path[PATH_SIZE];
	if (on_item && (!target_path(app, path) || stat(path, &app->target_stat) != 0)) {
		app->message = "Could not read it. Press Y to refresh";
		return;
	}
	app->screen = SCREEN_ACTIONS;
	list_clear(&app->list);
	if (on_item) {
		add_action(app, ACTION_COPY, "Copy");
		add_action(app, ACTION_CUT, "Cut");
	}
	if (app->clipboard[0]) {
		char label[PATH_SIZE + 8];
		snprintf(label, sizeof label, "Paste %s", path_name(app->clipboard));
		add_action(app, ACTION_PASTE, label);
	}
	add_action(app, ACTION_NEW_FILE, "New file");
	add_action(app, ACTION_NEW_FOLDER, "New folder");
	if (on_item) {
		add_action(app, ACTION_RENAME, "Rename");
		add_action(app, ACTION_DELETE, "Delete");
	}
}

static void ask_delete(App *app) {
	app->screen = SCREEN_DELETE;
	list_clear(&app->list);
	list_add(&app->list, "Cancel", false);
	list_add(&app->list, "Delete", false);
}

static void delete_target(App *app) {
	char path[PATH_SIZE];
	const char *error = "The card has changed, so nothing was deleted";
	app->message = "Deleting. Do not turn off the console";
	if (app->redraw)
		app->redraw(app);
	app->message = NULL;

	storage_refresh(app->folder);
	if (target_path(app, path) && target_is_same(app, path)) {
		bool own_file = file_is_same(app);
		error = item_delete(path, S_ISDIR(app->target_stat.st_mode));
		/* The text in the editor is now the only copy. */
		if (own_file && !file_is_same(app))
			app->doc.modified = true;
	}
	browse(app, app->task);
	if (error) {
		select_name(app, app->target);
		app->message = error;
	} else if (app->list.count) {
		app->list.selected = app->target_pos < app->list.count ? app->target_pos : app->list.count - 1;
	}
}

static void confirm(App *app, Task task) {
	app->task = task;
	app->screen = SCREEN_CONFIRM;
	list_clear(&app->list);
	list_add(&app->list, "Cancel", false);
	list_add(&app->list, task == TASK_SAVE ? "Replace it" : task == TASK_RESAVE ? "Save anyway" : "Discard changes", false);
}

static void new_document(App *app) {
	Editor empty;
	if (!ed_init(&empty)) {
		app->message = "Not enough memory";
		return;
	}
	ed_free(&app->doc);
	app->doc = empty;
	app->path[0] = '\0';
	app->crlf = false;
	app->screen = SCREEN_EDIT;
}

static void open_file(App *app, const char *path) {
	Editor loaded = { 0 };
	bool crlf;
	storage_refresh(path);
	const char *error = file_load(path, &loaded.buf, &crlf);
	if (error) {
		/* The list may be out of date, so show what is really there. */
		refresh_browser(app);
		app->message = error;
		return;
	}
	ed_free(&app->doc);
	app->doc = loaded;
	app->crlf = crlf;
	strcpy(app->path, path);
	note_file(app);
	app->screen = SCREEN_EDIT;
}

/* The caller must refresh the drive first. */
static void save_file(App *app, const char *path) {
	app->screen = SCREEN_EDIT;
	app->message = file_save(path, &app->doc.buf, app->crlf);
	if (app->message)
		return;
	if (path != app->path)
		strcpy(app->path, path);
	note_file(app);
	app->doc.modified = false;
	app->message = "Saved";
}

/* Carries out a task once nothing unsaved stands in the way. */
static void begin(App *app, Task task) {
	switch (task) {
	case TASK_OPEN:
	case TASK_SAVE: browse(app, task); break;
	case TASK_RESAVE:
		storage_refresh(app->path);
		save_file(app, app->path);
		break;
	case TASK_NEW: new_document(app); break;
	case TASK_EXIT: app->quit = true; break;
	}
}

static void begin_or_confirm(App *app, Task task) {
	if (app->doc.modified)
		confirm(app, task);
	else
		begin(app, task);
}

static void ask_name(App *app, Naming naming, const char *suggestion) {
	Editor *name = &app->name;
	app->naming = naming;
	app->screen = SCREEN_NAME;
	buf_delete(&name->buf, 0, buf_len(&name->buf));
	name->cursor = name->goal_col = name->top = name->left = 0;
	for (const char *c = suggestion; *c; c++)
		ed_insert(name, *c);
	/* Leave the cursor where typing a name is most useful. */
	if (suggestion[0] == '.')
		ed_home(name);
}

void name_folder(const App *app, char folder[PATH_SIZE]) {
	strcpy(folder, app->folder);
	if (app->naming == NAME_PASTE) {
		const char *name = app->paste_items.items[app->paste_items.count - 1].name;
		if (snprintf(folder, PATH_SIZE, "%s%s", app->paste_to, name) < PATH_SIZE)
			strrchr(folder, '/')[1] = '\0';
	}
}

/* Builds the full path typed on the name screen. */
static bool typed_path(App *app, char path[PATH_SIZE]) {
	char folder[PATH_SIZE];
	name_folder(app, folder);
	size_t folder_len = strlen(folder);
	size_t len = buf_len(&app->name.buf);
	if (len == 0 || len > 255 || folder_len + len >= PATH_SIZE) {
		app->message = len ? "The name is too long" : "Type a name first";
		return false;
	}
	memcpy(path, folder, folder_len);
	for (size_t i = 0; i < len; i++) {
		char c = buf_at(&app->name.buf, i);
		if (strchr("\\/:*?\"<>|\t", c)) {
			app->message = "Names cannot contain \\ / : * ? \" < > |";
			return false;
		}
		path[folder_len + i] = c;
	}
	path[folder_len + len] = '\0';
	return true;
}

/* Updates a path to something that was renamed or is inside it. */
static void follow_rename(char path[PATH_SIZE], const char *from, const char *to) {
	size_t from_len = strlen(from);
	char new_path[PATH_SIZE];
	if (strncasecmp(path, from, from_len) != 0 || (path[from_len] && path[from_len] != '/'))
		return;
	if (snprintf(new_path, sizeof new_path, "%s%s", to, path + from_len) < PATH_SIZE)
		strcpy(path, new_path);
}

/* Call after moving something, with what file_is_same() said before. */
static void follow_move(App *app, const char *from, const char *to, bool own_file) {
	for (int i = 0; i < app->history_count; i++)
		follow_rename(app->history[i], from, to);
	if (own_file) {
		follow_rename(app->path, from, to);
		note_file(app);
	}
}

static const char *rename_target(App *app, const char *to) {
	char from[PATH_SIZE];
	if (!target_path(app, from) || !target_is_same(app, from))
		return "The card has changed, so nothing was renamed";
	if (strcmp(from, to) == 0)
		return NULL;
	/* Only the drive can tell whether capital letters alone may change. */
	struct stat st;
	if (strcasecmp(from, to) != 0 && stat(to, &st) == 0)
		return "That name is already taken";

	bool own_file = file_is_same(app);
	const char *error = item_rename(from, to);
	if (error)
		return error;
	follow_move(app, from, to, own_file);
	follow_rename(app->clipboard, from, to);
	return NULL;
}

static const char *create(Naming what, const char *path) {
	struct stat st;
	if (stat(path, &st) == 0)
		return "That name is already taken";
	return what == NAME_NEW_FOLDER ? folder_create(path) : file_create(path);
}

static ListItem *paste_item(App *app) {
	return &app->paste_items.items[app->paste_items.count - 1];
}

static void paste_item_done(App *app) {
	free(paste_item(app)->name);
	app->paste_items.count--;
}

static bool paste_paths(App *app, char from[PATH_SIZE], char to[PATH_SIZE]) {
	const char *name = paste_item(app)->name;
	return snprintf(from, PATH_SIZE, "%s%s", app->paste_from, name) < PATH_SIZE &&
	       snprintf(to, PATH_SIZE, "%s%s", app->paste_to, name) < PATH_SIZE;
}

static bool show_progress(void *context, bool checking, int percent) {
	App *app = context;
	const char *name = paste_item(app)->name;
	snprintf(app->progress, sizeof app->progress, "%s %.24s %d%%   Hold B to stop", checking ? "Checking" : "Copying",
	         path_name(name[0] ? name : app->paste_from), percent);
	app->message = app->progress;
	return !app->redraw || !app->redraw(app);
}

static bool note_original(App *app, const char *from, const char *to, bool merged) {
	Original *originals = realloc(app->originals, (app->original_count + 1) * sizeof *originals);
	if (!originals)
		return false;
	app->originals = originals;
	Original *o = &originals[app->original_count];
	*o = (Original){ .from = strdup(from), .to = strdup(to), .merged = merged };
	if (!o->from || !o->to || stat(from, &o->stat) != 0) {
		free(o->from);
		free(o->to);
		return false;
	}
	app->original_count++;
	return true;
}

/* Finishes a move, once everything has been copied and checked. */
static const char *delete_originals(App *app) {
	const char *error = NULL;
	if (app->original_count) {
		app->message = "Deleting the originals. Do not turn off the console";
		if (app->redraw)
			app->redraw(app);
		storage_refresh(app->paste_from);
	}
	/* Backwards, so that merged folders come after what was in them. */
	for (int i = app->original_count - 1; i >= 0 && !error; i--) {
		const Original *o = &app->originals[i];
		struct stat st;
		bool found = stat(o->from, &st) == 0, own_file = file_is_same(app);
		if (o->merged) {
			/* Anything that was skipped is still in it, and then it stays. */
			if (found && S_ISDIR(st.st_mode) && rmdir(o->from) == 0)
				follow_move(app, o->from, o->to, own_file);
		} else if (!found || !same_item(&st, &o->stat)) {
			error = "Copied. The card has changed, so originals were kept";
		} else if (item_delete(o->from, S_ISDIR(st.st_mode)) != NULL) {
			error = "Copied, but some originals could not be deleted";
		} else {
			follow_move(app, o->from, o->to, own_file);
		}
	}
	return error;
}

static void finish_paste(App *app, const char *error) {
	const char *unfinished = NULL;
	list_clear(&app->paste_items);
	if (app->cut && !error)
		unfinished = delete_originals(app);
	forget_originals(app);
	struct stat st;
	if (app->cut && app->pasted && stat(app->clipboard, &st) != 0)
		app->clipboard[0] = '\0';

	browse(app, app->task);
	select_name(app, app->pasted ? path_name(app->paste_to) : app->target);
	app->message = app->progress;
	bool moved = app->cut && (app->same_drive || !error);
	if (error && app->pasted)
		snprintf(app->progress, sizeof app->progress, "%s %d, then: %s", moved ? "Moved" : "Copied", app->pasted, error);
	else if (error || unfinished)
		app->message = error ? error : unfinished;
	else if (!app->pasted)
		app->message = moved ? "Nothing was moved" : "Nothing was copied";
	else if (app->skipped)
		snprintf(app->progress, sizeof app->progress, "%s and checked. Skipped: %d", moved ? "Moved" : "Copied", app->skipped);
	else
		app->message = moved ? "Moved and checked" : "Copied and checked";
}

/* Copies or moves the next item, and takes it off the list. */
static const char *paste_next(App *app, const char *from, const char *to, bool replace) {
	bool is_dir = paste_item(app)->is_dir;
	const char *error;
	if (app->cut && app->same_drive) {
		bool moved, own_file = file_is_same(app);
		error = move_item(from, to, is_dir, replace, show_progress, app, &moved);
		if (moved)
			follow_move(app, from, to, own_file);
	} else if (app->cut && !note_original(app, from, to, false)) {
		error = "Could not read the original";
	} else {
		error = copy_item(from, to, is_dir, replace, show_progress, app);
	}
	if (!error) {
		app->pasted++;
		paste_item_done(app);
	}
	return error;
}

static void add_choice(App *app, Choice choice, const char *label) {
	app->choices[app->list.count] = choice;
	list_add(&app->list, label, false);
}

static void ask_about_taken(App *app) {
	char from[PATH_SIZE], to[PATH_SIZE];
	bool is_dir = paste_item(app)->is_dir, merging = paste_item(app)->name[0];
	bool same_kind = is_dir == S_ISDIR(app->taken_stat.st_mode);
	bool itself = paste_paths(app, from, to) && strcasecmp(from, to) == 0;
	app->screen = SCREEN_TAKEN;
	list_clear(&app->list);
	add_choice(app, CHOICE_SKIP, "Skip");
	add_choice(app, CHOICE_RENAME, "Choose another name");
	if (same_kind && !itself)
		add_choice(app, is_dir ? CHOICE_MERGE : CHOICE_REPLACE, is_dir ? "Merge the folders" : "Overwrite");
	if (merging) {
		add_choice(app, CHOICE_SKIP_ALL, "Skip all");
		add_choice(app, CHOICE_REPLACE_ALL, "Overwrite all");
	}
}

/* Pastes what is inside the next folder instead of the folder itself. */
static const char *merge(App *app, const char *from) {
	char path[PATH_SIZE];
	List inside = { 0 };
	bool complete;
	const char *error = NULL;
	if (snprintf(path, sizeof path, "%s/", from) >= PATH_SIZE)
		return "A path is too long";
	if (!list_add_folder(&inside, path, &complete) || !complete)
		error = "Could not read the original";

	char *folder = strdup(paste_item(app)->name);
	if (!folder)
		error = "Not enough memory";
	paste_item_done(app);
	for (int i = inside.count - 1; i >= 0 && !error; i--) {
		if (snprintf(path, sizeof path, "%s/%s", folder, inside.items[i].name) >= PATH_SIZE)
			error = "A path is too long";
		else if (!list_add(&app->paste_items, path, inside.items[i].is_dir))
			error = "Not enough memory";
	}
	free(folder);
	list_clear(&inside);
	return error;
}

/* Pastes until everything is done or the user must be asked something. The
   choice is for the next item only. */
static void continue_paste(App *app, Choice choice) {
	char from[PATH_SIZE], to[PATH_SIZE];
	const char *error = NULL;
	app->screen = SCREEN_BROWSE;
	show_folder(app);
	storage_refresh(app->paste_from);
	storage_refresh(app->paste_to);

	while (app->paste_items.count && !error) {
		bool is_dir = paste_item(app)->is_dir, merging = paste_item(app)->name[0], replace = false;
		if (!paste_paths(app, from, to)) {
			error = "A path is too long";
			break;
		}
		struct stat st;
		bool taken = stat(to, &st) == 0;
		/* Agreeing to merge a folder includes the folders inside it. */
		bool merge_too = taken && is_dir && S_ISDIR(st.st_mode) && merging;
		if (choice == CHOICE_SKIP || (taken && !merge_too && app->paste_all == CHOICE_SKIP)) {
			paste_item_done(app);
			app->skipped++;
			choice = CHOICE_ASK;
			continue;
		}
		if (taken) {
			bool both_files = !is_dir && !S_ISDIR(st.st_mode);
			if (is_dir && path_is_inside(to, from)) {
				error = "A folder cannot be put inside itself";
				break;
			}
			if ((choice == CHOICE_REPLACE || choice == CHOICE_MERGE) && !same_item(&st, &app->taken_stat)) {
				error = "The card has changed, so nothing was replaced";
				break;
			}
			if (choice == CHOICE_ASK)
				choice = app->paste_all;
			if (merge_too || choice == CHOICE_MERGE) {
				if (app->cut && !note_original(app, from, to, true))
					error = "Could not read the original";
				else
					error = merge(app, from);
				choice = CHOICE_ASK;
				continue;
			}
			replace = both_files && choice == CHOICE_REPLACE && strcasecmp(from, to) != 0;
			if (!replace) {
				app->taken_stat = st;
				ask_about_taken(app);
				return;
			}
		}
		choice = CHOICE_ASK;
		error = paste_next(app, from, to, replace);
	}
	finish_paste(app, error);
}

static void start_paste(App *app) {
	struct stat st;
	strcpy(app->paste_from, app->clipboard);
	list_clear(&app->paste_items);
	app->pasted = app->skipped = 0;
	app->cut = app->clipboard_cut;
	app->same_drive = device_of(app->clipboard) == device_of(app->folder);
	app->paste_all = CHOICE_ASK;
	storage_refresh(app->paste_from);
	if (stat(app->paste_from, &st) != 0)
		finish_paste(app, "What you copied is no longer there");
	else if (snprintf(app->paste_to, PATH_SIZE, "%s%s", app->folder, path_name(app->clipboard)) >= PATH_SIZE)
		finish_paste(app, "The path is too long");
	else if (!list_add(&app->paste_items, "", S_ISDIR(st.st_mode)))
		finish_paste(app, "Not enough memory");
	else
		continue_paste(app, CHOICE_ASK);
}

static void choose_for_taken(App *app) {
	Choice choice = app->choices[app->list.selected];
	if (choice == CHOICE_RENAME) {
		const char *name = paste_item(app)->name;
		ask_name(app, NAME_PASTE, path_name(name[0] ? name : app->paste_to));
		return;
	}
	if (choice == CHOICE_SKIP_ALL || choice == CHOICE_REPLACE_ALL) {
		app->paste_all = choice == CHOICE_SKIP_ALL ? CHOICE_SKIP : CHOICE_REPLACE;
		choice = CHOICE_ASK;
	}
	continue_paste(app, choice);
}

/* Pastes the next item under the name that was typed, then the rest. */
static void paste_as(App *app, const char *path) {
	char from[PATH_SIZE], to[PATH_SIZE];
	struct stat st;
	storage_refresh(app->paste_from);
	storage_refresh(path);
	if (stat(path, &st) == 0) {
		app->message = "That name is already taken. Choose another";
		return;
	}
	app->screen = SCREEN_BROWSE;
	show_folder(app);
	paste_paths(app, from, to);
	bool whole = !paste_item(app)->name[0];
	const char *error = paste_next(app, from, path, false);
	if (error) {
		finish_paste(app, error);
		return;
	}
	if (whole)
		strcpy(app->paste_to, path);
	continue_paste(app, CHOICE_ASK);
}

static void finish_name(App *app, bool replace) {
	char path[PATH_SIZE];
	struct stat st;
	if (!typed_path(app, path))
		return;
	if (app->naming == NAME_PASTE) {
		paste_as(app, path);
		return;
	}
	storage_refresh(path);
	if (app->naming != NAME_SAVE) {
		const char *error = app->naming == NAME_RENAME ? rename_target(app, path) : create(app->naming, path);
		if (error) {
			app->message = error;
			return;
		}
		browse(app, app->task);
		select_name(app, path_name(path));
		return;
	}
	if (stat(path, &st) == 0) {
		if (S_ISDIR(st.st_mode)) {
			app->message = "A folder already has that name";
			return;
		}
		bool own_file = strcmp(path, app->path) == 0 && file_is_same(app);
		if (!replace && !own_file) {
			confirm(app, TASK_SAVE);
			return;
		}
	}
	save_file(app, path);
}

static void choose_in_browser(App *app) {
	if (!app->list.count)
		return;
	const ListItem *item = &app->list.items[app->list.selected];

	if (!app->folder[0]) {
		for (int i = 0; i < storage_place_count; i++) {
			if (strcmp(item->name, storage_places[i].label) == 0) {
				visit(app, storage_places[i].path);
				return;
			}
		}
		return;
	}

	if (app->task == TASK_SAVE && app->list.selected == 0) {
		ask_name(app, NAME_SAVE, app->path[0] ? path_name(app->path) : ".txt");
		return;
	}
	char path[PATH_SIZE];
	if (snprintf(path, sizeof path, "%s%s%s", app->folder, item->name, item->is_dir ? "/" : "") >= PATH_SIZE) {
		app->message = "The path is too long";
	} else if (item->is_dir) {
		visit(app, path);
	} else if (app->task == TASK_SAVE) {
		ask_name(app, NAME_SAVE, item->name);
	} else {
		open_file(app, path);
	}
}

static void go_up(App *app) {
	if (!app->folder[0]) {
		app->screen = SCREEN_EDIT;
		return;
	}
	char parent[PATH_SIZE];
	strcpy(parent, app->folder);
	int device = device_of(parent);
	if (device < 0 || strcmp(parent, storage_places[device].path) == 0) {
		parent[0] = '\0';
	} else {
		parent[strlen(parent) - 1] = '\0';
		strrchr(parent, '/')[1] = '\0';
	}
	visit(app, parent);
}

/* Returns to the browser without doing anything. */
static void leave_actions(App *app) {
	app->screen = SCREEN_BROWSE;
	show_folder(app);
	select_name(app, app->target);
}

static void choose(App *app) {
	if (app->screen == SCREEN_BROWSE) {
		choose_in_browser(app);
	} else if (app->screen == SCREEN_ACTIONS) {
		switch (app->actions[app->list.selected]) {
		case ACTION_COPY:
		case ACTION_CUT:
			app->clipboard_cut = app->actions[app->list.selected] == ACTION_CUT;
			if (!target_path(app, app->clipboard))
				app->clipboard[0] = '\0';
			leave_actions(app);
			app->message = "Now press X in another folder to paste";
			break;
		case ACTION_PASTE: start_paste(app); break;
		case ACTION_NEW_FILE: ask_name(app, NAME_NEW_FILE, ".txt"); break;
		case ACTION_NEW_FOLDER: ask_name(app, NAME_NEW_FOLDER, ""); break;
		case ACTION_RENAME: ask_name(app, NAME_RENAME, app->target); break;
		case ACTION_DELETE: ask_delete(app); break;
		case ACTION_COUNT: break;
		}
	} else if (app->screen == SCREEN_TAKEN) {
		choose_for_taken(app);
	} else if (app->screen == SCREEN_DELETE) {
		if (app->list.selected == 1)
			delete_target(app);
		else
			leave_actions(app);
	} else if (app->screen == SCREEN_CONFIRM) {
		bool yes = app->list.selected == 1;
		if (app->task == TASK_SAVE) {
			app->screen = SCREEN_NAME;
			if (yes)
				finish_name(app, true);
		} else if (yes) {
			begin(app, app->task);
		} else {
			app->screen = SCREEN_EDIT;
		}
	} else {
		switch (app->list.selected) {
		case MENU_OPEN: begin_or_confirm(app, TASK_OPEN); break;
		case MENU_SAVE:
			if (!app->path[0]) {
				begin(app, TASK_SAVE);
				break;
			}
			storage_refresh(app->path);
			if (file_is_same(app))
				save_file(app, app->path);
			else
				confirm(app, TASK_RESAVE);
			break;
		case MENU_SAVE_AS: begin(app, TASK_SAVE); break;
		case MENU_NEW: begin_or_confirm(app, TASK_NEW); break;
		case MENU_SHAPE:
			app->wide = !app->wide;
			show_menu(app);
			break;
		case MENU_EXIT: begin_or_confirm(app, TASK_EXIT); break;
		}
	}
}

static void update_list(App *app, unsigned down, const Input *in) {
	if (repeat_update(&app->select_repeat, in->select)) {
		if (in->select == DIR_UP)
			list_move(&app->list, -1);
		if (in->select == DIR_DOWN)
			list_move(&app->list, 1);
	}
	if (repeat_update(&app->cursor_repeat, in->cursor)) {
		if (in->cursor == DIR_UP)
			list_move(&app->list, -PAGE_STEP);
		if (in->cursor == DIR_DOWN)
			list_move(&app->list, PAGE_STEP);
	}

	bool browsing = app->screen == SCREEN_BROWSE;
	if (browsing && down & BUTTON_Y) {
		refresh_browser(app);
	} else if (browsing && down & BUTTON_L) {
		move_in_history(app, -1);
	} else if (browsing && down & BUTTON_R) {
		move_in_history(app, 1);
	} else if (browsing && down & BUTTON_X) {
		show_actions(app);
	} else if (down & BUTTON_A) {
		choose(app);
	} else if (down & BUTTON_B) {
		if (browsing)
			go_up(app);
		else if (app->screen == SCREEN_ACTIONS || app->screen == SCREEN_DELETE)
			leave_actions(app);
		else if (app->screen == SCREEN_TAKEN)
			finish_paste(app, app->pasted ? "Stopped" : "Stopped. Nothing was copied");
		else if (app->screen == SCREEN_CONFIRM && app->task == TASK_SAVE)
			app->screen = SCREEN_NAME;
		else
			app->screen = SCREEN_EDIT;
	}
}

static void type(App *app, Editor *ed, char c) {
	if (c == '\n' && app->screen == SCREEN_NAME)
		finish_name(app, false);
	else if (!ed_insert(ed, c))
		app->message = "Not enough memory: nothing was added";
}

static void press_key(App *app, Editor *ed, Fire fire) {
	Key key = kb_selected(&app->keyboard);
	/* Holding A repeats text but must not flicker Shift or Symbols. */
	if (fire == FIRE_REPEAT && (key.type == KEY_SHIFT || key.type == KEY_LAYER))
		return;
	kb_press(&app->keyboard);
	if (key.type == KEY_DELETE)
		ed_delete(ed);
	else if (key.type == KEY_MENU && app->screen == SCREEN_NAME && app->naming == NAME_SAVE)
		browse(app, TASK_SAVE);
	else if (key.type == KEY_MENU && app->screen == SCREEN_NAME && app->naming == NAME_PASTE)
		ask_about_taken(app);
	else if (key.type == KEY_MENU && app->screen == SCREEN_NAME)
		leave_actions(app);
	else if (key.type == KEY_MENU)
		show_menu(app);
	else if (key.ch)
		type(app, ed, key.ch);
}

static void update_text(App *app, unsigned held, unsigned down, const Input *in) {
	Editor *ed = app->screen == SCREEN_NAME ? &app->name : &app->doc;
	Keyboard *kb = &app->keyboard;
	Direction dir = in->select;
	Fire fire;

	if (repeat_update(&app->select_repeat, dir))
		kb_move(kb, (dir == DIR_RIGHT) - (dir == DIR_LEFT), (dir == DIR_DOWN) - (dir == DIR_UP));
	if (repeat_update(&app->cursor_repeat, in->cursor)) {
		switch (in->cursor) {
		case DIR_LEFT: ed_left(ed); break;
		case DIR_RIGHT: ed_right(ed); break;
		case DIR_UP: ed_up(ed); break;
		case DIR_DOWN: ed_down(ed); break;
		case DIR_NONE: break;
		}
	}
	if (down & BUTTON_L)
		ed_home(ed);
	if (down & BUTTON_R)
		ed_end(ed);
	if (down & BUTTON_Y)
		kb_cycle_shift(kb);
	if (down & BUTTON_Z)
		kb_toggle_layer(kb);
	if (repeat_update(&app->b_repeat, held & BUTTON_B))
		ed_backspace(ed);
	if (repeat_update(&app->x_repeat, held & BUTTON_X))
		type(app, ed, ' ');

	/* These can change the screen, so at most one may act. */
	Fire start = repeat_update(&app->start_repeat, held & BUTTON_START);
	fire = repeat_update(&app->a_repeat, held & BUTTON_A);
	if (start)
		type(app, ed, '\n');
	else if (fire)
		press_key(app, ed, fire);
}

bool app_update(App *app, const Input *in) {
	app->ignored &= in->buttons;
	unsigned held = in->buttons & ~app->ignored;
	unsigned down = held & ~app->held_before;
	app->held_before = in->buttons;

	bool active = held || in->select != DIR_NONE || in->cursor != DIR_NONE;

	/* A new press clears the message. One still held must not, or it would
	   hide the message it has just caused. */
	bool moved = (in->select != DIR_NONE && in->select != (Direction)app->select_repeat.code) ||
	             (in->cursor != DIR_NONE && in->cursor != (Direction)app->cursor_repeat.code);
	if (down || moved)
		app->message = NULL;

	Screen before = app->screen;
	if (app->screen == SCREEN_EDIT || app->screen == SCREEN_NAME)
		update_text(app, held, down, in);
	else
		update_list(app, down, in);

	/* Whatever is held when the screen changes must not also act on the new one.
	   That may differ from this frame's input if the work took a while. */
	if (app->screen != before)
		app->ignored = ~0u;
	return active;
}
