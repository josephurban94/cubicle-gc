#include "buffer.h"

#include <stdlib.h>
#include <string.h>

bool buf_init(Buffer *b, size_t cap) {
	if (cap < 16)
		cap = 16;
	b->data = malloc(cap);
	b->cap = b->data ? cap : 0;
	b->gap_start = 0;
	b->gap_end = b->cap;
	return b->data != NULL;
}

void buf_free(Buffer *b) {
	free(b->data);
	memset(b, 0, sizeof *b);
}

size_t buf_len(const Buffer *b) {
	return b->cap - (b->gap_end - b->gap_start);
}

char buf_at(const Buffer *b, size_t pos) {
	return pos < b->gap_start ? b->data[pos]
	                          : b->data[pos + (b->gap_end - b->gap_start)];
}

static void move_gap(Buffer *b, size_t pos) {
	if (pos < b->gap_start) {
		size_t n = b->gap_start - pos;
		memmove(b->data + b->gap_end - n, b->data + pos, n);
		b->gap_start -= n;
		b->gap_end -= n;
	} else if (pos > b->gap_start) {
		size_t n = pos - b->gap_start;
		memmove(b->data + b->gap_start, b->data + b->gap_end, n);
		b->gap_start += n;
		b->gap_end += n;
	}
}

static bool reserve(Buffer *b, size_t n) {
	if (b->gap_end - b->gap_start >= n)
		return true;

	size_t len = buf_len(b);
	size_t tail = b->cap - b->gap_end;
	size_t cap = b->cap * 2;
	if (cap < len + n)
		cap = len + n;

	char *data = realloc(b->data, cap);
	if (!data && cap > len + n) {
		/* Doubling may not fit in the console's memory; try the minimum. */
		cap = len + n;
		data = realloc(b->data, cap);
	}
	if (!data)
		return false;

	memmove(data + cap - tail, data + b->gap_end, tail);
	b->data = data;
	b->gap_end = cap - tail;
	b->cap = cap;
	return true;
}

bool buf_insert(Buffer *b, size_t pos, const char *text, size_t n) {
	if (!reserve(b, n))
		return false;
	move_gap(b, pos);
	memcpy(b->data + b->gap_start, text, n);
	b->gap_start += n;
	return true;
}

void buf_delete(Buffer *b, size_t pos, size_t n) {
	size_t len = buf_len(b);
	if (pos >= len)
		return;
	if (n > len - pos)
		n = len - pos;
	move_gap(b, pos);
	b->gap_end += n;
}
