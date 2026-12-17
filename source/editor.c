#include "editor.h"

#include <string.h>

#include "file.h"

static size_t line_start(const Editor *e, size_t pos) {
	while (pos > 0 && buf_at(&e->buf, pos - 1) != '\n')
		pos--;
	return pos;
}

static size_t line_end(const Editor *e, size_t pos) {
	size_t len = buf_len(&e->buf);
	while (pos < len && buf_at(&e->buf, pos) != '\n')
		pos++;
	return pos;
}

size_t ed_advance(size_t col, char c) {
	return c == '\t' ? col + TAB_WIDTH - col % TAB_WIDTH : col + 1;
}

size_t ed_column(const Editor *e) {
	size_t col = 0;
	for (size_t i = line_start(e, e->cursor); i < e->cursor; i++)
		col = ed_advance(col, buf_at(&e->buf, i));
	return col;
}

size_t ed_line(const Editor *e) {
	return e->line;
}

/* Last position on the line at start whose column does not exceed goal. */
static size_t pos_at_column(const Editor *e, size_t start, size_t goal) {
	size_t end = line_end(e, start);
	size_t col = 0;
	size_t pos = start;
	while (pos < end) {
		col = ed_advance(col, buf_at(&e->buf, pos));
		if (col > goal)
			break;
		pos++;
	}
	return pos;
}

bool ed_init(Editor *e) {
	memset(e, 0, sizeof *e);
	return buf_init(&e->buf, 4096);
}

void ed_free(Editor *e) {
	buf_free(&e->buf);
	memset(e, 0, sizeof *e);
}

bool ed_insert(Editor *e, char c) {
	/* Longer text could be saved but not opened again. */
	if (buf_len(&e->buf) >= FILE_MAX_SIZE || !buf_insert(&e->buf, e->cursor, &c, 1))
		return false;
	e->cursor++;
	e->line += c == '\n';
	e->goal_col = ed_column(e);
	e->modified = true;
	return true;
}

void ed_backspace(Editor *e) {
	if (e->cursor == 0)
		return;
	e->cursor--;
	e->line -= buf_at(&e->buf, e->cursor) == '\n';
	buf_delete(&e->buf, e->cursor, 1);
	e->goal_col = ed_column(e);
	e->modified = true;
}

void ed_delete(Editor *e) {
	if (e->cursor == buf_len(&e->buf))
		return;
	buf_delete(&e->buf, e->cursor, 1);
	e->goal_col = ed_column(e);
	e->modified = true;
}

void ed_left(Editor *e) {
	if (e->cursor > 0) {
		e->cursor--;
		e->line -= buf_at(&e->buf, e->cursor) == '\n';
	}
	e->goal_col = ed_column(e);
}

void ed_right(Editor *e) {
	if (e->cursor < buf_len(&e->buf)) {
		e->line += buf_at(&e->buf, e->cursor) == '\n';
		e->cursor++;
	}
	e->goal_col = ed_column(e);
}

void ed_up(Editor *e) {
	size_t start = line_start(e, e->cursor);
	if (start > 0) {
		e->cursor = pos_at_column(e, line_start(e, start - 1), e->goal_col);
		e->line--;
	}
}

void ed_down(Editor *e) {
	size_t end = line_end(e, e->cursor);
	if (end < buf_len(&e->buf)) {
		e->cursor = pos_at_column(e, end + 1, e->goal_col);
		e->line++;
	}
}

void ed_home(Editor *e) {
	e->cursor = line_start(e, e->cursor);
	e->goal_col = 0;
}

void ed_end(Editor *e) {
	e->cursor = line_end(e, e->cursor);
	e->goal_col = ed_column(e);
}

void ed_scroll(Editor *e, size_t rows, size_t cols) {
	/* Edits can leave top past the cursor or in the middle of a line. */
	e->top = line_start(e, e->top < e->cursor ? e->top : e->cursor);

	size_t below = 0;
	for (size_t i = e->top; i < e->cursor; i++)
		below += buf_at(&e->buf, i) == '\n';
	for (; below >= rows; below--)
		e->top = line_end(e, e->top) + 1;

	size_t col = ed_column(e);
	if (col < e->left)
		e->left = col;
	else if (col >= e->left + cols)
		e->left = col - cols + 1;
}
