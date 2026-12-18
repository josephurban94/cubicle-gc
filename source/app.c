#include "app.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "app_internal.h"
#include "file.h"
#include "paste.h"
#include "storage.h"

#define SAVE_HERE "[Save in this folder]"
#define PAGE_STEP 10
#define UNUSABLE_NAME "A name ending in a dot or space cannot be used here"

/* What the menu offers while editing, then what it offers in the browser. */
enum { MENU_SAVE, MENU_SAVE_AS, MENU_CLOSE, MENU_SHAPE, MENU_NEW, MENU_EXIT };
static const int browser_menu[] = { MENU_NEW, MENU_SHAPE, MENU_EXIT };

const char *path_name(const char *path) {
	const char *slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

bool app_init(App *app) {
	memset(app, 0, sizeof *app);
	kb_init(&app->keyboard);
	app->history_count = 1; /* the list of devices */
	app->screen = SCREEN_BROWSE;
	return ed_init(&app->doc) && ed_init(&app->name);
}

void app_free(App *app) {
	ed_free(&app->doc);
	ed_free(&app->name);
	list_clear(&app->list);
	paste_free(app);
}

static void show_menu(App *app) {
	int selected = app->screen == SCREEN_MENU ? app->list.selected : 0;
	const char *shape = app->wide ? "Aspect ratio: 16:9" : "Aspect ratio: 4:3";
	app->screen = SCREEN_MENU;
	list_clear(&app->list);
	if (app->editing) {
		list_add(&app->list, "Save", false);
		list_add(&app->list, "Save as", false);
		list_add(&app->list, "Close", false);
		list_add(&app->list, shape, false);
	} else {
		list_add(&app->list, "New document", false);
		list_add(&app->list, shape, false);
		list_add(&app->list, "Exit", false);
	}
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

void show_folder(App *app) {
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

void select_name(App *app, const char *name) {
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

int device_of(const char *path) {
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

/* Adds a folder to the history, which Back can return from. */
static void remember(App *app, const char *path) {
	if (app->history_pos == HISTORY_SIZE - 1)
		memmove(app->history[0], app->history[1], sizeof app->history - sizeof app->history[0]);
	else
		app->history_pos++;
	strcpy(app->history[app->history_pos], path);
	app->history_count = app->history_pos + 1;
}

/* Goes to a folder the user chose. */
static void visit(App *app, const char *path) {
	remember(app, path);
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

void browse(App *app, Task task) {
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

bool file_is_same(const App *app) {
	struct stat st;
	return stat(app->path, &st) == 0 && st.st_size == app->file_size && st.st_mtime == app->file_time;
}

#define FILE_UNKNOWN "The drive could not check the file. Nothing was saved"

/* What has this name now. All zero if nothing does. False if the drive could
   not tell, as only ENOENT means nothing has it. */
static bool look(const char *path, struct stat *st) {
	if (stat(path, st) == 0)
		return true;
	memset(st, 0, sizeof *st);
	return errno == ENOENT;
}

static bool target_path(const App *app, char path[PATH_SIZE]) {
	return snprintf(path, PATH_SIZE, "%s%s", app->folder, app->target) < PATH_SIZE;
}

bool same_item(const struct stat *a, const struct stat *b) {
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
	if (on_item && name_is_unusable(app->list.items[app->list.selected].name)) {
		app->message = UNUSABLE_NAME;
		return;
	}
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
	if (task == TASK_CLOSE)
		list_add(&app->list, "Save", false);
	list_add(&app->list, task == TASK_SAVE ? "Replace it" : task == TASK_RESAVE ? "Save anyway" : "Discard changes", false);
}

/* False, changing nothing, if there is not enough memory. */
static bool clear_document(App *app) {
	Editor empty;
	if (!ed_init(&empty)) {
		app->message = "Not enough memory";
		return false;
	}
	ed_free(&app->doc);
	app->doc = empty;
	app->path[0] = '\0';
	app->crlf = false;
	return true;
}

static void new_document(App *app) {
	if (!clear_document(app))
		return;
	app->editing = true;
	app->screen = SCREEN_EDIT;
}

/* Ends the document and browses the folder its file is in. */
static void close_document(App *app) {
	char folder[PATH_SIZE], name[PATH_SIZE];
	strcpy(folder, app->path);
	strcpy(name, path_name(folder));
	if (!clear_document(app))
		return;
	app->editing = false;
	if (folder[0]) {
		folder[strlen(folder) - strlen(name)] = '\0';
		if (strcmp(folder, app->folder) != 0)
			remember(app, folder);
		strcpy(app->folder, folder);
	}
	browse(app, TASK_OPEN);
	select_name(app, name);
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
	app->editing = true;
	app->screen = SCREEN_EDIT;
}

/* The caller must refresh the drive first. */
static void save_file(App *app, const char *path) {
	/* Close waits for this save only, whatever comes of it. */
	bool closing = app->closing;
	app->closing = false;
	app->screen = SCREEN_EDIT;
	app->message = file_save(path, &app->doc.buf, app->crlf);
	if (app->message)
		return;
	if (path != app->path)
		strcpy(app->path, path);
	note_file(app);
	app->doc.modified = false;
	app->message = "Saved";
	if (closing)
		close_document(app);
}

/* Asks first if the file is not the one that was opened. */
static void save(App *app) {
	if (!app->path[0]) {
		browse(app, TASK_SAVE);
		return;
	}
	storage_refresh(app->path);
	if (file_is_same(app)) {
		save_file(app, app->path);
	} else if (look(app->path, &app->taken_stat)) {
		confirm(app, TASK_RESAVE);
	} else {
		app->screen = SCREEN_EDIT;
		app->message = FILE_UNKNOWN;
	}
}

static void save_anyway(App *app) {
	/* The user agreed to replace what was there when asked, not this. */
	struct stat st;
	storage_refresh(app->path);
	if (!look(app->path, &st)) {
		app->screen = SCREEN_EDIT;
		app->message = FILE_UNKNOWN;
	} else if (same_item(&st, &app->taken_stat)) {
		save_file(app, app->path);
	} else {
		app->screen = SCREEN_EDIT;
		app->message = "The card has changed again, so nothing was saved";
	}
}

void ask_name(App *app, Naming naming, const char *suggestion) {
	Editor *name = &app->name;
	app->naming = naming;
	app->screen = SCREEN_NAME;
	buf_delete(&name->buf, 0, buf_len(&name->buf));
	name->cursor = name->line = name->goal_col = name->top = name->left = 0;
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
	if (name_is_unusable(path + folder_len)) {
		app->message = "Names cannot end in a dot or a space";
		return false;
	}
	return true;
}

/* Updates a path to something that was renamed or is inside it. Returns true if
   the path changed. */
static bool follow_rename(char path[PATH_SIZE], const char *from, const char *to) {
	size_t from_len = strlen(from);
	char new_path[PATH_SIZE];
	if (strncasecmp(path, from, from_len) != 0 || (path[from_len] && path[from_len] != '/'))
		return false;
	if (snprintf(new_path, sizeof new_path, "%s%s", to, path + from_len) >= PATH_SIZE)
		return false;
	strcpy(path, new_path);
	return true;
}

void follow_move(App *app, const char *from, const char *to, bool own_file) {
	for (int i = 0; i < app->history_count; i++)
		follow_rename(app->history[i], from, to);
	if (own_file && follow_rename(app->path, from, to))
		note_file(app);
}

static const char *rename_target(App *app, const char *to) {
	char from[PATH_SIZE];
	if (!target_path(app, from) || !target_is_same(app, from))
		return "The card has changed, so nothing was renamed";
	if (strcmp(from, to) == 0)
		return NULL;
	/* Only the drive can tell whether capital letters alone may change. */
	struct stat st;
	if (strcasecmp(from, to) != 0) {
		if (stat(to, &st) == 0)
			return "That name is already taken";
		if (errno != ENOENT)
			return NAME_UNKNOWN;
	}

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
	if (errno != ENOENT)
		return NAME_UNKNOWN;
	return what == NAME_NEW_FOLDER ? folder_create(path) : file_create(path);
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
	/* Close waits only for a save that goes ahead. */
	bool closing = app->closing;
	app->closing = false;
	bool found = stat(path, &st) == 0;
	if (!found && errno != ENOENT) {
		app->message = NAME_UNKNOWN;
		return;
	}
	/* The user agreed to replace the file that was there when asked. */
	if (replace && (!found || !same_item(&st, &app->taken_stat))) {
		app->message = "The card has changed, so nothing was replaced";
		return;
	}
	if (found) {
		if (S_ISDIR(st.st_mode)) {
			app->message = "A folder already has that name";
			return;
		}
		bool own_file = strcmp(path, app->path) == 0 && file_is_same(app);
		if (!replace && !own_file) {
			app->taken_stat = st;
			app->closing = closing;
			confirm(app, TASK_SAVE);
			return;
		}
	}
	app->closing = closing;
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
	if (name_is_unusable(item->name)) {
		app->message = UNUSABLE_NAME;
	} else if (snprintf(path, sizeof path, "%s%s%s", app->folder, item->name, item->is_dir ? "/" : "") >= PATH_SIZE) {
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
		/* Without a document, there is nothing to go back to. */
		if (app->task == TASK_SAVE)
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
			app->clipboard_stat = app->target_stat;
			if (!target_path(app, app->clipboard))
				app->clipboard[0] = '\0';
			leave_actions(app);
			app->message = "Now press X in another folder to paste";
			break;
		case ACTION_PASTE: paste_start(app); break;
		case ACTION_NEW_FILE: ask_name(app, NAME_NEW_FILE, ".txt"); break;
		case ACTION_NEW_FOLDER: ask_name(app, NAME_NEW_FOLDER, ""); break;
		case ACTION_RENAME: ask_name(app, NAME_RENAME, app->target); break;
		case ACTION_DELETE: ask_delete(app); break;
		case ACTION_COUNT: break;
		}
	} else if (app->screen == SCREEN_TAKEN) {
		paste_choose(app);
	} else if (app->screen == SCREEN_DELETE) {
		if (app->list.selected == 1)
			delete_target(app);
		else
			leave_actions(app);
	} else if (app->screen == SCREEN_CONFIRM) {
		int answer = app->list.selected; /* Cancel is first */
		if (app->task == TASK_SAVE) {
			app->screen = SCREEN_NAME;
			if (answer)
				finish_name(app, true);
			else
				app->closing = false;
		} else if (!answer) {
			app->screen = SCREEN_EDIT;
		} else if (app->task == TASK_RESAVE) {
			save_anyway(app);
		} else if (answer == 1) {
			app->closing = true;
			save(app);
		} else {
			close_document(app);
		}
	} else {
		switch (app->editing ? app->list.selected : browser_menu[app->list.selected]) {
		case MENU_SAVE: save(app); break;
		case MENU_SAVE_AS: browse(app, TASK_SAVE); break;
		case MENU_CLOSE:
			if (app->doc.modified)
				confirm(app, TASK_CLOSE);
			else
				close_document(app);
			break;
		case MENU_SHAPE:
			app->wide = !app->wide;
			show_menu(app);
			break;
		case MENU_NEW: new_document(app); break;
		case MENU_EXIT: app->quit = true; break;
		}
	}
}

/* B on a question does the same as Cancel. */
static void cancel(App *app) {
	app->list.selected = 0;
	choose(app);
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
		storage_look_again();
		refresh_browser(app);
	} else if (browsing && down & BUTTON_L) {
		move_in_history(app, -1);
	} else if (browsing && down & BUTTON_R) {
		move_in_history(app, 1);
	} else if (browsing && down & BUTTON_X) {
		show_actions(app);
	} else if (browsing && down & BUTTON_START && !app->editing) {
		/* B returns to this item, as from the actions. */
		snprintf(app->target, sizeof app->target, "%s", app->list.count ? app->list.items[app->list.selected].name : "");
		show_menu(app);
	} else if (down & BUTTON_A) {
		choose(app);
	} else if (down & BUTTON_B) {
		if (browsing)
			go_up(app);
		else if (app->screen == SCREEN_ACTIONS || app->screen == SCREEN_DELETE || (app->screen == SCREEN_MENU && !app->editing))
			leave_actions(app);
		else if (app->screen == SCREEN_TAKEN)
			paste_stop(app);
		else if (app->screen == SCREEN_CONFIRM)
			cancel(app);
		else
			app->screen = SCREEN_EDIT;
	}
}

static void type(App *app, Editor *ed, char c) {
	if (c == '\n' && app->screen == SCREEN_NAME)
		finish_name(app, false);
	else if (!ed_insert(ed, c))
		app->message = buf_len(&ed->buf) >= FILE_MAX_SIZE ? "The file is full (4 MB limit): nothing was added"
		                                                  : "Not enough memory: nothing was added";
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
		paste_ask(app);
	else if (key.type == KEY_MENU && app->screen == SCREEN_NAME)
		leave_actions(app);
	else if (key.type == KEY_MENU)
		show_menu(app);
	else if (key.ch)
		type(app, ed, key.ch);
}

/* To the end of the line, and from there to its start. */
static void end_or_home(Editor *ed) {
	size_t at = ed->cursor;
	ed_end(ed);
	if (ed->cursor == at)
		ed_home(ed);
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
		end_or_home(ed);
	if (down & BUTTON_Z)
		kb_cycle_shift(kb);
	if (down & BUTTON_Y)
		kb_toggle_layer(kb);
	if (repeat_update(&app->b_repeat, held & BUTTON_B))
		ed_backspace(ed);
	if (repeat_update(&app->x_repeat, held & BUTTON_X))
		type(app, ed, ' ');

	/* These can change the screen, so at most one may act. Naming has no menu,
	   so there Start confirms as a new line does. */
	bool naming = app->screen == SCREEN_NAME;
	Fire enter = repeat_update(&app->enter_repeat, held & (naming ? BUTTON_R | BUTTON_START : BUTTON_R));
	fire = repeat_update(&app->a_repeat, held & BUTTON_A);
	if (!naming && down & BUTTON_START)
		show_menu(app);
	else if (enter)
		type(app, ed, '\n');
	else if (fire)
		press_key(app, ed, fire);
}

bool app_update(App *app, const Input *in) {
	/* Looking can take many seconds, so say so on screen first. */
	if (!app->started) {
		app->started = true;
		app->message = "Looking for drives";
		if (app->redraw)
			app->redraw(app);
		app->message = NULL;
		browse(app, TASK_OPEN);
	}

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

	/* Close waits for a save only until the text is back on screen. */
	if (app->screen == SCREEN_EDIT)
		app->closing = false;

	/* Whatever is held when the screen changes must not also act on the new one.
	   That may differ from this frame's input if the work took a while. */
	if (app->screen != before)
		app->ignored = ~0u;
	return active;
}
