/* Cursor, editing and scrolling on top of the text buffer. */
#ifndef CUBICLE_EDITOR_H
#define CUBICLE_EDITOR_H

#include "buffer.h"

#define TAB_WIDTH 4

typedef struct {
	Buffer buf;
	size_t cursor;   /* offset of the character under the cursor */
	size_t line;     /* line of the cursor; counting it on every draw is slow */
	size_t goal_col; /* column that up/down try to return to */
	size_t top;      /* offset of the first visible line */
	size_t left;     /* first visible column */
	bool modified;
} Editor;
/* Code that sets cursor or changes buf directly must keep line right. */

bool ed_init(Editor *e);
void ed_free(Editor *e);

/* Returns false if memory runs out. */
bool ed_insert(Editor *e, char c);
void ed_backspace(Editor *e);
void ed_delete(Editor *e);

void ed_left(Editor *e);
void ed_right(Editor *e);
void ed_up(Editor *e);
void ed_down(Editor *e);
void ed_home(Editor *e);
void ed_end(Editor *e);

/* Scrolls so the cursor is inside a view of rows x cols characters. */
void ed_scroll(Editor *e, size_t rows, size_t cols);

/* Line and column of the cursor, counting from 0. Tabs are expanded. */
size_t ed_line(const Editor *e);
size_t ed_column(const Editor *e);

/* Column reached after drawing c at column col. */
size_t ed_advance(size_t col, char c);

#endif
