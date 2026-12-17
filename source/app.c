#include "app.h"

#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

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
	return ed_init(&app->doc) && ed_init(&app->name);
}

void app_free(App *app) {
	ed_free(&app->doc);
	ed_free(&app->name);
	list_clear(&app->list);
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
	storage_mount();
	for (int i = 0; i < storage_place_count; i++) {
		List contents = { 0 };
		if (list_add_folder(&contents, storage_places[i].path))
			list_add(&app->list, storage_places[i].label, true);
		list_clear(&contents);
	}
	if (!app->list.count)
		app->message = "No SD card or USB drive found";
}

static void show_folder(App *app) {
	list_clear(&app->list);
	if (app->folder[0]) {
		if (app->task == TASK_SAVE)
			list_add(&app->list, SAVE_HERE, false);
		if (list_add_folder(&app->list, app->folder))
			return;
	}
	show_devices(app);
}

static void browse(App *app, Task task) {
	app->task = task;
	app->screen = SCREEN_BROWSE;
	show_folder(app);
}

static void confirm(App *app, Task task) {
	app->task = task;
	app->screen = SCREEN_CONFIRM;
	list_clear(&app->list);
	list_add(&app->list, "Cancel", false);
	list_add(&app->list, task == TASK_SAVE ? "Replace it" : "Discard changes", false);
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
	app->message = file_load(path, &loaded.buf, &crlf);
	if (app->message)
		return;
	ed_free(&app->doc);
	app->doc = loaded;
	app->crlf = crlf;
	strcpy(app->path, path);
	app->screen = SCREEN_EDIT;
}

static void save_file(App *app, const char *path) {
	app->screen = SCREEN_EDIT;
	app->message = file_save(path, &app->doc.buf, app->crlf);
	if (app->message)
		return;
	if (path != app->path)
		strcpy(app->path, path);
	app->doc.modified = false;
	app->message = "Saved";
}

/* Carries out a task once nothing unsaved stands in the way. */
static void begin(App *app, Task task) {
	switch (task) {
	case TASK_OPEN:
	case TASK_SAVE: browse(app, task); break;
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

static void ask_name(App *app, const char *suggestion) {
	Editor *name = &app->name;
	app->screen = SCREEN_NAME;
	buf_delete(&name->buf, 0, buf_len(&name->buf));
	name->cursor = name->goal_col = name->top = name->left = 0;
	for (const char *c = suggestion; *c; c++)
		ed_insert(name, *c);
	/* Leave the cursor where typing a name is most useful. */
	if (suggestion[0] == '.')
		ed_home(name);
}

/* Builds the full path typed on the name screen. */
static bool typed_path(App *app, char path[PATH_SIZE]) {
	size_t folder_len = strlen(app->folder);
	size_t len = buf_len(&app->name.buf);
	if (len == 0 || len > 255 || folder_len + len >= PATH_SIZE) {
		app->message = len ? "File name is too long" : "Type a file name first";
		return false;
	}
	memcpy(path, app->folder, folder_len);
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

static void finish_name(App *app, bool replace) {
	char path[PATH_SIZE];
	struct stat st;
	if (!typed_path(app, path))
		return;
	if (stat(path, &st) == 0) {
		if (S_ISDIR(st.st_mode)) {
			app->message = "A folder already has that name";
			return;
		}
		if (!replace && strcmp(path, app->path) != 0) {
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
		for (int i = 0; i < storage_place_count; i++)
			if (strcmp(item->name, storage_places[i].label) == 0)
				strcpy(app->folder, storage_places[i].path);
		show_folder(app);
		return;
	}

	if (app->task == TASK_SAVE && app->list.selected == 0) {
		ask_name(app, app->path[0] ? path_name(app->path) : ".txt");
		return;
	}
	char path[PATH_SIZE];
	if (snprintf(path, sizeof path, "%s%s%s", app->folder, item->name, item->is_dir ? "/" : "") >= PATH_SIZE) {
		app->message = "The path is too long";
	} else if (item->is_dir) {
		strcpy(app->folder, path);
		show_folder(app);
	} else if (app->task == TASK_SAVE) {
		ask_name(app, item->name);
	} else {
		open_file(app, path);
	}
}

static void go_up(App *app) {
	if (!app->folder[0]) {
		app->screen = SCREEN_EDIT;
		return;
	}
	size_t end = strlen(app->folder) - 1;
	app->folder[end] = '\0';
	char *slash = strrchr(app->folder, '/');
	if (!slash) {
		show_devices(app);
		return;
	}
	char child[PATH_SIZE];
	strcpy(child, slash + 1);
	slash[1] = '\0';
	show_folder(app);
	for (int i = 0; i < app->list.count; i++)
		if (app->list.items[i].is_dir && strcmp(app->list.items[i].name, child) == 0)
			app->list.selected = i;
}

static void choose(App *app) {
	if (app->screen == SCREEN_BROWSE) {
		choose_in_browser(app);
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
			if (app->path[0])
				save_file(app, app->path);
			else
				begin(app, TASK_SAVE);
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

static void update_list(App *app, unsigned down, Direction select) {
	if (repeat_update(&app->select_repeat, select)) {
		if (select == DIR_UP)
			list_move(&app->list, -1);
		if (select == DIR_DOWN)
			list_move(&app->list, 1);
	}
	if (down & BUTTON_L)
		list_move(&app->list, -PAGE_STEP);
	if (down & BUTTON_R)
		list_move(&app->list, PAGE_STEP);

	if (down & BUTTON_A) {
		choose(app);
	} else if (down & BUTTON_B) {
		if (app->screen == SCREEN_BROWSE)
			go_up(app);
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
	else if (key.type == KEY_MENU && app->screen == SCREEN_NAME)
		browse(app, TASK_SAVE);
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
	if (active)
		app->message = NULL;

	Screen before = app->screen;
	if (app->screen == SCREEN_EDIT || app->screen == SCREEN_NAME)
		update_text(app, held, down, in);
	else
		update_list(app, down, in->select);

	/* A press that changes the screen must not also act on the new one. */
	if (app->screen != before)
		app->ignored = in->buttons;
	return active;
}
