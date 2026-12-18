/* Tests for the hardware-independent code. Runs on the development machine. */
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <utime.h>

#include "../source/app.h"
#include "../source/canvas.h"
#include "../source/copy.h"
#include "../source/file.h"
#include "../source/sha256.h"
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

/* The kept line number must match a count from the start after any edit. */
static void test_line_number(void) {
	Editor e;
	ed_init(&e);
	srand(2);
	for (int step = 0; step < 20000; step++) {
		switch (rand() % 10) {
		case 0: ed_insert(&e, '\n'); break;
		case 1: ed_insert(&e, rand() % 2 ? '\t' : 'a' + rand() % 26); break;
		case 2: ed_backspace(&e); break;
		case 3: ed_delete(&e); break;
		case 4: ed_left(&e); break;
		case 5: ed_right(&e); break;
		case 6: ed_up(&e); break;
		case 7: ed_down(&e); break;
		case 8: ed_home(&e); break;
		case 9: ed_end(&e); break;
		}
		size_t line = 0;
		for (size_t i = 0; i < e.cursor; i++)
			line += buf_at(&e.buf, i) == '\n';
		CHECK(ed_line(&e) == line);
		if (ed_line(&e) != line)
			break;
	}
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
static char second_slot[80] = "/nonexistent/";
const Place storage_places[] = { { slot, "Test card" }, { second_slot, "Second card" } };
const int storage_place_count = 2;

/* Damages this file as soon as it exists, as a bad card might. If damage_after
   is set, waits until that file is gone. */
static const char *damage_next, *damage_after;

static void damage(void) {
	char path[160];
	if (damage_after) {
		snprintf(path, sizeof path, "%s%s", card, damage_after);
		if (access(path, F_OK) == 0)
			return;
	}
	snprintf(path, sizeof path, "%s%s", card, damage_next);
	FILE *f = fopen(path, "r+b");
	if (!f)
		return;
	int c = fgetc(f);
	rewind(f);
	fputc(c ^ 1, f);
	fclose(f);
	damage_next = damage_after = NULL;
}

/* Looking up a path that contains this gives a read error. The linker sends
   every stat() here. */
static const char *unreadable;
/* The same, but only once the path exists, like a folder too deep for exFAT. */
static const char *too_deep;
int __real_stat(const char *path, struct stat *st);

int __wrap_stat(const char *path, struct stat *st) {
	if (too_deep && strstr(path, too_deep) && access(path, F_OK) == 0) {
		errno = ENOMEM;
		return -1;
	}
	if (unreadable && strstr(path, unreadable)) {
		errno = EIO;
		return -1;
	}
	return __real_stat(path, st);
}

/* A file whose path ends in this cannot be removed, as if it were read-only. */
static const char *undeletable;
int __real_remove(const char *path);

int __wrap_remove(const char *path) {
	size_t len = strlen(path), end = undeletable ? strlen(undeletable) : 0;
	if (end && len >= end && strcmp(path + len - end, undeletable) == 0) {
		errno = EACCES;
		return -1;
	}
	return __real_remove(path);
}

/* If set, every drive says its files can have only this many bits, as FAT's do. */
static long file_bits;
long __real_pathconf(const char *path, int name);

long __wrap_pathconf(const char *path, int name) {
	if (file_bits && name == _PC_FILESIZEBITS)
		return file_bits;
	return __real_pathconf(path, name);
}

static int refreshes;

void storage_look_again(void) {
}

void storage_refresh(const char *path) {
	refreshes++;
	if (damage_next)
		damage();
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

/* The program starts by looking for drives. What it draws first is tested on
   its own, so the tests' drawing does not see it. */
static void start_browsing(App *app) {
	bool (*redraw)(App *app) = app->redraw;
	app->redraw = NULL;
	press(app, 0);
	app->redraw = redraw;
	CHECK(app->screen == SCREEN_BROWSE && !app->folder[0] && !app->editing);
}

/* Goes back from choosing where to save to the text. */
static void back_to_text(App *app) {
	for (int i = 0; i < 10 && app->screen == SCREEN_BROWSE; i++)
		press(app, BUTTON_B);
	CHECK(app->screen == SCREEN_EDIT);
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
	start_browsing(&app);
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
	pick(&app, "Close");
	CHECK(app.screen == SCREEN_CONFIRM);
	press(&app, BUTTON_A); /* Cancel is first */
	CHECK(app.screen == SCREEN_EDIT && text_is(&app.doc, "  one\ntwo\n"));
	press_menu_key(&app);
	pick(&app, "Close");
	press(&app, BUTTON_B);
	CHECK(app.editing && app.screen == SCREEN_EDIT && text_is(&app.doc, "  one\ntwo\n"));
	press_menu_key(&app);
	pick(&app, "Close");
	pick(&app, "Discard changes");
	CHECK(app.screen == SCREEN_BROWSE && text_is(&app.doc, "") && !app.path[0] && !app.crlf);
	CHECK(file_is("notes.txt", " one\r\ntwo\r\n"));
	press(&app, BUTTON_START);
	pick(&app, "New document");
	CHECK(app.screen == SCREEN_EDIT && text_is(&app.doc, "") && !app.path[0] && !app.crlf);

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
	pick(&app, "Save as");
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

	/* Saving does not touch a file that looks like a temporary one: it may be all
	   that is left after something went wrong. */
	Buffer b;
	write_file("mixed.txt~", "rescued");
	CHECK(buf_init(&b, 16) && buf_insert(&b, 0, "x", 1));
	char saved[128];
	snprintf(saved, sizeof saved, "%smixed.txt", card);
	CHECK(file_save(saved, &b, false) == NULL && file_is("mixed.txt", "x") && file_is("mixed.txt~", "rescued"));
	buf_free(&b);
	snprintf(saved, sizeof saved, "%smixed.txt~", card);
	CHECK(remove(saved) == 0);

	/* If the new file was not written correctly, the old one is kept. */
	write_file("mixed.txt", "old");
	snprintf(saved, sizeof saved, "%smixed.txt", card);
	CHECK(buf_init(&b, 16) && buf_insert(&b, 0, "a\n\xc3\xa9", 4));
	for (int crlf = 0; crlf < 2; crlf++) {
		damage_next = "mixed.txt~";
		const char *error = file_save(saved, &b, crlf);
		CHECK(!damage_next && error && strstr(error, "did not match"));
		CHECK(file_is("mixed.txt", "old") && !file_is("mixed.txt~", "a\n\xc3\xa9"));
	}
	CHECK(file_save(saved, &b, true) == NULL && file_is("mixed.txt", "a\r\n\xc3\xa9"));
	buf_free(&b);

	/* Mixed line endings are left exactly as they were. */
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

static bool list_is(const App *app, const char *const *names, int count) {
	if (app->list.count != count)
		return false;
	for (int i = 0; i < count; i++)
		if (strcmp(app->list.items[i].name, names[i]) != 0)
			return false;
	return true;
}

static int refreshes_at_redraw;
static const char *drawn_message;

static bool note_redraw(App *app) {
	if (!drawn_message) {
		refreshes_at_redraw = refreshes;
		drawn_message = app->message;
		CHECK(app->screen == SCREEN_BROWSE);
	}
	return false;
}

/* The program starts in the list of drives, which can take many seconds to
   find, so it says so before it starts looking. */
static void test_start(void) {
	App app;
	refreshes = 0;
	CHECK(app_init(&app) && refreshes == 0);
	CHECK(app.screen == SCREEN_BROWSE && !app.editing && !app.folder[0]);
	app.redraw = note_redraw;
	app_update(&app, &(Input){ 0 });
	CHECK(drawn_message && strcmp(drawn_message, "Looking for drives") == 0 && refreshes_at_redraw == 0);
	CHECK(refreshes == 1 && !app.message && app.list.count == 1 && selected_is(&app, "Test card"));
	press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_BROWSE && !app.folder[0] && refreshes == 1 && !app.quit);
	app_free(&app);
}

/* Each menu offers only what makes sense where it is opened. */
static void test_menus(void) {
	App app;
	app_init(&app);
	static const char *const editing[] = { "Save", "Save as", "Close", "Aspect ratio: 4:3" };
	static const char *const browsing[] = { "New document", "Aspect ratio: 16:9", "Exit" };
	write_file("menus.txt", "kept");

	start_browsing(&app);
	press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_BROWSE && !app.folder[0]);
	press(&app, BUTTON_START);
	pick(&app, "New document");
	CHECK(app.screen == SCREEN_EDIT && app.editing);
	press_menu_key(&app);
	CHECK(app.screen == SCREEN_MENU && list_is(&app, editing, 4));
	pick(&app, "Aspect ratio: 4:3");
	CHECK(app.wide && app.screen == SCREEN_MENU && selected_is(&app, "Aspect ratio: 16:9"));
	press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_EDIT);

	/* Closing an untitled document goes wherever the browser was. B stays there. */
	press_menu_key(&app);
	pick(&app, "Close");
	CHECK(app.screen == SCREEN_BROWSE && !app.folder[0] && !app.editing && app.task == TASK_OPEN);
	press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_BROWSE && !app.folder[0]);
	pick(&app, "Test card");
	select_item(&app, "menus.txt");
	press(&app, BUTTON_START);
	CHECK(app.screen == SCREEN_MENU && list_is(&app, browsing, 3));
	press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_BROWSE && strcmp(app.folder, slot) == 0 && selected_is(&app, "menus.txt"));
	press(&app, BUTTON_START);
	pick(&app, "New document");
	CHECK(app.screen == SCREEN_EDIT && app.editing && text_is(&app.doc, "") && !app.path[0]);
	press_menu_key(&app);
	pick(&app, "Close");
	CHECK(app.screen == SCREEN_BROWSE && strcmp(app.folder, slot) == 0);

	/* Closing a file goes to its folder and keeps nothing of it. */
	pick(&app, "menus.txt");
	press(&app, BUTTON_X);
	CHECK(app.screen == SCREEN_EDIT && text_is(&app.doc, " kept"));
	press_menu_key(&app);
	pick(&app, "Save as");
	press(&app, BUTTON_START); /* no menu while choosing where to save */
	CHECK(app.screen == SCREEN_BROWSE && app.task == TASK_SAVE);
	press(&app, BUTTON_B);
	press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_EDIT && app.doc.modified);
	press_menu_key(&app);
	pick(&app, "Close");
	CHECK(app.screen == SCREEN_CONFIRM && app.task == TASK_CLOSE);
	pick(&app, "Discard changes");
	CHECK(app.screen == SCREEN_BROWSE && strcmp(app.folder, slot) == 0 && selected_is(&app, "menus.txt"));
	CHECK(!app.editing && !app.path[0] && !app.doc.modified && text_is(&app.doc, "") && file_is("menus.txt", "kept"));
	press(&app, BUTTON_B);
	press(&app, BUTTON_START);
	pick(&app, "Exit");
	CHECK(app.quit);

	char path[128];
	snprintf(path, sizeof path, "%smenus.txt", card);
	CHECK(remove(path) == 0);
	app_free(&app);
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

	start_browsing(&app);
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

	/* History survives leaving the browser, and a folder that has gone. */
	press(&app, BUTTON_L);
	press(&app, BUTTON_L);
	press(&app, BUTTON_L);
	press(&app, BUTTON_START);
	pick(&app, "New document");
	CHECK(app.screen == SCREEN_EDIT);
	press_menu_key(&app);
	pick(&app, "Close");
	CHECK(app.screen == SCREEN_BROWSE && !app.folder[0]);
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
	for (int i = 0; i < 3; i++) /* the drive, the devices, then nowhere */
		press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_BROWSE && !app.folder[0]);
	press(&app, BUTTON_START);
	press(&app, BUTTON_R);
	CHECK(app.screen == SCREEN_MENU && app.list.selected == 0);
	app_free(&app);
}

/* Replaces the suggested name and presses Start. */
static void enter_name(App *app, const char *name) {
	Editor *e = &app->name;
	CHECK(app->screen == SCREEN_NAME);
	buf_delete(&e->buf, 0, buf_len(&e->buf));
	e->cursor = e->line = 0;
	type(e, name);
	press(app, BUTTON_START);
}

/* Closes the document in the editor, choosing an answer if it asks. */
static void close_with(App *app, const char *answer) {
	static const char *const answers[] = { "Cancel", "Save", "Discard changes" };
	press_menu_key(app);
	pick(app, "Close");
	CHECK(app->screen == SCREEN_CONFIRM && app->task == TASK_CLOSE && list_is(app, answers, 3) && app->list.selected == 0);
	pick(app, answer);
}

/* Close can save first, and carries on only if that worked. */
static void test_close_and_save(void) {
	App app;
	app_init(&app);
	char path[128];
	write_file("close.txt", "old");
	start_browsing(&app);
	pick(&app, "Test card");

	/* Cancel, or B, keeps the text open. */
	pick(&app, "close.txt");
	press(&app, BUTTON_X);
	close_with(&app, "Cancel");
	CHECK(app.screen == SCREEN_EDIT && app.editing && app.doc.modified && text_is(&app.doc, " old"));
	press_menu_key(&app);
	pick(&app, "Close");
	press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_EDIT && app.editing && app.doc.modified);

	/* Save, then close. */
	close_with(&app, "Save");
	CHECK(app.screen == SCREEN_BROWSE && !app.editing && strcmp(app.folder, slot) == 0 && selected_is(&app, "close.txt"));
	CHECK(file_is("close.txt", " old") && strcmp(app.message, "Saved") == 0 && text_is(&app.doc, "") && !app.path[0]);

	/* A save that fails closes nothing, and neither does the next save. */
	pick(&app, "close.txt");
	press(&app, BUTTON_X);
	undeletable = "close.txt";
	close_with(&app, "Save");
	CHECK(app.screen == SCREEN_EDIT && app.doc.modified && app.message && strstr(app.message, "Use Save as"));
	undeletable = NULL;
	press_menu_key(&app);
	pick(&app, "Save");
	CHECK(app.screen == SCREEN_EDIT && app.editing && !app.doc.modified && file_is("close.txt", "  old"));

	/* The questions on the way: cancelling one drops the Close. */
	press(&app, BUTTON_X);
	write_file("close.txt", "changed by another");
	close_with(&app, "Save");
	CHECK(app.screen == SCREEN_CONFIRM && app.task == TASK_RESAVE);
	pick(&app, "Cancel");
	CHECK(app.screen == SCREEN_EDIT && app.doc.modified && file_is("close.txt", "changed by another"));
	press_menu_key(&app);
	pick(&app, "Save");
	pick(&app, "Save anyway");
	CHECK(app.screen == SCREEN_EDIT && app.editing && !app.doc.modified && file_is("close.txt", "   old"));
	press(&app, BUTTON_X);
	write_file("close.txt", "changed by another");
	close_with(&app, "Save");
	press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_EDIT && app.doc.modified);
	press_menu_key(&app);
	pick(&app, "Save");
	pick(&app, "Save anyway");
	CHECK(app.screen == SCREEN_EDIT && !app.doc.modified && file_is("close.txt", "    old"));
	press(&app, BUTTON_X);
	write_file("close.txt", "changed by another");
	close_with(&app, "Save");
	pick(&app, "Save anyway");
	CHECK(app.screen == SCREEN_BROWSE && !app.editing && file_is("close.txt", "     old"));

	/* An untitled document is saved as, and then closed. */
	press(&app, BUTTON_START);
	pick(&app, "New document");
	type(&app.doc, "new");
	close_with(&app, "Save");
	CHECK(app.screen == SCREEN_BROWSE && app.task == TASK_SAVE && app.editing);
	pick(&app, "[Save in this folder]");
	press_menu_key(&app); /* back, but still saving to close */
	pick(&app, "[Save in this folder]");
	enter_name(&app, "untitled.txt");
	CHECK(app.screen == SCREEN_BROWSE && !app.editing && selected_is(&app, "untitled.txt") && file_is("untitled.txt", "new"));

	/* Leaving Save as drops the Close, so a later save leaves the text open. */
	press(&app, BUTTON_START);
	pick(&app, "New document");
	type(&app.doc, "later");
	close_with(&app, "Save");
	back_to_text(&app);
	CHECK(app.doc.modified);
	press_menu_key(&app);
	pick(&app, "Save");
	pick(&app, "Test card");
	pick(&app, "[Save in this folder]");
	enter_name(&app, "later.txt");
	CHECK(app.screen == SCREEN_EDIT && app.editing && file_is("later.txt", "later"));

	/* So does cancelling "That file already exists", or a failed save. */
	press_menu_key(&app);
	pick(&app, "Close");
	press(&app, BUTTON_START);
	pick(&app, "New document");
	type(&app.doc, "mine");
	close_with(&app, "Save");
	pick(&app, "untitled.txt");
	press(&app, BUTTON_START);
	CHECK(app.screen == SCREEN_CONFIRM && app.task == TASK_SAVE);
	pick(&app, "Cancel");
	enter_name(&app, "mine.txt");
	CHECK(app.screen == SCREEN_EDIT && app.editing && file_is("mine.txt", "mine") && file_is("untitled.txt", "new"));
	press_menu_key(&app);
	pick(&app, "Close");
	press(&app, BUTTON_START);
	pick(&app, "New document");
	type(&app.doc, "again");
	close_with(&app, "Save");
	unreadable = "close.txt";
	pick(&app, "close.txt");
	press(&app, BUTTON_START);
	unreadable = NULL;
	CHECK(app.screen == SCREEN_NAME && app.message && strcmp(app.message, "The drive could not check that name") == 0);
	enter_name(&app, "again.txt");
	CHECK(app.screen == SCREEN_EDIT && app.editing && file_is("again.txt", "again") && file_is("close.txt", "     old"));

	/* Replacing a file on the way still closes. */
	press_menu_key(&app);
	pick(&app, "Close");
	press(&app, BUTTON_START);
	pick(&app, "New document");
	type(&app.doc, "replaced");
	close_with(&app, "Save");
	pick(&app, "untitled.txt");
	press(&app, BUTTON_START);
	pick(&app, "Replace it");
	CHECK(app.screen == SCREEN_BROWSE && !app.editing && file_is("untitled.txt", "replaced") && selected_is(&app, "untitled.txt"));

	static const char *const made[] = { "close.txt", "untitled.txt", "later.txt", "mine.txt", "again.txt" };
	for (size_t i = 0; i < 5; i++) {
		snprintf(path, sizeof path, "%s%s", card, made[i]);
		CHECK(remove(path) == 0);
	}
	app_free(&app);
}

static void test_actions(void) {
	App app;
	app_init(&app);
	char real[128], path[128];
	write_file("todo.txt", "milk");
	write_file("other.txt", "other");

	start_browsing(&app);
	press(&app, BUTTON_X); /* there is nothing to do among the drives */
	CHECK(app.screen == SCREEN_BROWSE && app.message);
	pick(&app, "Test card");

	/* Backing out, from the actions and from the name, changes nothing. */
	select_item(&app, "todo.txt");
	press(&app, BUTTON_X);
	CHECK(app.screen == SCREEN_ACTIONS && app.list.count == 6);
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
	pick(&app, "Save as");
	press(&app, BUTTON_B);
	CHECK(selected_is(&app, "lists"));
	press(&app, BUTTON_X);
	pick(&app, "Rename");
	enter_name(&app, "notes");
	snprintf(path, sizeof path, "%snotes/a.txt", slot);
	CHECK(selected_is(&app, "notes") && strcmp(app.path, path) == 0);
	press(&app, BUTTON_L);
	CHECK(strncmp(app.folder, path, strlen(app.folder)) == 0 && app.list.count == 2 && strcmp(app.list.items[1].name, "a.txt") == 0);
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

static bool count_redraw(App *app) {
	CHECK(app->message);
	redraws++;
	return false;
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
	start_browsing(&app);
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
	pick(&app, "Save as");
	select_item(&app, "open.txt");
	press(&app, BUTTON_X);
	pick(&app, "Delete");
	pick(&app, "Delete");
	CHECK(!exists("open.txt") && app.doc.modified && text_is(&app.doc, "only copy"));

	/* So closing it asks first. Cancel goes back to the text. */
	write_file("another.txt", "another");
	write_file("binary.txt", "");
	snprintf(path, sizeof path, "%sbinary.txt", card);
	FILE *binary = fopen(path, "wb");
	fputc(0, binary);
	fclose(binary);
	back_to_text(&app);
	press_menu_key(&app);
	pick(&app, "Close");
	CHECK(app.screen == SCREEN_CONFIRM && text_is(&app.doc, "only copy"));
	press(&app, BUTTON_A);
	CHECK(app.screen == SCREEN_EDIT && app.doc.modified && text_is(&app.doc, "only copy"));

	/* A file that cannot be opened leaves the browser where it was. */
	press_menu_key(&app);
	pick(&app, "Close");
	pick(&app, "Discard changes");
	CHECK(app.screen == SCREEN_BROWSE && strcmp(app.folder, slot) == 0);
	pick(&app, "binary.txt");
	CHECK(app.screen == SCREEN_BROWSE && app.message && selected_is(&app, "binary.txt") && !app.editing);
	pick(&app, "another.txt");
	CHECK(app.screen == SCREEN_EDIT && !app.doc.modified && text_is(&app.doc, "another"));
	CHECK(strcmp(path_name(app.path), "another.txt") == 0);
	remove(path);
	snprintf(path, sizeof path, "%sanother.txt", card);
	remove(path);
	press_menu_key(&app);
	pick(&app, "Close");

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

static void test_sha256(void) {
	static const struct {
		const char *text;
		int repeat;
		const char *hash;
	} known[] = {
		{ "", 1, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855" },
		{ "abc", 1, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad" },
		{ "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", 1, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1" },
		{ "aaaaaaaaaa", 100000, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0" },
	};
	for (size_t i = 0; i < sizeof known / sizeof known[0]; i++) {
		Sha256 s;
		uint8_t hash[32];
		char text[65];
		sha256_init(&s);
		for (int n = 0; n < known[i].repeat; n++)
			sha256_add(&s, (const uint8_t *)known[i].text, strlen(known[i].text));
		sha256_finish(&s, hash);
		for (int n = 0; n < 32; n++)
			sprintf(text + 2 * n, "%02x", hash[n]);
		CHECK(strcmp(text, known[i].hash) == 0);
	}
}

static int stop_at_percent, last_percent;
static bool was_checking;

static bool copy_redraw(App *app) {
	int percent = -1;
	if (app->message && strncmp(app->message, "Deleting", 8) == 0)
		return false;
	const char *sign = app->message ? strchr(app->message, '%') : NULL;
	CHECK(sign != NULL);
	while (sign && sign[-1] >= '0' && sign[-1] <= '9')
		sign--;
	CHECK(sign && sscanf(sign, "%d", &percent) == 1 && percent >= 0 && percent <= 100);
	last_percent = percent;
	was_checking = strncmp(app->message, "Checking", 8) == 0;
	return percent >= stop_at_percent;
}

static void copy_from(App *app, const char *name) {
	select_item(app, name);
	press(app, BUTTON_X);
	pick(app, "Copy");
	CHECK(app->screen == SCREEN_BROWSE && app->clipboard[0]);
	last_percent = 0;
}

static void paste_copied(App *app, const char *name) {
	char label[160];
	snprintf(label, sizeof label, "Paste %s", name);
	press(app, BUTTON_X);
	pick(app, label);
}

static void test_copy(void) {
	App app;
	app_init(&app);
	app.redraw = copy_redraw;
	stop_at_percent = 101;
	char path[160];
	static const char *const folders[] = { "from", "from/sub", "from/sub/empty", "to" };
	for (size_t i = 0; i < 4; i++) {
		snprintf(path, sizeof path, "%s%s", card, folders[i]);
		mkdir(path, 0755);
	}
	write_file("from/a.txt", "alpha");
	write_file("from/none.txt", "");
	/* Bigger than one block, and not a whole number of them. */
	size_t big_size = 2500000;
	char *big = malloc(big_size), *copied = malloc(big_size + 1);
	for (size_t i = 0; i < big_size; i++)
		big[i] = rand();
	snprintf(path, sizeof path, "%sfrom/sub/big.bin", card);
	FILE *f = fopen(path, "wb");
	fwrite(big, 1, big_size, f);
	fclose(f);

	start_browsing(&app);
	pick(&app, "Test card");
	press(&app, BUTTON_X);
	for (int i = 0; i < app.list.count; i++)
		CHECK(strncmp(app.list.items[i].name, "Paste", 5) != 0);
	press(&app, BUTTON_B);

	/* One file. */
	pick(&app, "from");
	copy_from(&app, "a.txt");
	press(&app, BUTTON_B);
	pick(&app, "to");
	paste_copied(&app, "a.txt");
	CHECK(app.screen == SCREEN_BROWSE && selected_is(&app, "a.txt") && strcmp(app.message, "Copied and checked") == 0);
	CHECK(file_is("to/a.txt", "alpha") && file_is("from/a.txt", "alpha") && app.list.count == 1);

	/* The name is taken, so another is asked for until it is free. */
	write_file("to/b.txt", "precious");
	last_percent = 0;
	paste_copied(&app, "a.txt");
	CHECK(app.screen == SCREEN_TAKEN && app.list.count == 3 && app.list.selected == 0);
	pick(&app, "Choose another name");
	CHECK(text_is(&app.name, "a.txt"));
	enter_name(&app, "b.txt");
	CHECK(app.screen == SCREEN_NAME && app.message && file_is("to/b.txt", "precious"));
	enter_name(&app, "c.txt");
	CHECK(selected_is(&app, "c.txt") && file_is("to/c.txt", "alpha") && file_is("to/b.txt", "precious"));

	/* A folder with everything in it, even empty folders. */
	press(&app, BUTTON_B);
	copy_from(&app, "from");
	pick(&app, "to");
	was_checking = false;
	paste_copied(&app, "from");
	CHECK(selected_is(&app, "from") && was_checking && last_percent == 100);
	CHECK(file_is("to/from/a.txt", "alpha") && file_is("to/from/none.txt", "") && exists("to/from/sub/empty"));
	snprintf(path, sizeof path, "%sto/from/sub/big.bin", card);
	f = fopen(path, "rb");
	CHECK(f && fread(copied, 1, big_size + 1, f) == big_size && memcmp(big, copied, big_size) == 0);
	if (f)
		fclose(f);
	snprintf(path, sizeof path, "%sto/from", slot);
	CHECK(item_delete(path, true) == NULL);
	press(&app, BUTTON_Y);

	/* Damage on the card is noticed, and the bad copy goes. So does a copy that
	   the user stops, whether while copying or checking. */
	int count = app.list.count;
	damage_next = "to/from~/sub/big.bin";
	last_percent = 0;
	paste_copied(&app, "from");
	CHECK(!damage_next && strcmp(app.message, "The copy did not match the original") == 0);
	CHECK(app.list.count == count && !exists("to/from~") && !exists("to/from"));
	for (int percent = 20; percent <= 80; percent += 60) {
		stop_at_percent = percent;
		last_percent = 0;
		paste_copied(&app, "from");
		CHECK(strncmp(app.message, "Stopped", 7) == 0 && was_checking == (percent == 80));
		CHECK(app.screen == SCREEN_BROWSE && app.list.count == count && !exists("to/from~") && !exists("to/from"));
	}
	stop_at_percent = 101;

	/* A file that looks like a temporary one is not touched. */
	write_file("to/from~", "mine");
	last_percent = 0;
	paste_copied(&app, "from");
	CHECK(exists("to/from/a.txt") && file_is("to/from~", "mine"));

	/* Not into itself, at any depth. */
	press(&app, BUTTON_B);
	pick(&app, "from");
	pick(&app, "sub");
	paste_copied(&app, "from");
	CHECK(app.message && strstr(app.message, "itself") && !exists("from/sub/from"));

	/* The clipboard follows a rename, and notices when its item has gone. */
	press(&app, BUTTON_B);
	press(&app, BUTTON_B);
	select_item(&app, "from");
	press(&app, BUTTON_X);
	pick(&app, "Rename");
	enter_name(&app, "moved");
	CHECK(strcmp(path_name(app.clipboard), "moved") == 0);
	snprintf(path, sizeof path, "%smoved", slot);
	CHECK(item_delete(path, true) == NULL);
	press(&app, BUTTON_Y);
	paste_copied(&app, "moved");
	CHECK(app.message && strcmp(app.message, "What you copied is no longer there") == 0);

	snprintf(path, sizeof path, "%sto", slot);
	CHECK(item_delete(path, true) == NULL);
	free(big);
	free(copied);
	app_free(&app);
}

static void make_dir(const char *name) {
	char path[160];
	snprintf(path, sizeof path, "%s%s", card, name);
	CHECK(mkdir(path, 0755) == 0);
}

static void cut_from(App *app, const char *name) {
	select_item(app, name);
	press(app, BUTTON_X);
	pick(app, "Cut");
	CHECK(app->screen == SCREEN_BROWSE && app->clipboard[0]);
}

static void empty_drive(const char *drive, const char *const *names) {
	for (; *names; names++) {
		char path[160];
		struct stat st;
		snprintf(path, sizeof path, "%s%s", drive, *names);
		if (stat(path, &st) == 0)
			CHECK(item_delete(path, S_ISDIR(st.st_mode)) == NULL);
	}
}

/* Two folders that overlap: new/ is pasted over old/new/. */
static void make_overlap(App *app) {
	char path[160];
	snprintf(path, sizeof path, "%sold", slot);
	if (exists("old"))
		CHECK(item_delete(path, true) == NULL);
	make_dir("old");
	make_dir("old/new");
	make_dir("old/new/sub");
	make_dir("old/new/clash");
	write_file("old/new/1.txt", "old 1");
	write_file("old/new/2.txt", "old 2");
	write_file("old/new/sub/3.txt", "old 3");
	write_file("old/new/mine.txt", "mine");
	app->message = NULL;
	for (int i = 0; i < 5 && app->folder[0]; i++)
		press(app, BUTTON_B);
	pick(app, "Test card");
	copy_from(app, "new");
	pick(app, "old");
	paste_copied(app, "new");
	CHECK(app->screen == SCREEN_TAKEN);
}

static void test_taken_names(void) {
	App app;
	app_init(&app);
	app.redraw = copy_redraw;
	stop_at_percent = 101;
	make_dir("new");
	make_dir("new/sub");
	make_dir("new/extra");
	write_file("new/1.txt", "new 1");
	write_file("new/2.txt", "new 2");
	write_file("new/sub/3.txt", "new 3");
	write_file("new/sub/4.txt", "new 4");
	write_file("new/extra/5.txt", "new 5");
	write_file("new/clash", "a file here, a folder there");
	start_browsing(&app);

	/* Skip the whole folder, or stop: nothing changes. */
	make_overlap(&app);
	pick(&app, "Skip");
	CHECK(app.screen == SCREEN_BROWSE && strcmp(app.message, "Nothing was copied") == 0 && !exists("old/new/extra"));
	paste_copied(&app, "new");
	press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_BROWSE && strncmp(app.message, "Stopped", 7) == 0 && !exists("old/new/extra"));

	/* Another name for the folder. Menu goes back to the question. */
	paste_copied(&app, "new");
	pick(&app, "Choose another name");
	press_menu_key(&app);
	CHECK(app.screen == SCREEN_TAKEN);
	pick(&app, "Choose another name");
	enter_name(&app, "new2");
	CHECK(selected_is(&app, "new2") && file_is("old/new2/sub/4.txt", "new 4") && file_is("old/new/1.txt", "old 1"));

	/* Merge, deciding one by one. What only the old folder has always stays. */
	make_overlap(&app);
	pick(&app, "Merge the folders");
	CHECK(app.screen == SCREEN_TAKEN && file_is("old/new/extra/5.txt", "new 5") && file_is("old/new/sub/4.txt", "") == false);
	CHECK(file_is("old/new/sub/3.txt", "old 3"));
	pick(&app, "Overwrite");
	CHECK(file_is("old/new/sub/3.txt", "new 3") && file_is("old/new/sub/4.txt", "new 4"));
	CHECK(app.screen == SCREEN_TAKEN);
	pick(&app, "Skip");
	CHECK(file_is("old/new/1.txt", "old 1") && app.screen == SCREEN_TAKEN);
	pick(&app, "Choose another name");
	enter_name(&app, "2 again.txt"); /* goes beside 2.txt, not in the folder on screen */
	CHECK(file_is("old/new/2.txt", "old 2") && file_is("old/new/2 again.txt", "new 2"));
	/* A file cannot overwrite a folder. */
	CHECK(app.screen == SCREEN_TAKEN);
	for (int i = 0; i < app.list.count; i++)
		CHECK(strcmp(app.list.items[i].name, "Overwrite") != 0 && strcmp(app.list.items[i].name, "Merge the folders") != 0);
	pick(&app, "Skip");
	CHECK(app.screen == SCREEN_BROWSE && selected_is(&app, "new") && strcmp(app.message, "Copied and checked. Skipped: 2") == 0);
	CHECK(file_is("old/new/mine.txt", "mine"));

	/* Merge, deciding for all. */
	make_overlap(&app);
	pick(&app, "Merge the folders");
	pick(&app, "Skip all");
	CHECK(app.screen == SCREEN_BROWSE && file_is("old/new/sub/3.txt", "old 3") && file_is("old/new/1.txt", "old 1"));
	CHECK(file_is("old/new/sub/4.txt", "new 4"));
	make_overlap(&app);
	pick(&app, "Merge the folders");
	pick(&app, "Overwrite all");
	CHECK(app.screen == SCREEN_TAKEN); /* still asks about the file and folder */
	pick(&app, "Skip");
	CHECK(file_is("old/new/sub/3.txt", "new 3") && file_is("old/new/1.txt", "new 1") && file_is("old/new/2.txt", "new 2"));
	CHECK(file_is("old/new/mine.txt", "mine") && app.screen == SCREEN_BROWSE);

	/* A bad copy must never cost the file it was to overwrite. */
	make_overlap(&app);
	pick(&app, "Merge the folders");
	damage_next = "old/new/sub/3.txt~";
	pick(&app, "Overwrite");
	CHECK(!damage_next && strstr(app.message, "did not match") && file_is("old/new/sub/3.txt", "old 3"));
	CHECK(strncmp(app.message, "Copied 1, then: ", 16) == 0 && !exists("old/new/sub/3.txt~"));
	CHECK(app.screen == SCREEN_BROWSE && app.paste_items.count == 0);

	/* Nor may the same name on another card. */
	make_overlap(&app);
	pick(&app, "Skip");
	char path[160];
	snprintf(path, sizeof path, "%sold", other_card);
	mkdir(path, 0755);
	snprintf(path, sizeof path, "%sold/1.txt", other_card);
	FILE *f = fopen(path, "wb");
	fputs("from another card", f);
	fclose(f);
	write_file("old/1.txt", "old 1");
	press(&app, BUTTON_B);
	pick(&app, "new");
	copy_from(&app, "1.txt");
	press(&app, BUTTON_B);
	pick(&app, "old");
	paste_copied(&app, "1.txt");
	CHECK(app.screen == SCREEN_TAKEN);
	next_card = other_card;
	pick(&app, "Overwrite");
	f = fopen(path, "rb");
	char text[32] = "";
	CHECK(f && fgets(text, sizeof text, f) && strcmp(text, "from another card") == 0 && app.message);
	fclose(f);
	CHECK(remove(path) == 0);
	snprintf(path, sizeof path, "%sold", other_card);
	CHECK(remove(path) == 0);
	next_card = card;
	press(&app, BUTTON_Y);

	/* Skip skips, even if the name is no longer taken. */
	paste_copied(&app, "1.txt");
	CHECK(app.screen == SCREEN_TAKEN);
	snprintf(path, sizeof path, "%sold/1.txt", card);
	CHECK(remove(path) == 0);
	pick(&app, "Skip");
	CHECK(app.screen == SCREEN_BROWSE && !exists("old/1.txt"));

	/* Pasting something beside itself can only make a second one. */
	for (int i = 0; i < 5 && app.folder[0]; i++)
		press(&app, BUTTON_B);
	pick(&app, "Test card");
	copy_from(&app, "new");
	paste_copied(&app, "new");
	CHECK(app.screen == SCREEN_TAKEN && app.list.count == 2);
	pick(&app, "Choose another name");
	enter_name(&app, "copy");
	CHECK(file_is("copy/sub/4.txt", "new 4") && file_is("new/sub/4.txt", "new 4"));

	/* Merging into a folder of the same name inside itself would never end. */
	make_dir("new/new");
	copy_from(&app, "new"); /* adding to it changed its date */
	pick(&app, "new");
	paste_copied(&app, "new");
	CHECK(app.screen == SCREEN_BROWSE && strstr(app.message, "itself"));

	/* Merging a folder with the one it is in must not overwrite files that are
	   still to be pasted, nor anything else. */
	make_dir("nest");
	for (int cut = 0; cut < 2; cut++) {
		static const char *const nest[] = { "nest/a", NULL };
		empty_drive(card, nest);
		make_dir("nest/a");
		make_dir("nest/a/a");
		make_dir("nest/a/a/a");
		write_file("nest/a/a/a/f", "inner");
		write_file("nest/a/a/f", "original");
		write_file("nest/a/a/g", "new g");
		write_file("nest/a/g", "old g");
		for (int i = 0; i < 5 && app.folder[0]; i++)
			press(&app, BUTTON_B);
		pick(&app, "Test card");
		pick(&app, "nest");
		pick(&app, "a");
		(cut ? cut_from : copy_from)(&app, "a");
		press(&app, BUTTON_B);
		paste_copied(&app, "a");
		pick(&app, "Merge the folders");
		CHECK(app.screen == SCREEN_TAKEN && app.message && strstr(app.message, "Cannot overwrite") && app.list.count == 3);
		CHECK(file_is("nest/a/a/f", "original") && file_is("nest/a/a/a/f", "inner"));
		pick(&app, "Skip all");
		CHECK(app.screen == SCREEN_BROWSE && app.message && strstr(app.message, "Skipped: 2"));
		CHECK(file_is("nest/a/f", "original") && file_is("nest/a/g", "old g") && file_is("nest/a/a/a/f", "inner"));
		CHECK(exists("nest/a/a/f") == !cut && file_is("nest/a/a/g", "new g"));
	}

	static const char *const made[] = { "new", "old", "copy", "nest" };
	for (size_t i = 0; i < 4; i++) {
		snprintf(path, sizeof path, "%s%s", slot, made[i]);
		CHECK(item_delete(path, true) == NULL);
	}
	app_free(&app);
}

/* Pasted into the folder above its own, merging never overwrites: the card may
   take an original's name as the same where the check for originals does not. */
static void test_no_overwrite_above(void) {
	App app;
	app_init(&app);
	app.redraw = copy_redraw;
	stop_at_percent = 101;
	make_dir("x");
	make_dir("x/x");
	write_file("x/x/f.txt", "inner");
	write_file("x/f.txt", "outer");
	start_browsing(&app);
	for (int i = 0; i < 5 && app.folder[0]; i++)
		press(&app, BUTTON_B);
	pick(&app, "Test card");
	pick(&app, "x");
	copy_from(&app, "x");
	press(&app, BUTTON_B);
	paste_copied(&app, "x");
	pick(&app, "Merge the folders");
	CHECK(app.screen == SCREEN_TAKEN && app.message && strstr(app.message, "Cannot overwrite"));
	for (int i = 0; i < app.list.count; i++)
		CHECK(strncmp(app.list.items[i].name, "Overwrite", 9) != 0);
	/* Nor does a choice to overwrite that reaches the paste anyway. */
	app.choices[0] = CHOICE_REPLACE;
	press(&app, BUTTON_A);
	CHECK(app.screen == SCREEN_TAKEN && file_is("x/f.txt", "outer"));
	pick(&app, "Skip");
	CHECK(app.screen == SCREEN_BROWSE && file_is("x/f.txt", "outer") && file_is("x/x/f.txt", "inner"));

	/* From anywhere else, merging still offers to overwrite. */
	make_dir("other");
	make_dir("other/x");
	write_file("other/x/f.txt", "other");
	copy_from(&app, "x");
	pick(&app, "other");
	paste_copied(&app, "x");
	pick(&app, "Merge the folders");
	CHECK(app.screen == SCREEN_TAKEN);
	select_item(&app, "Overwrite");
	select_item(&app, "Overwrite all");
	pick(&app, "Skip all");
	CHECK(app.screen == SCREEN_BROWSE && file_is("other/x/f.txt", "other"));

	static const char *const made[] = { "x", "other" };
	for (size_t i = 0; i < 2; i++) {
		char path[160];
		snprintf(path, sizeof path, "%s%s", slot, made[i]);
		CHECK(item_delete(path, true) == NULL);
	}
	app_free(&app);
}

/* The same for files on the second card. */
static bool second_is(const char *name, const char *expected) {
	char path[160], text[64] = "";
	snprintf(path, sizeof path, "%s%s", second_slot, name);
	FILE *f = fopen(path, "rb");
	if (!f)
		return !expected;
	text[fread(text, 1, sizeof text - 1, f)] = '\0';
	fclose(f);
	return expected && strcmp(text, expected) == 0;
}

static void write_second(const char *name, const char *text) {
	char path[160];
	snprintf(path, sizeof path, "%s%s", second_slot, name);
	if (!text) {
		CHECK(mkdir(path, 0755) == 0);
		return;
	}
	FILE *f = fopen(path, "wb");
	fputs(text, f);
	fclose(f);
}

static void go_to_drive(App *app, const char *label) {
	for (int i = 0; i < 9 && app->folder[0]; i++)
		press(app, BUTTON_B);
	press(app, BUTTON_Y);
	pick(app, label);
}

/* Gives two files the same date. */
static void same_time(const char *a, const char *b) {
	char path[128];
	for (int i = 0; i < 2; i++) {
		snprintf(path, sizeof path, "%s%s", card, i ? b : a);
		CHECK(utime(path, &(struct utimbuf){ 1000000000, 1000000000 }) == 0);
	}
}

static void test_move_within_drive(void) {
	App app;
	app_init(&app);
	app.redraw = copy_redraw;
	stop_at_percent = 101;
	make_dir("box");
	make_dir("things");
	make_dir("things/deep");
	write_file("things/deep/1.txt", "one");
	write_file("note.txt", "note");

	/* The open document follows a moved file. */
	start_browsing(&app);
	pick(&app, "Test card");
	pick(&app, "note.txt");
	press_menu_key(&app);
	pick(&app, "Save as");
	cut_from(&app, "note.txt");
	CHECK(exists("note.txt"));
	pick(&app, "box");
	paste_copied(&app, "note.txt");
	CHECK(strcmp(app.message, "Moved and checked") == 0 && selected_is(&app, "note.txt") && was_checking);
	CHECK(file_is("box/note.txt", "note") && !exists("note.txt") && !app.clipboard[0]);
	CHECK(strcmp(path_name(app.path), "note.txt") == 0 && strstr(app.path, "/box/"));

	/* A folder, but not into itself. */
	go_to_drive(&app, "Test card");
	cut_from(&app, "things");
	pick(&app, "things");
	paste_copied(&app, "things");
	CHECK(strstr(app.message, "itself") && file_is("things/deep/1.txt", "one") && app.clipboard[0]);
	press(&app, BUTTON_B);
	pick(&app, "box");
	stop_at_percent = 1;
	paste_copied(&app, "things");
	CHECK(strcmp(app.message, "Stopped") == 0 && exists("things/deep/1.txt") && !exists("box/things"));
	stop_at_percent = 101;
	paste_copied(&app, "things");
	CHECK(file_is("box/things/deep/1.txt", "one") && !exists("things"));

	/* Overwriting. The old file waits until the new one is known to be right. */
	write_file("note.txt", "newer");
	go_to_drive(&app, "Test card");
	cut_from(&app, "note.txt");
	pick(&app, "box");
	paste_copied(&app, "note.txt");
	pick(&app, "Overwrite");
	CHECK(file_is("box/note.txt", "newer") && !exists("note.txt") && !exists("box/note.txt~"));
	write_file("note.txt", "newest");
	go_to_drive(&app, "Test card");
	cut_from(&app, "note.txt");
	pick(&app, "box");
	paste_copied(&app, "note.txt");
	damage_next = "box/note.txt";
	damage_after = "note.txt";
	pick(&app, "Overwrite");
	CHECK(!damage_next && strcmp(app.message, "Moved, but its contents have changed") == 0);
	CHECK(!exists("note.txt") && exists("box/note.txt") && file_is("box/note.txt~", "newer"));

	/* Overwriting the open file leaves its text only in the editor, and saving it
	   must not silently replace the file that was pasted. The size and date are the
	   same here, as they can be on a FlippyDrive. */
	CHECK(app.doc.modified); /* from being overwritten above */
	app.doc.modified = false;
	for (int cut = 0; cut < 2; cut++) {
		write_file("box/note.txt", "old");
		write_file("note.txt", "new");
		same_time("box/note.txt", "note.txt");
		back_to_text(&app);
		press_menu_key(&app);
		pick(&app, "Close");
		go_to_drive(&app, "Test card");
		pick(&app, "box");
		pick(&app, "note.txt");
		press_menu_key(&app);
		pick(&app, "Save as");
		go_to_drive(&app, "Test card");
		(cut ? cut_from : copy_from)(&app, "note.txt");
		pick(&app, "box");
		paste_copied(&app, "note.txt");
		stop_at_percent = 1;
		pick(&app, "Overwrite");
		CHECK(file_is("box/note.txt", "old") && !app.doc.modified);
		stop_at_percent = 101;
		paste_copied(&app, "note.txt");
		pick(&app, "Overwrite");
		CHECK(file_is("box/note.txt", "new") && app.doc.modified && text_is(&app.doc, "old"));
		same_time("box/note.txt", "box/note.txt");
		back_to_text(&app);
		press_menu_key(&app);
		pick(&app, "Save");
		CHECK(app.screen == SCREEN_CONFIRM && file_is("box/note.txt", "new"));
		press(&app, BUTTON_A);
		CHECK(app.screen == SCREEN_EDIT && app.doc.modified);
		app.doc.modified = false;
	}
	press_menu_key(&app);
	pick(&app, "Close");

	/* Merging. Skipped files stay behind, so their folder does too. */
	static const char *const all[] = { "box", "things", "note.txt", "from", NULL };
	empty_drive(card, all);
	make_dir("box");
	make_dir("box/from");
	make_dir("from");
	make_dir("from/sub");
	write_file("box/from/a.txt", "old a");
	write_file("from/a.txt", "new a");
	write_file("from/b.txt", "new b");
	write_file("from/sub/c.txt", "new c");
	go_to_drive(&app, "Test card");
	cut_from(&app, "from");
	pick(&app, "box");
	paste_copied(&app, "from");
	pick(&app, "Merge the folders");
	pick(&app, "Skip");
	CHECK(file_is("box/from/a.txt", "old a") && file_is("from/a.txt", "new a") && !exists("from/b.txt") && !exists("from/sub"));
	CHECK(file_is("box/from/b.txt", "new b") && file_is("box/from/sub/c.txt", "new c"));
	CHECK(strcmp(app.message, "Moved and checked. Skipped: 1") == 0 && app.clipboard[0]);
	paste_copied(&app, "from");
	pick(&app, "Merge the folders");
	pick(&app, "Overwrite");
	CHECK(file_is("box/from/a.txt", "new a") && !exists("from") && !app.clipboard[0]);
	empty_drive(card, all);
	app_free(&app);
}

/* Fills the first card for a move onto the second, and cuts. */
static void prepare_move(App *app) {
	static const char *const here[] = { "from", NULL }, *const there[] = { "from", "from~", NULL };
	empty_drive(card, here);
	empty_drive(second_slot, there);
	make_dir("from");
	make_dir("from/sub");
	write_file("from/a.txt", "new a");
	write_file("from/b.txt", "new b");
	write_file("from/sub/c.txt", "new c");
	go_to_drive(app, "Test card");
	cut_from(app, "from");
}

static bool originals_intact(void) {
	return file_is("from/a.txt", "new a") && file_is("from/b.txt", "new b") && file_is("from/sub/c.txt", "new c");
}

static void test_move_between_drives(void) {
	App app;
	app_init(&app);
	app.redraw = copy_redraw;
	stop_at_percent = 101;
	snprintf(second_slot, sizeof second_slot, "%s/second/", temp);
	mkdir(second_slot, 0755);
	start_browsing(&app);

	prepare_move(&app);
	go_to_drive(&app, "Second card");
	paste_copied(&app, "from");
	CHECK(strcmp(app.message, "Moved and checked") == 0 && !exists("from") && !app.clipboard[0]);
	CHECK(second_is("from/a.txt", "new a") && second_is("from/sub/c.txt", "new c"));

	/* Stopping, or a bad copy, leaves every original. */
	prepare_move(&app);
	go_to_drive(&app, "Second card");
	for (int percent = 20; percent <= 80; percent += 60) {
		stop_at_percent = percent;
		paste_copied(&app, "from");
		CHECK(strncmp(app.message, "Stopped", 7) == 0 && originals_intact() && second_is("from/a.txt", NULL) && app.clipboard[0]);
	}
	stop_at_percent = 101;

	/* Even if other items in the same paste were fine: nothing is deleted until
	   everything is done. */
	write_second("from", NULL);
	write_second("from/b.txt", "old b");
	press(&app, BUTTON_Y);
	paste_copied(&app, "from");
	pick(&app, "Merge the folders");
	CHECK(app.screen == SCREEN_TAKEN && second_is("from/sub/c.txt", "new c") && second_is("from/a.txt", "new a") && originals_intact());
	press(&app, BUTTON_B);
	CHECK(strcmp(app.message, "Copied 2, then: Stopped") == 0 && originals_intact());

	/* Skipped files keep their original. */
	prepare_move(&app);
	write_second("from", NULL);
	write_second("from/b.txt", "old b");
	go_to_drive(&app, "Second card");
	paste_copied(&app, "from");
	pick(&app, "Merge the folders");
	pick(&app, "Skip");
	CHECK(second_is("from/b.txt", "old b") && file_is("from/b.txt", "new b") && !exists("from/a.txt") && !exists("from/sub"));

	/* Originals that changed since they were copied are kept. */
	prepare_move(&app);
	write_second("from", NULL);
	write_second("from/b.txt", "old b");
	go_to_drive(&app, "Second card");
	paste_copied(&app, "from");
	pick(&app, "Merge the folders");
	write_file("from/a.txt", "changed while asking");
	pick(&app, "Overwrite");
	CHECK(file_is("from/a.txt", "changed while asking") && second_is("from/a.txt", "new a") && strstr(app.message, "kept"));

	/* Copy still leaves the original. */
	prepare_move(&app);
	copy_from(&app, "from");
	go_to_drive(&app, "Second card");
	paste_copied(&app, "from");
	CHECK(strcmp(app.message, "Copied and checked") == 0 && originals_intact() && second_is("from/b.txt", "new b"));

	static const char *const names[] = { "from", NULL };
	empty_drive(card, names);
	empty_drive(second_slot, names);
	CHECK(remove(second_slot) == 0);
	strcpy(second_slot, "/nonexistent/");
	app_free(&app);
}

static void test_only_text_opens(void) {
	App app;
	app_init(&app);
	char path[160];
	snprintf(path, sizeof path, "%spicture.bin", card);
	FILE *f = fopen(path, "wb");
	fwrite("GIF\0\1", 1, 5, f);
	fclose(f);
	write_file("accents.txt", "caf\xc3\xa9 \xe9\t\x1b[1m\r\n");

	start_browsing(&app);
	pick(&app, "Test card");
	pick(&app, "picture.bin");
	CHECK(app.screen == SCREEN_BROWSE && app.message && !app.editing && !app.path[0]);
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
	start_browsing(&app);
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

	/* A yes is only for the file the question was about. */
	char other_first[128], text2[32] = "";
	snprintf(other_first, sizeof other_first, "%sfirst.txt", other_card);
	f = fopen(other_first, "wb");
	fputs("precious", f);
	fclose(f);
	next_card = card;
	press(&app, BUTTON_B);
	press_menu_key(&app);
	pick(&app, "first.txt");
	press(&app, BUTTON_START);
	CHECK(app.screen == SCREEN_CONFIRM && app.task == TASK_SAVE);
	next_card = other_card;
	pick(&app, "Replace it");
	CHECK(app.screen == SCREEN_NAME && app.message && strstr(app.message, "nothing was replaced"));
	f = fopen(other_first, "rb");
	CHECK(f && fgets(text2, sizeof text2, f) && strcmp(text2, "precious") == 0);
	fclose(f);
	next_card = card;
	press(&app, BUTTON_START);
	pick(&app, "Replace it");
	CHECK(app.screen == SCREEN_EDIT && file_is("first.txt", "!first card"));

	/* The same for Save, when the file was missing at the question. */
	CHECK(remove(other_first) == 0);
	ed_insert(&app.doc, '?');
	next_card = other_card;
	press_menu_key(&app);
	pick(&app, "Save");
	CHECK(app.screen == SCREEN_CONFIRM && app.task == TASK_RESAVE);
	f = fopen(other_first, "wb");
	fputs("precious", f);
	fclose(f);
	pick(&app, "Save anyway");
	CHECK(app.screen == SCREEN_EDIT && app.doc.modified && app.message && strstr(app.message, "nothing was saved"));
	f = fopen(other_first, "rb");
	CHECK(f && fgets(text2, sizeof text2, f) && strcmp(text2, "precious") == 0);
	fclose(f);
	CHECK(remove(other_first) == 0);
	press_menu_key(&app);
	pick(&app, "Save");
	pick(&app, "Save anyway");
	CHECK(!app.doc.modified && remove(other_first) == 0);

	next_card = card;
	storage_refresh("");
	CHECK(remove(path) == 0);
	app_free(&app);
}

/* Copy and Cut remember the item, not only its path. */
static void test_paste_from_swapped_card(void) {
	App app;
	app_init(&app);
	app.redraw = copy_redraw;
	stop_at_percent = 101;
	char path[128], text[32] = "";
	make_dir("clip");
	make_dir("clip/to");
	write_file("clip/note.txt", "mine");
	snprintf(path, sizeof path, "%sclip", other_card);
	CHECK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof path, "%sclip/to", other_card);
	CHECK(mkdir(path, 0755) == 0);
	snprintf(path, sizeof path, "%sclip/note.txt", other_card);
	FILE *f = fopen(path, "wb");
	fputs("from the other card", f);
	fclose(f);

	start_browsing(&app);
	pick(&app, "Test card");
	pick(&app, "clip");
	for (int cut = 0; cut < 2; cut++) {
		if (cut)
			cut_from(&app, "note.txt");
		else
			copy_from(&app, "note.txt");
		pick(&app, "to");
		next_card = other_card;
		paste_copied(&app, "note.txt");
		CHECK(app.screen == SCREEN_BROWSE && app.list.count == 0 && app.clipboard[0]);
		CHECK(app.message && strcmp(app.message, "The card has changed, so nothing was pasted") == 0);
		f = fopen(path, "rb");
		CHECK(f && fgets(text, sizeof text, f) && strcmp(text, "from the other card") == 0);
		fclose(f);
		next_card = card;
		press(&app, BUTTON_Y);
		press(&app, BUTTON_B);
	}

	/* With the right card back, the cut file moves. */
	pick(&app, "to");
	paste_copied(&app, "note.txt");
	CHECK(strcmp(app.message, "Moved and checked") == 0);
	CHECK(file_is("clip/to/note.txt", "mine") && !exists("clip/note.txt"));

	/* Renaming what was copied does not change what it is. */
	copy_from(&app, "note.txt");
	press(&app, BUTTON_X);
	pick(&app, "Rename");
	enter_name(&app, "renamed.txt");
	press(&app, BUTTON_B);
	paste_copied(&app, "renamed.txt");
	CHECK(strcmp(app.message, "Copied and checked") == 0 && file_is("clip/renamed.txt", "mine"));

	snprintf(path, sizeof path, "%sclip", card);
	CHECK(item_delete(path, true) == NULL);
	snprintf(path, sizeof path, "%sclip", other_card);
	CHECK(item_delete(path, true) == NULL);
	next_card = card;
	storage_refresh("");
	app_free(&app);
}

/* Save must not take a file it could not look up for a missing one. */
static void test_unseen_file_is_not_saved(void) {
	App app;
	app_init(&app);
	write_file("unseen.txt", "old");
	start_browsing(&app);
	pick(&app, "Test card");
	pick(&app, "unseen.txt");
	type(&app.doc, "new ");

	unreadable = "unseen.txt";
	press_menu_key(&app);
	pick(&app, "Save");
	CHECK(app.screen == SCREEN_EDIT && app.doc.modified && app.message && strstr(app.message, "could not check"));
	CHECK(file_is("unseen.txt", "old"));

	/* The same when the error comes only once the question is answered. */
	unreadable = NULL;
	write_file("unseen.txt", "changed");
	press_menu_key(&app);
	pick(&app, "Save");
	CHECK(app.screen == SCREEN_CONFIRM && app.task == TASK_RESAVE);
	unreadable = "unseen.txt";
	pick(&app, "Save anyway");
	CHECK(app.screen == SCREEN_EDIT && app.doc.modified && app.message && strstr(app.message, "could not check"));
	CHECK(file_is("unseen.txt", "changed"));

	unreadable = NULL;
	press_menu_key(&app);
	pick(&app, "Save");
	pick(&app, "Save anyway");
	CHECK(app.screen == SCREEN_EDIT && !app.doc.modified && file_is("unseen.txt", "new old"));
	char path[128];
	snprintf(path, sizeof path, "%sunseen.txt", card);
	CHECK(remove(path) == 0);
	app_free(&app);
}

static bool always(void *context, bool checking, int percent) {
	(void)context;
	(void)checking;
	(void)percent;
	return true;
}

/* A name of the greatest length leaves no room for the ~ of a temporary name. */
static void test_longest_names(void) {
	char from[400], to[400], spare[400], name[256];
	memset(name, 'n', 255);
	name[255] = '\0';
	snprintf(from, sizeof from, "%s%s", slot, name);
	name[254] = 'm';
	snprintf(to, sizeof to, "%s%s", slot, name);
	/* What the temporary name would be without its ~. It must be left alone. */
	snprintf(spare, sizeof spare, "%s%.250s", slot, name);
	FILE *f = fopen(from, "wb");
	fputs("text", f);
	fclose(f);
	f = fopen(spare, "wb");
	fputs("spare", f);
	fclose(f);

	Buffer b;
	bool crlf, moved;
	CHECK(file_load(from, &b, &crlf) == NULL);
	buf_insert(&b, 0, "my ", 3);
	CHECK(file_save(from, &b, crlf) == NULL);
	buf_free(&b);
	CHECK(copy_item(from, to, false, false, always, NULL) == NULL);
	CHECK(remove(from) == 0);
	CHECK(move_item(to, from, false, false, always, NULL, &moved) == NULL && moved);
	CHECK(file_load(from, &b, &crlf) == NULL && b.gap_start == 7 && memcmp(b.data, "my text", 7) == 0);
	buf_free(&b);
	CHECK(file_load(spare, &b, &crlf) == NULL && b.gap_start == 5);
	buf_free(&b);
	CHECK(remove(from) == 0 && remove(spare) == 0);
}

/* A power cut while renaming can leave one file under two names. A hard link
   is the same thing on this machine. */
static void test_twins(void) {
	char path[160], partner[160], numbered[160], moved_to[160], other[160];
	snprintf(path, sizeof path, "%stwin.txt", card);
	snprintf(partner, sizeof partner, "%stwin.txt~", card);
	snprintf(numbered, sizeof numbered, "%stwin.txt~2", card);
	snprintf(moved_to, sizeof moved_to, "%stwin/twin.txt", card);
	snprintf(other, sizeof other, "%sother.txt", card);
	write_file("twin.txt", "old");
	CHECK(link(path, partner) == 0);

	/* Neither name may be saved over, deleted or replaced. */
	Buffer b;
	bool moved;
	CHECK(buf_init(&b, 16) && buf_insert(&b, 0, "new", 3));
	const char *error = file_save(path, &b, false);
	CHECK(error && strstr(error, "two names"));
	CHECK(item_delete(path, false) == error && item_delete(partner, false) == error);
	CHECK(move_item(partner, path, false, true, always, NULL, &moved) == error && !moved);
	CHECK(move_item(path, partner, false, true, always, NULL, &moved) == error && !moved);
	CHECK(copy_item(partner, path, false, true, always, NULL) == error);
	CHECK(file_is("twin.txt", "old") && file_is("twin.txt~", "old"));

	/* The same after a move to another folder was cut short. */
	make_dir("twin");
	CHECK(link(path, moved_to) == 0);
	CHECK(move_item(path, moved_to, false, true, always, NULL, &moved) == error && !moved);
	CHECK(copy_item(path, moved_to, false, true, always, NULL) == error);
	CHECK(file_is("twin.txt", "old") && file_is("twin/twin.txt", "old"));
	CHECK(remove(moved_to) == 0 && remove(partner) == 0);

	/* A name with a number is found too, from either side. */
	write_file("twin.txt~", "rescued");
	CHECK(link(path, numbered) == 0);
	CHECK(file_save(path, &b, false) == error && item_delete(numbered, false) == error);
	CHECK(item_delete(path, false) == error && file_is("twin.txt~2", "old"));
	CHECK(remove(numbered) == 0);

	/* An unrelated file with ~ changes nothing, and is never reused. */
	CHECK(file_save(path, &b, false) == NULL && file_is("twin.txt", "new") && file_is("twin.txt~", "rescued"));
	write_file("other.txt", "other");
	CHECK(copy_item(path, other, false, true, always, NULL) == NULL && file_is("other.txt", "new"));
	CHECK(move_item(other, moved_to, false, false, always, NULL, &moved) == NULL && moved);
	CHECK(item_delete(partner, false) == NULL && item_delete(path, false) == NULL);
	CHECK(item_delete(moved_to, false) == NULL && !exists("twin/twin.txt") && !exists("twin.txt"));
	snprintf(path, sizeof path, "%stwin", card);
	CHECK(rmdir(path) == 0);
	buf_free(&b);
}

/* Each drive is reconnected once before checking, not once per path on it. */
static void test_refresh_once(void) {
	char from[160], to[160], elsewhere[160];
	snprintf(from, sizeof from, "%sonce.txt", slot);
	snprintf(to, sizeof to, "%stwice.txt", slot);
	snprintf(elsewhere, sizeof elsewhere, "%sonce.txt", second_slot);
	FILE *f = fopen(from, "wb");
	fputs("text", f);
	fclose(f);
	refreshes = 0;
	CHECK(copy_item(from, to, false, false, always, NULL) == NULL && refreshes == 1);
	refreshes = 0;
	refresh_drives(from, elsewhere);
	CHECK(refreshes == 2);
	refreshes = 0;
	/* An empty path means every drive, even beside a path on none of them. */
	refresh_drives("/nowhere/once.txt", "");
	CHECK(refreshes == 2);
	CHECK(remove(from) == 0 && remove(to) == 0);
}

/* Once checking starts, the copy cannot be looked up. */
static bool hide_copy(void *context, bool checking, int percent) {
	(void)percent;
	if (checking)
		unreadable = context;
	return true;
}

/* Each failure says what it was and what may be left behind. */
static void test_failure_messages(void) {
	char path[FILE_PATH_SIZE], spare[160], to[160], name[FILE_PATH_SIZE];

	/* Every spare name is taken. */
	snprintf(path, sizeof path, "%smany.txt", slot);
	FILE *f = fopen(path, "wb");
	fputs("old", f);
	fclose(f);
	for (int i = 1; i < 100; i++) {
		snprintf(spare, sizeof spare, i == 1 ? "%s~" : "%s~%d", path, i);
		f = fopen(spare, "wb");
		fclose(f);
	}
	Buffer b;
	CHECK(buf_init(&b, 16) && buf_insert(&b, 0, "new", 3));
	const char *error = file_save(path, &b, false);
	CHECK(error && strcmp(error, "Too many files ending in ~") == 0 && file_is("many.txt", "old"));
	buf_free(&b);
	for (int i = 1; i < 100; i++) {
		snprintf(spare, sizeof spare, i == 1 ? "%s~" : "%s~%d", path, i);
		CHECK(remove(spare) == 0);
	}
	CHECK(remove(path) == 0);

	/* No room for the ~. */
	size_t len = snprintf(path, sizeof path, "%s", slot);
	while (len + 2 < sizeof path)
		len += snprintf(path + len, sizeof path - len, "a/");
	path[sizeof path - 2] = 'a';
	path[sizeof path - 1] = '\0';
	error = temporary_name(path, name);
	CHECK(error && strcmp(error, "The path is too long") == 0);

	/* FAT holds files under 4 GB. Refused at once, before anything is read. */
	snprintf(path, sizeof path, "%shuge.bin", slot);
	snprintf(to, sizeof to, "%shuge copy.bin", slot);
	f = fopen(path, "wb");
	fclose(f);
	file_bits = 33;
	if (truncate(path, 1LL << 32) == 0) {
		error = copy_item(path, to, false, false, always, NULL);
		CHECK(error && strcmp(error, "This drive cannot hold files over 4 GB") == 0);
		CHECK(!exists("huge copy.bin") && !exists("huge copy.bin~"));
	} else {
		puts("could not make a 4 GB sparse file: skipped");
	}
	CHECK(truncate(path, 4) == 0);
	CHECK(copy_item(path, to, false, false, always, NULL) == NULL && exists("huge copy.bin"));
	file_bits = 0;
	CHECK(remove(to) == 0);

	/* A failed copy that cannot be looked up may still be there. */
	snprintf(to, sizeof to, "%sbad.bin", slot);
	damage_next = "bad.bin~";
	error = copy_item(path, to, false, false, hide_copy, "bad.bin~");
	CHECK(!damage_next && unreadable);
	unreadable = NULL;
	CHECK(error && strcmp(error, "Failed. A copy ending in ~ may remain") == 0);
	CHECK(!exists("bad.bin") && exists("bad.bin~"));
	snprintf(spare, sizeof spare, "%sbad.bin~", slot);
	CHECK(remove(spare) == 0 && remove(path) == 0);
}

/* Whatever can be typed and saved can be opened again. */
static void test_size_limit(void) {
	char path[128];
	snprintf(path, sizeof path, "%sfull.txt", slot);
	Editor e = { 0 };
	Buffer b;
	bool crlf;
	CHECK(buf_init(&e.buf, FILE_MAX_SIZE));
	memset(e.buf.data, 'x', FILE_MAX_SIZE);
	for (size_t i = 39; i < FILE_MAX_SIZE; i += 40)
		e.buf.data[i] = '\n';
	e.buf.gap_start = FILE_MAX_SIZE - 1;
	CHECK(ed_insert(&e, 'y') && !ed_insert(&e, 'z') && buf_len(&e.buf) == FILE_MAX_SIZE);

	/* Windows line ends make the file larger than the text. */
	for (int windows = 0; windows < 2; windows++) {
		CHECK(file_save(path, &e.buf, windows) == NULL);
		const char *error = file_load(path, &b, &crlf);
		CHECK(!error && crlf == windows && buf_len(&b) == FILE_MAX_SIZE);
		if (!error)
			buf_free(&b);
	}
	FILE *f = fopen(path, "ab");
	fputc('x', f);
	fclose(f);
	CHECK(file_load(path, &b, &crlf) != NULL);
	CHECK(remove(path) == 0);
	ed_free(&e);
}

/* Saving over a file that cannot be removed leaves nothing behind, every time. */
static void test_read_only_file(void) {
	App app;
	app_init(&app);
	write_file("locked.txt", "old");
	start_browsing(&app);
	pick(&app, "Test card");
	pick(&app, "locked.txt");
	type(&app.doc, "new ");
	undeletable = "locked.txt";
	for (int i = 0; i < 2; i++) {
		press_menu_key(&app);
		pick(&app, "Save");
		CHECK(app.screen == SCREEN_EDIT && app.doc.modified && app.message && strstr(app.message, "Use Save as"));
		CHECK(file_is("locked.txt", "old") && !exists("locked.txt~") && !exists("locked.txt~2"));
	}
	undeletable = NULL;
	press_menu_key(&app);
	pick(&app, "Save");
	CHECK(!app.doc.modified && file_is("locked.txt", "new old"));
	char path[128];
	snprintf(path, sizeof path, "%slocked.txt", card);
	CHECK(remove(path) == 0);
	app_free(&app);
}

static void test_too_deep(void) {
	App app;
	app_init(&app);
	start_browsing(&app);
	pick(&app, "Test card");

	/* A folder that cannot be looked up once made is taken away again. */
	press(&app, BUTTON_X);
	pick(&app, "New folder");
	too_deep = "deep";
	enter_name(&app, "deep");
	too_deep = NULL;
	CHECK(app.screen == SCREEN_NAME && app.message && strcmp(app.message, "This folder is too deep for this drive") == 0);
	CHECK(!exists("deep"));

	enter_name(&app, "shallow");
	CHECK(app.screen == SCREEN_BROWSE && selected_is(&app, "shallow") && exists("shallow"));
	char path[160];
	snprintf(path, sizeof path, "%sshallow", card);
	CHECK(rmdir(path) == 0);
	app_free(&app);
}

/* A name that could not be looked up may be taken, so nothing is written to it. */
static void test_unreadable_names(void) {
	App app;
	app_init(&app);
	make_dir("busy");
	make_dir("busy/src");
	write_file("busy/taken.txt", "keep");
	write_file("busy/other.txt", "other");
	write_file("busy/doc.txt", "doc");
	write_file("busy/doc.txt~", "spare");
	write_file("busy/src/taken.txt", "new");
	start_browsing(&app);
	pick(&app, "Test card");
	pick(&app, "busy");

	press(&app, BUTTON_X);
	pick(&app, "New file");
	unreadable = "busy/taken.txt";
	enter_name(&app, "taken.txt");
	CHECK(app.screen == SCREEN_NAME && app.message && file_is("busy/taken.txt", "keep"));
	press_menu_key(&app);

	select_item(&app, "doc.txt");
	press(&app, BUTTON_X);
	pick(&app, "Rename");
	enter_name(&app, "taken.txt");
	CHECK(app.screen == SCREEN_NAME && app.message && file_is("busy/taken.txt", "keep") && file_is("busy/doc.txt", "doc"));
	press_menu_key(&app);

	unreadable = NULL;
	pick(&app, "src");
	copy_from(&app, "taken.txt");
	press(&app, BUTTON_B);
	unreadable = "busy/taken.txt";
	paste_copied(&app, "taken.txt");
	CHECK(app.screen == SCREEN_BROWSE && app.message && strstr(app.message, "could not check"));
	CHECK(file_is("busy/taken.txt", "keep"));
	unreadable = NULL;
	paste_copied(&app, "taken.txt");
	CHECK(app.screen == SCREEN_TAKEN);
	pick(&app, "Choose another name");
	unreadable = "busy/other.txt";
	enter_name(&app, "other.txt");
	CHECK(app.screen == SCREEN_NAME && app.message && file_is("busy/other.txt", "other"));
	unreadable = NULL;
	press_menu_key(&app);
	pick(&app, "Skip");

	/* Saving never writes over a spare copy it could not see. */
	pick(&app, "doc.txt");
	type(&app.doc, "my ");
	unreadable = "busy/doc.txt~";
	press_menu_key(&app);
	pick(&app, "Save");
	CHECK(app.doc.modified && file_is("busy/doc.txt~", "spare") && file_is("busy/doc.txt", "doc"));
	unreadable = NULL;
	press_menu_key(&app);
	pick(&app, "Save as");
	select_item(&app, "taken.txt");
	press(&app, BUTTON_A);
	unreadable = "busy/taken.txt";
	press(&app, BUTTON_START);
	CHECK(app.screen == SCREEN_NAME && app.message && file_is("busy/taken.txt", "keep"));
	unreadable = NULL;

	static const char *const created[] = { "src/taken.txt", "src", "taken.txt", "other.txt", "doc.txt", "doc.txt~", "" };
	for (size_t i = 0; i < sizeof created / sizeof created[0]; i++) {
		char path[160];
		snprintf(path, sizeof path, "%sbusy/%s", card, created[i]);
		CHECK(remove(path) == 0);
	}
	app_free(&app);
}

/* The card's library looks up "a." as "a", so such names are never used. */
static void test_trailing_dots(void) {
	App app;
	app_init(&app);
	app.redraw = copy_redraw;
	stop_at_percent = 101;
	make_dir("dots");
	make_dir("dots/d.");
	make_dir("dots/src");
	make_dir("dots/to");
	write_file("dots/a", "real a");
	write_file("dots/a.", "dotted");
	write_file("dots/src/b.", "dotted b");
	write_file("dots/src/ok.txt", "ok");
	start_browsing(&app);
	pick(&app, "Test card");
	pick(&app, "dots");

	/* Typed names. */
	static const char *const bad[] = { "c.", "c " };
	static const char *const actions[] = { "New file", "New folder", "Rename" };
	for (int i = 0; i < 2; i++) {
		for (int k = 0; k < 3; k++) {
			select_item(&app, "a");
			press(&app, BUTTON_X);
			pick(&app, actions[k]);
			enter_name(&app, bad[i]);
			CHECK(app.screen == SCREEN_NAME && app.message && strstr(app.message, "end in a dot"));
			CHECK(!exists("dots/c") && !exists("dots/c.") && !exists("dots/c ") && file_is("dots/a", "real a"));
			press_menu_key(&app);
		}
	}

	/* Listed names: nothing opens, and no actions are offered. */
	pick(&app, "a.");
	CHECK(app.screen == SCREEN_BROWSE && app.message && strstr(app.message, "dot") && !app.path[0]);
	press(&app, BUTTON_X);
	CHECK(app.screen == SCREEN_BROWSE && app.message && strstr(app.message, "dot"));
	pick(&app, "d.");
	CHECK(app.screen == SCREEN_BROWSE && app.message && strstr(app.message, "dot") && selected_is(&app, "d."));
	CHECK(file_is("dots/a", "real a") && file_is("dots/a.", "dotted"));

	/* A folder holding such a name is not copied, moved or merged. */
	copy_from(&app, "src");
	pick(&app, "to");
	paste_copied(&app, "src");
	CHECK(app.screen == SCREEN_BROWSE && app.message && strstr(app.message, "ending in a dot"));
	CHECK(!exists("dots/to/src") && !exists("dots/to/src~"));
	make_dir("dots/to/src");
	paste_copied(&app, "src");
	pick(&app, "Merge the folders");
	CHECK(app.screen == SCREEN_BROWSE && app.message && strstr(app.message, "ending in a dot"));
	CHECK(!exists("dots/to/src/ok.txt") && !exists("dots/to/src/b."));
	press(&app, BUTTON_B);
	select_item(&app, "src");
	press(&app, BUTTON_X);
	pick(&app, "Cut");
	pick(&app, "to");
	pick(&app, "src");
	paste_copied(&app, "src");
	CHECK(app.screen == SCREEN_BROWSE && app.message && strstr(app.message, "ending in a dot"));
	CHECK(file_is("dots/src/b.", "dotted b") && file_is("dots/src/ok.txt", "ok") && !exists("dots/to/src/src"));

	/* Saving: neither a typed name nor a listed one. */
	for (int i = 0; i < 10 && app.screen == SCREEN_BROWSE && app.folder[0]; i++)
		press(&app, BUTTON_B);
	press(&app, BUTTON_START);
	pick(&app, "New document");
	press_menu_key(&app);
	pick(&app, "Save as");
	pick(&app, "Test card");
	pick(&app, "dots");
	pick(&app, "[Save in this folder]");
	for (int i = 0; i < 2; i++) {
		enter_name(&app, bad[i]);
		CHECK(app.screen == SCREEN_NAME && app.message && strstr(app.message, "end in a dot"));
		CHECK(!exists("dots/c") && !exists("dots/c.") && !exists("dots/c "));
	}
	press_menu_key(&app);
	pick(&app, "a.");
	CHECK(app.screen == SCREEN_BROWSE && app.message && strstr(app.message, "dot"));
	CHECK(file_is("dots/a", "real a") && file_is("dots/a.", "dotted"));

	static const char *const created[] = { "a", "a.", "d.", "src/b.", "src/ok.txt", "src", "to/src", "to", "" };
	for (size_t i = 0; i < sizeof created / sizeof created[0]; i++) {
		char path[160];
		snprintf(path, sizeof path, "%sdots/%s", card, created[i]);
		CHECK(remove(path) == 0);
	}
	app_free(&app);
}

/* True if the Menu key on screen shows this label, as ui.c lays it out. */
static bool menu_key_shows(App *app, const char *label) {
	static Canvas c, expected;
	c.w = 720;
	c.h = 480;
	app->wide = true;
	ui_draw(&c, app, false);
	expected = c;
	int margin_x = c.w / 20, margin_y = c.h * 6 / 100, w = c.w - 2 * margin_x, cell = w / KB_COLS;
	int x = margin_x + (w - cell * KB_COLS) / 2 + 4 * cell + 1;
	int y = c.h - margin_y - 26 + 1;
	int len = strlen(label);
	draw_rect(&expected, x, y, cell - 2, 24, COLOR_KEY_SPECIAL);
	draw_text(&expected, x + (cell - 2 - len * font_9x18b.w) / 2, y + (24 - font_9x18b.h) / 2, &font_9x18b, label, len, COLOR_INK,
	          COLOR_KEY_SPECIAL);
	return memcmp(c.pixels, expected.pixels, c.w * c.h) == 0;
}

/* While editing: Start for the menu, Z Shift, Y Symbols, R new line and L end
   or start of line. Naming has no menu, so Start and R confirm. */
static void test_buttons(void) {
	App app;
	app_init(&app);
	static const char *const editing[] = { "Save", "Save as", "Close", "Aspect ratio: 4:3" };
	start_browsing(&app);
	press(&app, BUTTON_START);
	pick(&app, "New document");
	CHECK(menu_key_shows(&app, "Menu") && !menu_key_shows(&app, "Back"));
	app.wide = false;

	press(&app, BUTTON_START);
	CHECK(app.screen == SCREEN_MENU && list_is(&app, editing, 4));
	press(&app, BUTTON_B);
	CHECK(app.screen == SCREEN_EDIT);

	type(&app.doc, "ab");
	press(&app, BUTTON_R);
	type(&app.doc, "cd");
	CHECK(text_is(&app.doc, "ab\ncd") && ed_line(&app.doc) == 1);
	ed_up(&app.doc);
	ed_left(&app.doc);
	CHECK(ed_column(&app.doc) == 1);
	press(&app, BUTTON_L);
	CHECK(ed_line(&app.doc) == 0 && ed_column(&app.doc) == 2);
	press(&app, BUTTON_L);
	CHECK(ed_line(&app.doc) == 0 && ed_column(&app.doc) == 0);
	press(&app, BUTTON_L);
	CHECK(ed_column(&app.doc) == 2);
	press(&app, BUTTON_R);
	CHECK(text_is(&app.doc, "ab\n\ncd") && ed_line(&app.doc) == 1 && app.screen == SCREEN_EDIT);

	/* Z goes through Shift, Shift Lock and off; Y changes to symbols and back. */
	app.keyboard.row = 1;
	app.keyboard.col = 0;
	press(&app, BUTTON_Z);
	CHECK(app.keyboard.shift == SHIFT_ONCE && kb_selected(&app.keyboard).ch == 'Q');
	press(&app, BUTTON_Z);
	CHECK(app.keyboard.shift == SHIFT_LOCK);
	press(&app, BUTTON_Z);
	CHECK(app.keyboard.shift == SHIFT_OFF);
	press(&app, BUTTON_Y);
	CHECK(app.keyboard.layer == LAYER_SYMBOLS && kb_selected(&app.keyboard).ch == '!');
	press(&app, BUTTON_Y);
	CHECK(app.keyboard.layer == LAYER_LETTERS && app.keyboard.shift == SHIFT_OFF);
	CHECK(text_is(&app.doc, "ab\n\ncd") && app.screen == SCREEN_EDIT);

	/* The name screen: the Menu key cancels and is named Back, Start and R confirm. */
	press(&app, BUTTON_START);
	pick(&app, "Save as");
	pick(&app, "Test card");
	pick(&app, "[Save in this folder]");
	CHECK(menu_key_shows(&app, "Back"));
	app.wide = false;
	press(&app, BUTTON_L);
	CHECK(app.name.cursor == buf_len(&app.name.buf));
	press(&app, BUTTON_L);
	CHECK(app.name.cursor == 0);
	press(&app, BUTTON_L);
	for (int i = 0; i < 4; i++)
		press(&app, BUTTON_B);
	press(&app, BUTTON_R);
	CHECK(app.screen == SCREEN_NAME && app.message && strcmp(app.message, "Type a name first") == 0);
	press_menu_key(&app);
	CHECK(app.screen == SCREEN_BROWSE && app.task == TASK_SAVE);
	pick(&app, "[Save in this folder]");
	press(&app, BUTTON_Z);
	type(&app.name, "r");
	press(&app, BUTTON_R);
	CHECK(app.screen == SCREEN_EDIT && file_is("r.txt", "ab\n\ncd"));
	press(&app, BUTTON_START);
	pick(&app, "Save as");
	pick(&app, "[Save in this folder]");
	enter_name(&app, "s.txt"); /* with Start */
	CHECK(app.screen == SCREEN_EDIT && file_is("s.txt", "ab\n\ncd"));

	/* The browser's Z and R are its own. */
	press(&app, BUTTON_START);
	pick(&app, "Close");
	CHECK(app.screen == SCREEN_BROWSE && selected_is(&app, "s.txt"));
	press(&app, BUTTON_Z);
	CHECK(app.screen == SCREEN_BROWSE && strcmp(app.folder, slot) == 0);

	char path[128];
	snprintf(path, sizeof path, "%sr.txt", card);
	CHECK(remove(path) == 0);
	snprintf(path, sizeof path, "%ss.txt", card);
	CHECK(remove(path) == 0);
	app_free(&app);
}

static void test_held_buttons_do_not_leak(void) {
	App app;
	app_init(&app);
	start_browsing(&app);
	press(&app, BUTTON_START);
	pick(&app, "New document");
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

	for (int i = 0; i < 32; i++) {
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
		snprintf(app.folder, sizeof app.folder, "sp2:/a folder with a long name/and another one inside it/more/");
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
	test_line_number();
	test_tabs();
	test_scrolling();
	test_keyboard_covers_ascii();
	test_keyboard_movement();
	test_shift();
	test_repeat();
	test_stick();
	test_start();
	test_files();
	test_menus();
	test_close_and_save();
	test_folder_history();
	test_actions();
	test_delete();
	test_sha256();
	test_copy();
	test_taken_names();
	test_no_overwrite_above();
	test_move_within_drive();
	test_move_between_drives();
	test_only_text_opens();
	test_swapping_cards();
	test_unseen_file_is_not_saved();
	test_paste_from_swapped_card();
	test_unreadable_names();
	test_too_deep();
	test_trailing_dots();
	test_read_only_file();
	test_size_limit();
	test_longest_names();
	test_refresh_once();
	test_twins();
	test_failure_messages();
	test_buttons();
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
