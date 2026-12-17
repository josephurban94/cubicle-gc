/* Tests for the hardware-independent code. Runs on the development machine. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#include "../source/app.h"
#include "../source/canvas.h"
#include "../source/file.h"
#include "../source/storage.h"
#include "../source/ui.h"

static int failures;

#define CHECK(cond) \
	do { \
		if (!(cond)) { \
			printf("%s:%d: failed: %s\n", __func__, __LINE__, #cond); \
			failures++; \
		} \
	} while (0)

static bool text_is(const Editor *e, const char *expected) {
	size_t len = buf_len(&e->buf);
	if (len != strlen(expected))
		return false;
	for (size_t i = 0; i < len; i++)
		if (buf_at(&e->buf, i) != expected[i])
			return false;
	return true;
}

static void type(Editor *e, const char *text) {
	while (*text)
		ed_insert(e, *text++);
}

/* Random edits compared with a plain array. */
static void test_buffer_matches_model(void) {
	static char model[20000];
	size_t len = 0;
	Buffer b;
	CHECK(buf_init(&b, 16));
	srand(1);
	for (int step = 0; step < 20000; step++) {
		size_t pos = rand() % (len + 1);
		if (rand() % 3 && len + 8 < sizeof model) {
			char text[8];
			size_t n = rand() % 8;
			for (size_t i = 0; i < n; i++)
				text[i] = 'a' + rand() % 26;
			memmove(model + pos + n, model + pos, len - pos);
			memcpy(model + pos, text, n);
			len += n;
			CHECK(buf_insert(&b, pos, text, n));
		} else {
			size_t n = rand() % 12;
			size_t removed = n < len - pos ? n : len - pos;
			memmove(model + pos, model + pos + removed, len - pos - removed);
			len -= removed;
			buf_delete(&b, pos, n);
		}
		if (step % 100 == 0 || step == 19999) {
			bool same = buf_len(&b) == len;
			for (size_t i = 0; same && i < len; i++)
				same = buf_at(&b, i) == model[i];
			CHECK(same);
			if (!same)
				break;
		}
	}
	buf_free(&b);
}

static void test_editing(void) {
	Editor e;
	ed_init(&e);
	ed_backspace(&e);
	ed_delete(&e);
	ed_left(&e);
	ed_right(&e);
	ed_up(&e);
	ed_down(&e);
	CHECK(text_is(&e, "") && e.cursor == 0 && !e.modified);

	type(&e, "helo");
	ed_left(&e);
	ed_insert(&e, 'l');
	CHECK(text_is(&e, "hello") && e.modified);
	ed_delete(&e);
	CHECK(text_is(&e, "hell"));
	ed_backspace(&e);
	CHECK(text_is(&e, "hel") && e.cursor == 3);
	ed_free(&e);
}

static void test_vertical_movement(void) {
	Editor e;
	ed_init(&e);
	type(&e, "long line\nab\nanother");
	CHECK(ed_line(&e) == 2 && ed_column(&e) == 7);
	ed_up(&e);
	CHECK(ed_line(&e) == 1 && ed_column(&e) == 2);
	ed_up(&e);
	CHECK(ed_line(&e) == 0 && ed_column(&e) == 7);
	ed_up(&e);
	CHECK(ed_line(&e) == 0 && ed_column(&e) == 7);
	ed_home(&e);
	CHECK(e.cursor == 0);
	ed_end(&e);
	CHECK(ed_column(&e) == 9);
	ed_down(&e);
	ed_down(&e);
	CHECK(ed_line(&e) == 2 && ed_column(&e) == 7);
	ed_free(&e);
}

static void test_tabs(void) {
	Editor e;
	ed_init(&e);
	type(&e, "a\tb\n12345");
	ed_up(&e);
	CHECK(ed_column(&e) == 5 && e.cursor == 3);
	ed_left(&e);
	CHECK(ed_column(&e) == 4);
	ed_left(&e);
	CHECK(ed_column(&e) == 1);
	ed_free(&e);
}

static void test_scrolling(void) {
	Editor e;
	ed_init(&e);
	for (int i = 0; i < 10; i++)
		type(&e, "x\n");
	ed_scroll(&e, 4, 10);
	CHECK(e.top == 14); /* lines 7 to 10 */
	for (int i = 0; i < 5; i++)
		ed_up(&e);
	ed_scroll(&e, 4, 10);
	CHECK(e.top == 10); /* line 5 */

	/* Joining the first visible line to the one above it. */
	ed_backspace(&e);
	ed_scroll(&e, 4, 10);
	CHECK(e.top == 8);

	ed_end(&e);
	type(&e, "0123456789");
	ed_scroll(&e, 4, 10);
	CHECK(e.left == ed_column(&e) - 9);
	ed_home(&e);
	ed_scroll(&e, 4, 10);
	CHECK(e.left == 0);
	ed_free(&e);
}

static void test_keyboard_covers_ascii(void) {
	bool seen[128] = { false };
	for (int state = 0; state < 3; state++) {
		Keyboard kb;
		kb_init(&kb);
		if (state == 1)
			kb_cycle_shift(&kb);
		if (state == 2)
			kb_toggle_layer(&kb);
		for (int row = 0; row < KB_ROWS; row++)
			for (int col = 0; col < KB_COLS; col++)
				seen[(int)kb_key_at(&kb, row, col).ch] = true;
	}
	for (int c = ' '; c <= '~'; c++)
		CHECK(seen[c]);
	CHECK(seen['\n'] && seen['\t']);
}

static void test_keyboard_movement(void) {
	Keyboard kb;
	for (int row = 0; row < KB_ROWS; row++) {
		for (int dx = -1; dx <= 1; dx += 2) {
			kb_init(&kb);
			kb.row = row;
			kb.col = 0;
			int steps = 0;
			do {
				kb_move(&kb, dx, 0);
				steps++;
			} while (kb.col != 0 && steps < 20);
			CHECK(steps == (row == KB_ROWS - 1 ? 7 : KB_COLS));
		}
	}

	/* Crossing a wide key vertically returns to the same column. */
	kb_init(&kb);
	kb.row = 3;
	kb.col = 5;
	kb_move(&kb, 0, 1);
	CHECK(kb_selected(&kb).type == KEY_SPACE);
	kb_move(&kb, 0, 1);
	CHECK(kb.row == 0 && kb.col == 5);
	kb_move(&kb, 0, -1);
	kb_move(&kb, 0, -1);
	CHECK(kb.row == 3 && kb.col == 5);
}

static void test_shift(void) {
	Keyboard kb;
	kb_init(&kb);
	kb.row = 1;
	kb.col = 0;
	CHECK(kb_press(&kb).ch == 'q');
	kb_cycle_shift(&kb);
	CHECK(kb_press(&kb).ch == 'Q');
	CHECK(kb_press(&kb).ch == 'q');
	kb_cycle_shift(&kb);
	kb_cycle_shift(&kb);
	CHECK(kb_press(&kb).ch == 'Q');
	CHECK(kb_press(&kb).ch == 'Q');
	kb_cycle_shift(&kb);
	CHECK(kb_press(&kb).ch == 'q');
	kb_toggle_layer(&kb);
	CHECK(kb_press(&kb).ch == '!');
	kb_cycle_shift(&kb);
	CHECK(kb_press(&kb).ch == 'Q');
}

static void test_repeat(void) {
	Repeat r = { 0 };
	int fired = 0;
	CHECK(repeat_update(&r, 0) == FIRE_NONE);
	CHECK(repeat_update(&r, 1) == FIRE_FIRST);
	for (int i = 1; i < 18; i++)
		CHECK(repeat_update(&r, 1) == FIRE_NONE);
	for (int i = 0; i < 40; i++)
		fired += repeat_update(&r, 1) == FIRE_REPEAT;
	CHECK(fired == 10);
	CHECK(repeat_update(&r, 2) == FIRE_FIRST);
	CHECK(repeat_update(&r, 0) == FIRE_NONE);
}

static void test_stick(void) {
	CHECK(stick_direction(DIR_NONE, 40, 0) == DIR_NONE);
	CHECK(stick_direction(DIR_NONE, 60, 20) == DIR_RIGHT);
	CHECK(stick_direction(DIR_RIGHT, 40, 0) == DIR_RIGHT);
	CHECK(stick_direction(DIR_RIGHT, 20, 0) == DIR_NONE);
	CHECK(stick_direction(DIR_RIGHT, 0, 90) == DIR_UP);
	CHECK(stick_direction(DIR_NONE, 0, -90) == DIR_DOWN);
	CHECK(stick_direction(DIR_NONE, -90, 0) == DIR_LEFT);
}

/* A temporary folder stands in for the SD card. Setting next_card swaps it,
   which like the real thing goes unnoticed until the drive is refreshed. */
static char temp[64], card[80], other_card[80], slot[80];
static const char *next_card;
const Place storage_places[] = { { slot, "Test card" }, { "/nonexistent/", "Empty slot" } };
const int storage_place_count = 2;

void storage_refresh(const char *path) {
	if (!next_card || (path[0] && strncmp(path, slot, strlen(slot)) != 0))
		return;
	char link[80];
	snprintf(link, sizeof link, "%.*s", (int)strlen(slot) - 1, slot);
	remove(link);
	if (next_card[0] && symlink(next_card, link) != 0)
		failures++;
	next_card = NULL;
}

static void write_file(const char *name, const char *text) {
	char path[128];
	snprintf(path, sizeof path, "%s%s", card, name);
	FILE *f = fopen(path, "wb");
	fputs(text, f);
	fclose(f);
}

static bool file_is(const char *name, const char *expected) {
	char path[128], text[256];
	snprintf(path, sizeof path, "%s%s", card, name);
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	size_t n = fread(text, 1, sizeof text - 1, f);
	text[n] = '\0';
	fclose(f);
	return strcmp(text, expected) == 0;
}

static void press(App *app, unsigned buttons) {
	/* People hold a button for several frames. */
	for (int i = 0; i < 6; i++)
		app_update(app, &(Input){ .buttons = buttons });
	app_update(app, &(Input){ 0 });
}

static void select_item(App *app, const char *name) {
	for (int i = 0; i < app->list.count; i++) {
		if (strcmp(app->list.items[i].name, name) == 0) {
			app->list.selected = i;
			return;
		}
	}
	printf("no such item: %s\n", name);
	failures++;
}

/* Selects an item by name and presses A. */
static void pick(App *app, const char *name) {
	select_item(app, name);
	press(app, BUTTON_A);
}

static void press_menu_key(App *app) {
	app->keyboard.row = 4;
	app->keyboard.col = 4;
	press(app, BUTTON_A);
}

static void test_files(void) {
	App app;
	CHECK(app_init(&app));
	write_file("notes.txt", "one\r\ntwo\r\n");
	write_file("mixed.txt", "a\r\nb\n");
	char folder[128];
	snprintf(folder, sizeof folder, "%sgames", card);
	mkdir(folder, 0755);

	/* Open, edit and save a Windows file. */
	press_menu_key(&app);
	CHECK(app.screen == SCREEN_MENU);
	pick(&app, "Open");
	CHECK(app.screen == SCREEN_BROWSE && app.list.count == 1);
	pick(&app, "Test card");
	CHECK(app.list.count == 3 && app.list.items[0].is_dir);
	pick(&app, "notes.txt");
	CHECK(app.screen == SCREEN_EDIT && text_is(&app.doc, "one\ntwo\n"));
	CHECK(!app.doc.modified && app.crlf);
	press(&app, BUTTON_X);
	CHECK(app.doc.modified);
	press_menu_key(&app);
	pick(&app, "Save");
	CHECK(file_is("notes.txt", " one\r\ntwo\r\n") && !app.doc.modified);
	CHECK(app.screen == SCREEN_EDIT && strcmp(app.message, "Saved") == 0);

	/* Unsaved changes are kept unless the user agrees. */
	press(&app, BUTTON_X);
	press_menu_key(&app);
	pick(&app, "New");
	CHECK(app.screen == SCREEN_CONFIRM);
	press(&app, BUTTON_A); /* Cancel is first */
	CHECK(app.screen == SCREEN_EDIT && text_is(&app.doc, "  one\ntwo\n"));
	press_menu_key(&app);
	pick(&app, "Exit");
	press(&app, BUTTON_B);
	CHECK(!app.quit && app.screen == SCREEN_EDIT);
	press_menu_key(&app);
	pick(&app, "New");
	pick(&app, "Discard changes");
	CHECK(text_is(&app.doc, "") && !app.path[0] && !app.crlf);

	/* Save a new file in a subfolder. */
	type(&app.doc, "hi\n");
	press_menu_key(&app);
	pick(&app, "Save");
	CHECK(app.screen == SCREEN_BROWSE && strcmp(app.folder, slot) == 0);
	pick(&app, "games");
	pick(&app, "[Save in this folder]");
	CHECK(app.screen == SCREEN_NAME && text_is(&app.name, ".txt"));
	type(&app.name, "a/b");
	press(&app, BUTTON_START);
	CHECK(app.screen == SCREEN_NAME && app.message);
	press(&app, BUTTON_B);
	press(&app, BUTTON_B);
	press(&app, BUTTON_START);
	CHECK(app.screen == SCREEN_EDIT && file_is("games/a.txt", "hi\n"));
	CHECK(strcmp(path_name(app.path), "a.txt") == 0);

	/* Replacing another file needs a yes. */
	press_menu_key(&app);
	pick(&app, "Save as");
	press(&app, BUTTON_B);
	CHECK(strcmp(app.folder, slot) == 0 && strcmp(app.list.items[app.list.selected].name, "games") == 0);
	pick(&app, "mixed.txt");
	press(&app, BUTTON_START);
	CHECK(app.screen == SCREEN_CONFIRM && file_is("mixed.txt", "a\r\nb\n"));
	press(&app, BUTTON_A);
	CHECK(app.screen == SCREEN_NAME);
	press(&app, BUTTON_START);
	pick(&app, "Replace it");
	CHECK(app.screen == SCREEN_EDIT && file_is("mixed.txt", "hi\n"));

	/* Backing out: folder, devices, editor. */
	press_menu_key(&app);
	pick(&app, "Open");
	for (int i = 0; i < 10 && app.folder[0]; i++)
		press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_BROWSE && !app.folder[0]);
	press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_EDIT && text_is(&app.doc, "hi\n"));

	/* A failed save must keep the text and the old file. */
	ed_insert(&app.doc, '!');
	strcpy(app.path, "/nonexistent/x.txt");
	press_menu_key(&app);
	pick(&app, "Save");
	CHECK(app.screen == SCREEN_CONFIRM && app.task == TASK_RESAVE);
	pick(&app, "Save anyway");
	CHECK(app.doc.modified && app.message && strcmp(app.message, "Saved") != 0);
	app_free(&app);

	/* Mixed line endings are left exactly as they were. */
	Buffer b;
	bool crlf;
	char path[128];
	write_file("mixed.txt", "a\r\nb\n");
	snprintf(path, sizeof path, "%smixed.txt", card);
	CHECK(file_load(path, &b, &crlf) == NULL && !crlf);
	CHECK(file_save(path, &b, crlf) == NULL && file_is("mixed.txt", "a\r\nb\n"));
	buf_free(&b);
}

static bool selected_is(const App *app, const char *name) {
	return app->list.count && strcmp(app->list.items[app->list.selected].name, name) == 0;
}

static void test_folder_history(void) {
	App app;
	app_init(&app);
	char games[128], deep[128];
	snprintf(games, sizeof games, "%sgames/", slot);
	snprintf(deep, sizeof deep, "%sgames/deep/", slot);
	char real[128];
	snprintf(real, sizeof real, "%sgames/deep", card);
	mkdir(real, 0755);

	press_menu_key(&app);
	pick(&app, "Open");
	press(&app, BUTTON_L); /* nowhere to go yet */
	press(&app, BUTTON_R);
	CHECK(app.screen == SCREEN_BROWSE && !app.folder[0]);
	pick(&app, "Test card");
	pick(&app, "games");
	pick(&app, "deep");
	CHECK(strcmp(app.folder, deep) == 0);

	/* Back selects the folder it came from. Forward returns there. */
	press(&app, BUTTON_L);
	CHECK(strcmp(app.folder, games) == 0 && selected_is(&app, "deep"));
	press(&app, BUTTON_L);
	CHECK(strcmp(app.folder, slot) == 0 && selected_is(&app, "games"));
	press(&app, BUTTON_L);
	CHECK(!app.folder[0] && selected_is(&app, "Test card"));
	press(&app, BUTTON_L);
	CHECK(app.screen == SCREEN_BROWSE && !app.folder[0]);
	for (int i = 0; i < 5; i++)
		press(&app, BUTTON_R);
	CHECK(strcmp(app.folder, deep) == 0);

	/* Going up is a visit too, so Back undoes it and Forward is forgotten. */
	press(&app, BUTTON_B);
	CHECK(strcmp(app.folder, games) == 0 && selected_is(&app, "deep"));
	press(&app, BUTTON_R);
	CHECK(strcmp(app.folder, games) == 0);
	press(&app, BUTTON_L);
	CHECK(strcmp(app.folder, deep) == 0);

	/* History survives closing the browser, and a folder that has gone. */
	press(&app, BUTTON_L);
	press(&app, BUTTON_L);
	press(&app, BUTTON_L);
	press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_EDIT);
	press_menu_key(&app);
	pick(&app, "Open");
	press(&app, BUTTON_R);
	press(&app, BUTTON_R);
	CHECK(remove(real) == 0);
	press(&app, BUTTON_R);
	CHECK(app.screen == SCREEN_BROWSE && !app.folder[0] && app.message);
	press(&app, BUTTON_L);
	CHECK(strcmp(app.folder, games) == 0 && !app.message);

	/* Back to a drive notices a swapped card. */
	press(&app, BUTTON_L);
	press(&app, BUTTON_L);
	CHECK(!app.folder[0]);
	next_card = other_card;
	press(&app, BUTTON_R);
	CHECK(strcmp(app.folder, slot) == 0 && app.list.count == 0);
	next_card = card;
	press(&app, BUTTON_Y);

	/* The oldest visits are dropped when there are too many. */
	for (int i = 0; i < HISTORY_SIZE; i++) {
		pick(&app, "games");
		press(&app, BUTTON_B);
	}
	CHECK(app.history_count == HISTORY_SIZE && strcmp(app.folder, slot) == 0);
	for (int i = 0; i < HISTORY_SIZE + 5; i++)
		press(&app, BUTTON_L);
	CHECK(strcmp(app.folder, games) == 0 && app.history_pos == 0);

	/* The C-stick jumps through long lists, and L and R leave menus alone. */
	list_clear(&app.list);
	for (int i = 0; i < 25; i++)
		list_add(&app.list, "x", false);
	app_update(&app, &(Input){ .cursor = DIR_DOWN });
	app_update(&app, &(Input){ 0 });
	CHECK(app.list.selected == 10);
	app_update(&app, &(Input){ .cursor = DIR_UP });
	app_update(&app, &(Input){ 0 });
	CHECK(app.list.selected == 0);
	for (int i = 0; i < 3; i++) /* the drive, the devices, the editor */
		press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_EDIT);
	press_menu_key(&app);
	press(&app, BUTTON_R);
	CHECK(app.screen == SCREEN_MENU && app.list.selected == 0);
	app_free(&app);
}

/* Replaces the suggested name and presses Start. */
static void enter_name(App *app, const char *name) {
	Editor *e = &app->name;
	CHECK(app->screen == SCREEN_NAME);
	buf_delete(&e->buf, 0, buf_len(&e->buf));
	e->cursor = 0;
	type(e, name);
	press(app, BUTTON_START);
}

static void test_actions(void) {
	App app;
	app_init(&app);
	char real[128], path[128];
	write_file("todo.txt", "milk");
	write_file("other.txt", "other");

	press_menu_key(&app);
	pick(&app, "Open");
	press(&app, BUTTON_X); /* there is nothing to do among the drives */
	CHECK(app.screen == SCREEN_BROWSE && app.message);
	pick(&app, "Test card");

	/* Backing out, from the actions and from the name, changes nothing. */
	select_item(&app, "todo.txt");
	press(&app, BUTTON_X);
	CHECK(app.screen == SCREEN_ACTIONS && app.list.count == 4);
	press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_BROWSE && selected_is(&app, "todo.txt"));
	press(&app, BUTTON_X);
	pick(&app, "Rename");
	CHECK(text_is(&app.name, "todo.txt"));
	press_menu_key(&app);
	CHECK(app.screen == SCREEN_BROWSE && selected_is(&app, "todo.txt"));

	/* New folder and new file. Neither may replace anything. */
	press(&app, BUTTON_X);
	pick(&app, "New folder");
	enter_name(&app, "other.txt");
	CHECK(app.screen == SCREEN_NAME && app.message && file_is("other.txt", "other"));
	enter_name(&app, "lists");
	CHECK(app.screen == SCREEN_BROWSE && selected_is(&app, "lists") && app.list.items[app.list.selected].is_dir);
	press(&app, BUTTON_A);
	press(&app, BUTTON_X);
	CHECK(app.list.count == 2); /* the folder is empty, so nothing to rename */
	pick(&app, "New file");
	CHECK(text_is(&app.name, ".txt"));
	enter_name(&app, "a.txt");
	CHECK(selected_is(&app, "a.txt") && file_is("lists/a.txt", ""));
	press(&app, BUTTON_B);
	press(&app, BUTTON_X);
	pick(&app, "New file");
	enter_name(&app, "todo.txt");
	CHECK(app.screen == SCREEN_NAME && app.message && file_is("todo.txt", "milk"));
	press_menu_key(&app);

	/* Rename, including the extension, but not over another file. */
	select_item(&app, "todo.txt");
	press(&app, BUTTON_X);
	pick(&app, "Rename");
	enter_name(&app, "other.txt");
	CHECK(app.screen == SCREEN_NAME && app.message && file_is("other.txt", "other") && file_is("todo.txt", "milk"));
	enter_name(&app, "todo.md");
	CHECK(selected_is(&app, "todo.md") && file_is("todo.md", "milk") && !file_is("todo.txt", "milk"));
	press(&app, BUTTON_X);
	pick(&app, "Rename");
	enter_name(&app, "TODO.md");
	CHECK(selected_is(&app, "TODO.md") && file_is("TODO.md", "milk"));
	press(&app, BUTTON_X);
	pick(&app, "Rename");
	press(&app, BUTTON_START); /* unchanged */
	CHECK(app.screen == SCREEN_BROWSE && file_is("TODO.md", "milk"));

	/* The open document and the history follow a renamed folder. */
	pick(&app, "lists");
	pick(&app, "a.txt");
	press_menu_key(&app);
	pick(&app, "Open");
	press(&app, BUTTON_B);
	CHECK(selected_is(&app, "lists"));
	press(&app, BUTTON_X);
	pick(&app, "Rename");
	enter_name(&app, "notes");
	snprintf(path, sizeof path, "%snotes/a.txt", slot);
	CHECK(selected_is(&app, "notes") && strcmp(app.path, path) == 0);
	press(&app, BUTTON_L);
	CHECK(selected_is(&app, "a.txt"));
	press(&app, BUTTON_B);
	press(&app, BUTTON_B);
	press(&app, BUTTON_B);
	type(&app.doc, "eggs");
	press_menu_key(&app);
	pick(&app, "Save");
	CHECK(app.screen == SCREEN_EDIT && file_is("notes/a.txt", "eggs"));

	/* The same actions work while choosing where to save. */
	press_menu_key(&app);
	pick(&app, "Save as");
	pick(&app, "Test card");
	app.list.selected = 0;
	press(&app, BUTTON_X);
	CHECK(app.list.count == 2); /* "Save in this folder" cannot be renamed */
	pick(&app, "New folder");
	enter_name(&app, "new");
	CHECK(selected_is(&app, "new") && app.task == TASK_SAVE);
	press(&app, BUTTON_A);
	pick(&app, "[Save in this folder]");
	enter_name(&app, "b.txt");
	CHECK(app.screen == SCREEN_EDIT && file_is("new/b.txt", "eggs"));

	static const char *const created[] = { "new/b.txt", "new", "notes/a.txt", "notes", "TODO.md", "other.txt" };
	for (size_t i = 0; i < sizeof created / sizeof created[0]; i++) {
		snprintf(real, sizeof real, "%s%s", card, created[i]);
		CHECK(remove(real) == 0);
	}
	app_free(&app);
}

static int redraws;

static void count_redraw(App *app) {
	CHECK(app->message);
	redraws++;
}

static bool exists(const char *name) {
	char path[160];
	struct stat st;
	snprintf(path, sizeof path, "%s%s", card, name);
	return stat(path, &st) == 0;
}

static void test_delete(void) {
	App app;
	app_init(&app);
	app.redraw = count_redraw;
	char path[160];
	static const char *const folders[] = { "old", "old/empty", "old/inner", "old/inner/deep" };
	for (size_t i = 0; i < sizeof folders / sizeof folders[0]; i++) {
		snprintf(path, sizeof path, "%s%s", card, folders[i]);
		mkdir(path, 0755);
	}
	write_file("old/1.txt", "1");
	write_file("old/inner/2.txt", "2");
	write_file("old/inner/deep/3.txt", "3");
	write_file("older.txt", "keep");
	write_file("open.txt", "only copy");

	/* Cancel comes first, so pressing A too often is harmless. */
	press_menu_key(&app);
	pick(&app, "Open");
	pick(&app, "Test card");
	select_item(&app, "old");
	press(&app, BUTTON_X);
	pick(&app, "Delete");
	CHECK(app.screen == SCREEN_DELETE && app.list.selected == 0);
	press(&app, BUTTON_A);
	CHECK(app.screen == SCREEN_BROWSE && selected_is(&app, "old") && exists("old/inner/deep/3.txt"));
	press(&app, BUTTON_X);
	pick(&app, "Delete");
	press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_BROWSE && exists("old/inner/deep/3.txt") && !redraws);

	/* A namesake on another card is not deleted. */
	press(&app, BUTTON_X);
	pick(&app, "Delete");
	snprintf(path, sizeof path, "%sold", other_card);
	mkdir(path, 0700);
	struct utimbuf long_ago = { 1000, 1000 };
	utime(path, &long_ago);
	next_card = other_card;
	pick(&app, "Delete");
	CHECK(app.screen == SCREEN_BROWSE && app.message && access(path, F_OK) == 0);
	CHECK(remove(path) == 0);
	next_card = card;
	press(&app, BUTTON_Y);

	/* A folder goes with everything in it, and nothing else does. */
	select_item(&app, "old");
	int pos = app.list.selected, count = app.list.count;
	press(&app, BUTTON_X);
	pick(&app, "Delete");
	redraws = 0;
	pick(&app, "Delete");
	CHECK(app.screen == SCREEN_BROWSE && !app.message && redraws == 1);
	CHECK(!exists("old") && exists("older.txt") && app.list.count == count - 1 && app.list.selected == pos);

	/* Deleting the open file leaves its text marked as unsaved. */
	pick(&app, "open.txt");
	CHECK(!app.doc.modified);
	press_menu_key(&app);
	pick(&app, "Open");
	select_item(&app, "open.txt");
	press(&app, BUTTON_X);
	pick(&app, "Delete");
	pick(&app, "Delete");
	CHECK(!exists("open.txt") && app.doc.modified && text_is(&app.doc, "only copy"));

	/* A folder that cannot be emptied is reported. */
	snprintf(path, sizeof path, "%sstuck", card);
	mkdir(path, 0755);
	write_file("stuck/a.txt", "a");
	chmod(path, 0555);
	press(&app, BUTTON_Y);
	select_item(&app, "stuck");
	press(&app, BUTTON_X);
	pick(&app, "Delete");
	pick(&app, "Delete");
	if (geteuid() != 0)
		CHECK(app.message && selected_is(&app, "stuck") && exists("stuck/a.txt"));
	chmod(path, 0755);
	press(&app, BUTTON_X);
	pick(&app, "Delete");
	pick(&app, "Delete");
	CHECK(!exists("stuck"));

	select_item(&app, "older.txt");
	press(&app, BUTTON_X);
	pick(&app, "Delete");
	pick(&app, "Delete");
	CHECK(!exists("older.txt"));
	app_free(&app);
}

static void test_only_text_opens(void) {
	App app;
	app_init(&app);
	type(&app.doc, "still here");
	app.doc.modified = false;
	char path[160];
	snprintf(path, sizeof path, "%spicture.bin", card);
	FILE *f = fopen(path, "wb");
	fwrite("GIF\0\1", 1, 5, f);
	fclose(f);
	write_file("accents.txt", "caf\xc3\xa9 \xe9\t\x1b[1m\r\n");

	press_menu_key(&app);
	pick(&app, "Open");
	pick(&app, "Test card");
	pick(&app, "picture.bin");
	CHECK(app.screen == SCREEN_BROWSE && app.message && text_is(&app.doc, "still here") && !app.path[0]);
	pick(&app, "accents.txt");
	CHECK(app.screen == SCREEN_EDIT && text_is(&app.doc, "caf\xc3\xa9 \xe9\t\x1b[1m\n"));
	CHECK(remove(path) == 0);
	snprintf(path, sizeof path, "%saccents.txt", card);
	CHECK(remove(path) == 0);
	app_free(&app);
}

static void test_swapping_cards(void) {
	App app;
	app_init(&app);
	char path[128];
	write_file("same.txt", "first card");
	write_file("first.txt", "1");
	snprintf(path, sizeof path, "%ssame.txt", other_card);
	FILE *f = fopen(path, "wb");
	fputs("the other card", f);
	fclose(f);

	/* Y shows the new card and keeps the selection by name. */
	press_menu_key(&app);
	pick(&app, "Open");
	pick(&app, "Test card");
	app.list.selected = app.list.count - 1;
	CHECK(strcmp(app.list.items[app.list.selected].name, "same.txt") == 0);
	next_card = other_card;
	press(&app, BUTTON_Y);
	CHECK(app.list.count == 1 && strcmp(app.list.items[app.list.selected].name, "same.txt") == 0);

	/* A removed card leads back to the devices, and Y finds a new one. */
	next_card = "";
	press(&app, BUTTON_Y);
	CHECK(app.screen == SCREEN_BROWSE && !app.folder[0] && app.list.count == 0 && app.message);
	press(&app, BUTTON_A);
	next_card = card;
	press(&app, BUTTON_Y);
	CHECK(app.list.count == 1);

	/* Choosing a file that went away with its card reports it. */
	pick(&app, "Test card");
	next_card = other_card;
	pick(&app, "first.txt");
	CHECK(app.screen == SCREEN_BROWSE && app.message && app.list.count == 1);

	/* Saving must not silently replace a namesake on another card. */
	next_card = card;
	press(&app, BUTTON_Y);
	pick(&app, "same.txt");
	CHECK(text_is(&app.doc, "first card"));
	ed_insert(&app.doc, '!');
	next_card = other_card;
	press_menu_key(&app);
	pick(&app, "Save");
	CHECK(app.screen == SCREEN_CONFIRM && app.task == TASK_RESAVE);
	press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_EDIT && app.doc.modified);
	f = fopen(path, "rb");
	char text[32] = "";
	CHECK(f && fgets(text, sizeof text, f) && strcmp(text, "the other card") == 0);
	fclose(f);

	/* With the right card back, saving works without questions, repeatedly. */
	next_card = card;
	for (int i = 0; i < 2; i++) {
		press_menu_key(&app);
		pick(&app, "Save");
		CHECK(app.screen == SCREEN_EDIT && !app.doc.modified);
	}
	CHECK(file_is("same.txt", "!first card"));

	/* Save as under the same name also checks which card it is. */
	press_menu_key(&app);
	pick(&app, "Save as");
	pick(&app, "same.txt");
	next_card = other_card;
	press(&app, BUTTON_START);
	CHECK(app.screen == SCREEN_CONFIRM && app.task == TASK_SAVE);

	next_card = card;
	storage_refresh("");
	CHECK(remove(path) == 0);
	app_free(&app);
}

static void test_held_buttons_do_not_leak(void) {
	App app;
	app_init(&app);
	type(&app.doc, "keep me");
	press_menu_key(&app);
	for (int i = 0; i < 100; i++)
		app_update(&app, &(Input){ .buttons = BUTTON_B });
	CHECK(app.screen == SCREEN_EDIT && text_is(&app.doc, "keep me"));
	app_update(&app, &(Input){ 0 });
	press(&app, BUTTON_B);
	CHECK(text_is(&app.doc, "keep m"));
	app.keyboard.row = 4;
	app.keyboard.col = 4;
	for (int i = 0; i < 100; i++)
		app_update(&app, &(Input){ .buttons = BUTTON_A });
	CHECK(app.screen == SCREEN_MENU);
	app_free(&app);
}

/* Brightness above the background, summed over every other line. */
static long field_light(const uint32_t *out, int words, int h, int field, uint32_t background) {
	long sum = 0;
	for (int y = field; y < h; y += 2)
		for (int i = 0; i < words; i++)
			sum += (long)(out[y * words + i] >> 24) - (long)(background >> 24);
	return sum;
}

static void test_deflicker(void) {
	static Canvas c;
	static uint32_t out[CANVAS_MAX_W * CANVAS_MAX_H / 2];
	c.w = 64;
	c.h = 32;
	canvas_init_palette();
	draw_rect(&c, 0, 0, c.w, c.h, COLOR_PAGE);
	canvas_convert(&c, out, false);
	uint32_t background = out[0];
	canvas_convert(&c, out, true);
	CHECK(out[0] == background && out[32 * 32 - 1] == background);

	draw_rect(&c, 0, 15, c.w, 1, COLOR_INK);
	canvas_convert(&c, out, false);
	CHECK(field_light(out, 32, 32, 0, background) == 0);
	canvas_convert(&c, out, true);
	long even = field_light(out, 32, 32, 0, background);
	long odd = field_light(out, 32, 32, 1, background);
	CHECK(even > 0 && labs(even - odd) <= even / 20);
}

static void save_picture(const Canvas *c, const uint32_t *out, const char *folder, int number) {
	char path[512];
	snprintf(path, sizeof path, "%s/%02d.pgm", folder, number);
	FILE *f = fopen(path, "wb");
	if (!f)
		return;
	fprintf(f, "P5 %d %d 255\n", c->w, c->h);
	for (int i = 0; i < c->w * c->h / 2; i++) {
		fputc(out[i] >> 24, f);
		fputc(out[i] >> 8 & 255, f);
	}
	fclose(f);
}

/* Draws every screen in every video mode. The sanitizers catch any drawing
   that leaves the canvas. Pass a directory to keep the pictures. */
static void test_screens(const char *save_to) {
	static Canvas c;
	static uint32_t out[CANVAS_MAX_W * CANVAS_MAX_H / 2];
	static const int heights[] = { 480, 576 };
	canvas_init_palette();

	for (int i = 0; i < 28; i++) {
		App app;
		app_init(&app);
		app.wide = i & 1;
		app.screen = i >> 2;
		app.task = TASK_SAVE;
		c.w = app.wide ? 720 : 640;
		c.h = heights[i >> 1 & 1];

		type(&app.doc, "Shopping list\n\n\t- Memory card\n\t- Component cable\n\n"
		               "int main(void) {\n\tputs(\"Hello, GameCube!\");\n}\n"
		               "The quick brown fox jumps over the lazy dog. \x01");
		for (int n = 0; n < 60; n++)
			ed_insert(&app.doc, '0' + n % 10);
		ed_up(&app.doc);
		type(&app.name, "notes.txt");
		snprintf(app.folder, sizeof app.folder, "sd:/a folder with a long name/and another one inside it/more/");
		kb_cycle_shift(&app.keyboard);
		kb_cycle_shift(&app.keyboard);
		for (int n = 0; n < 40; n++) {
			char name[100];
			snprintf(name, sizeof name, "File %d %s", n, n % 3 ? "short" : "with a very long name that does not fit on one line of the screen");
			list_add(&app.list, name, n < 5);
		}
		app.list.selected = 20;

		ui_draw(&c, &app, true);
		canvas_convert(&c, out, true);
		app_free(&app);

		/* Nothing may be drawn where a CRT could hide it. */
		bool clean = true;
		for (int y = 0; y < c.h; y++)
			for (int x = 0; x < c.w; x++)
				if (x < c.w / 20 || x >= c.w - c.w / 20 || y < c.h * 5 / 100 || y >= c.h - c.h * 5 / 100)
					clean &= c.pixels[y * c.w + x] == COLOR_DESK;
		CHECK(clean);
		if (save_to)
			save_picture(&c, out, save_to, i);
	}
}

int main(int argc, char **argv) {
	strcpy(temp, "/tmp/cubicle-test-XXXXXX");
	if (!mkdtemp(temp))
		return 1;
	snprintf(card, sizeof card, "%s/a/", temp);
	snprintf(other_card, sizeof other_card, "%s/b/", temp);
	snprintf(slot, sizeof slot, "%s/slot/", temp);
	mkdir(card, 0755);
	mkdir(other_card, 0755);
	next_card = card;
	storage_refresh("");

	test_buffer_matches_model();
	test_editing();
	test_vertical_movement();
	test_tabs();
	test_scrolling();
	test_keyboard_covers_ascii();
	test_keyboard_movement();
	test_shift();
	test_repeat();
	test_stick();
	test_files();
	test_folder_history();
	test_actions();
	test_delete();
	test_only_text_opens();
	test_swapping_cards();
	test_held_buttons_do_not_leak();
	test_deflicker();
	test_screens(argc > 1 ? argv[1] : NULL);

	/* Removing exactly these also proves no temporary files were left. */
	static const char *const created[] = {
		"a/games/a.txt", "a/games", "a/notes.txt", "a/mixed.txt", "a/same.txt", "a/first.txt", "a", "b", "slot", "",
	};
	for (size_t i = 0; i < sizeof created / sizeof created[0]; i++) {
		char path[128];
		snprintf(path, sizeof path, "%s/%s", temp, created[i]);
		CHECK(remove(path) == 0);
	}

	if (failures == 0)
		puts("All tests passed");
	return failures != 0;
}
