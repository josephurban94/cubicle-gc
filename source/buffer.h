/* Gap buffer holding the document text. */
#ifndef CUBICLE_BUFFER_H
#define CUBICLE_BUFFER_H

#include <stdbool.h>
#include <stddef.h>

typedef struct {
	char *data;
	size_t cap;
	size_t gap_start;
	size_t gap_end;
} Buffer;

bool buf_init(Buffer *b, size_t cap);
void buf_free(Buffer *b);
size_t buf_len(const Buffer *b);
/* pos must be less than buf_len(). */
char buf_at(const Buffer *b, size_t pos);
/* Returns false, leaving the text unchanged, if memory runs out. */
bool buf_insert(Buffer *b, size_t pos, const char *text, size_t n);
/* Deletes up to n characters starting at pos. */
void buf_delete(Buffer *b, size_t pos, size_t n);

#endif
