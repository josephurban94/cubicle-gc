#include "ui.h"

#include <stdio.h>
#include <string.h>

#define BAR_H 24
#define KEY_H 26
#define KEY_GAP 2

typedef struct {
	Canvas *canvas;
	const Font *font;
	int x, y, w, h; /* area safe from overscan */
} View;

/* Text too long for the bar loses its beginning: the end of a path says more. */
static void draw_bar(const View *v, int y, const char *left, const char *right) {
	const Font *font = v->font;
	int right_len = strlen(right);
	int left_max = v->w / font->w - 2 - (right_len ? right_len + 1 : 0);
	int left_len = strlen(left);
	int text_y = y + (BAR_H - font->h) / 2;

	if (left_len > left_max)
		left += left_len - left_max;
	draw_rect(v->canvas, v->x, y, v->w, BAR_H, COLOR_BAR);
	draw_text(v->canvas, v->x + font->w, text_y, font, left, left_max, COLOR_INK, COLOR_BAR);
	draw_text(v->canvas, v->x + v->w - (right_len + 1) * font->w, text_y, font, right, right_len, COLOR_INK, COLOR_BAR);
}

static void draw_document(const View *v, const Editor *ed, int y, int rows, bool cursor_on) {
	const Font *font = v->font;
	size_t cols = v->w / font->w;
	size_t len = buf_len(&ed->buf);
	size_t pos = ed->top;

	for (int row = 0; row < rows; row++, y += font->h) {
		size_t col = 0;
		while (pos <= len) {
			char c = pos < len ? buf_at(&ed->buf, pos) : '\n';
			bool cursor = cursor_on && pos == ed->cursor;
			bool blank = c == '\n' || c == '\t';
			if (col >= ed->left && col < ed->left + cols && (cursor || !blank))
				draw_char(v->canvas, v->x + (col - ed->left) * font->w, y, font, blank ? ' ' : c,
				          cursor ? COLOR_HIGHLIGHT_INK : COLOR_INK, cursor ? COLOR_HIGHLIGHT : COLOR_PAGE);
			pos++;
			if (c == '\n')
				break;
			col = ed_advance(col, c);
		}
	}
}

static const char *key_label(Key key, const Keyboard *kb, bool naming, char buffer[2]) {
	switch (key.type) {
	case KEY_SPACE: return "Space";
	case KEY_TAB: return "Tab";
	case KEY_ENTER: return "Enter";
	case KEY_DELETE: return "Del";
	case KEY_MENU: return naming ? "Back" : "Menu";
	case KEY_SHIFT: return kb->shift == SHIFT_LOCK ? "Shift Lock" : "Shift";
	case KEY_LAYER: return kb->layer == LAYER_LETTERS ? "Symbols" : "Letters";
	case KEY_CHAR: break;
	}
	buffer[0] = key.ch;
	buffer[1] = '\0';
	return buffer;
}

static void draw_keyboard(const View *v, const Keyboard *kb, bool naming, int top) {
	const Font *font = v->font;
	int cell = v->w / KB_COLS;
	int left = v->x + (v->w - cell * KB_COLS) / 2;
	Key selected = kb_selected(kb);

	for (int row = 0; row < KB_ROWS; row++) {
		for (int col = 0; col < KB_COLS;) {
			Key key = kb_key_at(kb, row, col);
			PaletteColor bg = key.type == KEY_CHAR ? COLOR_KEY : COLOR_KEY_SPECIAL;
			PaletteColor fg = COLOR_INK;
			if (key.type == KEY_SHIFT && kb->layer == LAYER_LETTERS && kb->shift != SHIFT_OFF)
				bg = COLOR_ACTIVE;
			if (row == kb->row && key.col == selected.col) {
				bg = COLOR_HIGHLIGHT;
				fg = COLOR_HIGHLIGHT_INK;
			}

			int x = left + key.col * cell + KEY_GAP / 2;
			int y = top + row * KEY_H + KEY_GAP / 2;
			int w = key.span * cell - KEY_GAP;
			int h = KEY_H - KEY_GAP;
			char buffer[2];
			const char *label = key_label(key, kb, naming, buffer);
			int len = strlen(label);

			draw_rect(v->canvas, x, y, w, h, bg);
			draw_text(v->canvas, x + (w - len * font->w) / 2, y + (h - font->h) / 2, font, label, len, fg, bg);
			col = key.col + key.span;
		}
	}
}

static void draw_text_screen(const View *v, App *app, bool cursor_on) {
	bool naming = app->screen == SCREEN_NAME;
	Editor *ed = naming ? &app->name : &app->doc;
	int page_y = v->y + BAR_H;
	int keys_y = v->y + v->h - KB_ROWS * KEY_H;
	int help_y = keys_y - BAR_H - KEY_GAP;
	int rows = (help_y - page_y) / v->font->h;
	char title[PATH_SIZE + 16], position[48] = "";

	if (naming && app->naming == NAME_RENAME) {
		snprintf(title, sizeof title, "Rename %s", app->target);
	} else if (naming) {
		char folder[PATH_SIZE];
		name_folder(app, folder);
		snprintf(title, sizeof title, "%s in %s", app->naming == NAME_NEW_FILE ? "New file"
		         : app->naming == NAME_NEW_FOLDER ? "New folder"
		         : app->naming == NAME_PASTE ? "Paste" : "Save", folder);
	} else {
		/* The whole path, so files with the same name in different folders differ. */
		snprintf(title, sizeof title, "%s%s", app->path[0] ? app->path : "Untitled", app->doc.modified ? " *" : "");
		snprintf(position, sizeof position, "%u:%u", (unsigned)ed_line(ed) + 1, (unsigned)ed_column(ed) + 1);
	}
	const char *help = naming ? "Type a name, then press Start   Back key: cancel"
	                          : "B Back  X Space  Z Shift  Y Symbols  Start Menu";

	ed_scroll(ed, rows, v->w / v->font->w);
	draw_bar(v, v->y, title, position);
	draw_rect(v->canvas, v->x, page_y, v->w, help_y - page_y, COLOR_PAGE);
	draw_document(v, ed, page_y, rows, cursor_on);
	draw_bar(v, help_y, app->message ? app->message : help, "");
	draw_keyboard(v, &app->keyboard, naming, keys_y);
}

static void draw_list_screen(const View *v, const App *app) {
	const Font *font = v->font;
	const List *list = &app->list;
	int page_y = v->y + BAR_H;
	int help_y = v->y + v->h - BAR_H;
	int rows = (help_y - page_y) / BAR_H;
	int cols = v->w / font->w - 2;
	char title[2 * PATH_SIZE];

	switch (app->screen) {
	case SCREEN_BROWSE:
		snprintf(title, sizeof title, "%s %s", app->task == TASK_SAVE ? "Save in" : "Open", app->folder);
		break;
	case SCREEN_ACTIONS: snprintf(title, sizeof title, "%s%s", app->folder, app->target); break;
	case SCREEN_TAKEN:
		snprintf(title, sizeof title, "%s%s already exists", path_name(app->paste_to),
		         app->paste_items.count ? app->paste_items.items[app->paste_items.count - 1].name : "");
		break;
	case SCREEN_DELETE:
		snprintf(title, sizeof title, S_ISDIR(app->target_stat.st_mode) ? "Delete %s and everything in it?" : "Delete %s?", app->target);
		break;
	case SCREEN_CONFIRM:
		strcpy(title, app->task == TASK_SAVE ? "That file already exists"
		            : app->task == TASK_RESAVE ? "The file on the drive is missing or different"
		                                       : "The text has unsaved changes");
		break;
	default:
		strcpy(title, "Cubicle " VERSION);
	}

	const char *help = app->screen == SCREEN_TAKEN ? "A Choose  B Stop pasting"
	                 : app->screen != SCREEN_BROWSE ? "A Choose  B Back"
	                 : app->folder[0] ? "A Choose  B Up  L Back  R Forward  Y Refresh  X Actions"
	                 : app->task == TASK_SAVE ? "A Choose  B Cancel  L Back  R Forward  Y Refresh"
	                                          : "A Choose  L Back  R Forward  Y Refresh  Start Menu";

	/* Keep the selection in the middle until the list reaches an end. */
	int top = list->selected - rows / 2;
	if (top > list->count - rows)
		top = list->count - rows;
	if (top < 0)
		top = 0;

	/* Shown in the menus and here, so that a report can name the version. */
	bool drives = app->screen == SCREEN_BROWSE && !app->folder[0];
	draw_bar(v, v->y, title, drives ? "Cubicle " VERSION : "");
	draw_rect(v->canvas, v->x, page_y, v->w, help_y - page_y, COLOR_PAGE);
	for (int row = 0; row < rows && top + row < list->count; row++) {
		const ListItem *item = &list->items[top + row];
		bool selected = top + row == list->selected;
		PaletteColor fg = selected ? COLOR_HIGHLIGHT_INK : COLOR_INK;
		PaletteColor bg = selected ? COLOR_HIGHLIGHT : COLOR_PAGE;
		int y = page_y + row * BAR_H;
		int len = strlen(item->name);
		draw_rect(v->canvas, v->x, y, v->w, BAR_H, bg);
		y += (BAR_H - font->h) / 2;
		draw_text(v->canvas, v->x + font->w, y, font, item->name, cols, fg, bg);
		if (item->is_dir && len < cols)
			draw_text(v->canvas, v->x + (len + 1) * font->w, y, font, "/", 1, fg, bg);
	}
	draw_bar(v, help_y, app->message ? app->message : help, "");
}

void ui_draw(Canvas *c, App *app, bool cursor_on) {
	/* CRTs hide the edges of the picture, so keep everything well inside.
	   A 4:3 picture is 640 pixels wide and has a further border outside it. */
	int margin_x = c->w / 20;
	int margin_y = c->h * 6 / 100;
	View v = {
		.canvas = c,
		.font = app->wide ? &font_9x18b : &font_10x20,
		.x = margin_x,
		.y = margin_y,
		.w = c->w - 2 * margin_x,
		.h = c->h - 2 * margin_y,
	};

	draw_rect(c, 0, 0, c->w, c->h, COLOR_DESK);
	if (app->screen == SCREEN_EDIT || app->screen == SCREEN_NAME)
		draw_text_screen(&v, app, cursor_on);
	else
		draw_list_screen(&v, app);
}
