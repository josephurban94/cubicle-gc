#include "file.h"

#include <errno.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>

/* Converts CRLF to LF if every line uses it; otherwise changes nothing. */
static bool convert_crlf(Buffer *b) {
	char *data = b->data;
	size_t len = b->gap_start;
	size_t newlines = 0;
	for (size_t i = 0; i < len; i++) {
		if (data[i] != '\n')
			continue;
		if (i == 0 || data[i - 1] != '\r')
			return false;
		newlines++;
	}
	if (!newlines)
		return false;

	size_t out = 0;
	for (size_t i = 0; i < len; i++)
		if (data[i] != '\r' || i + 1 == len || data[i + 1] != '\n')
			data[out++] = data[i];
	b->gap_start = out;
	return true;
}

const char *file_load(const char *path, Buffer *b, bool *crlf) {
	struct stat st;
	if (stat(path, &st) != 0)
		return "Could not open the file";
	if (st.st_size > FILE_MAX_SIZE)
		return "File is too large (4 MB limit)";
	if (!buf_init(b, st.st_size + 4096))
		return "Not enough memory";

	FILE *f = fopen(path, "rb");
	bool ok = f && fread(b->data, 1, st.st_size, f) == (size_t)st.st_size;
	if (f)
		fclose(f);
	if (!ok) {
		buf_free(b);
		return "Could not read the file";
	}
	b->gap_start = st.st_size;
	*crlf = convert_crlf(b);
	return NULL;
}

static bool write_text(FILE *f, const Buffer *b, bool crlf) {
	size_t len = buf_len(b);
	for (size_t i = 0; i < len; i++) {
		char c = buf_at(b, i);
		if (crlf && c == '\n' && putc('\r', f) == EOF)
			return false;
		if (putc(c, f) == EOF)
			return false;
	}
	return true;
}

const char *file_save(const char *path, const Buffer *b, bool crlf) {
	char temporary[1024];
	if (snprintf(temporary, sizeof temporary, "%s~", path) >= (int)sizeof temporary)
		return "File name is too long";

	FILE *f = fopen(temporary, "wb");
	if (!f)
		return "Could not create the file";
	bool ok = write_text(f, b, crlf);
	ok = fflush(f) == 0 && ok;
	ok = fsync(fileno(f)) == 0 && ok;
	ok = fclose(f) == 0 && ok;
	if (!ok) {
		remove(temporary);
		return "Could not write: is the card full?";
	}

	/* FAT cannot rename over an existing file. */
	remove(path);
	if (rename(temporary, path) != 0)
		return "Saved, but with ~ added to the name";
	return NULL;
}

static const char *explain(const char *error) {
	return errno == ENOSYS ? "This drive cannot do that" : error;
}

const char *file_create(const char *path) {
	FILE *f = fopen(path, "wb");
	return f && fclose(f) == 0 ? NULL : "Could not create the file";
}

const char *folder_create(const char *path) {
	return mkdir(path, 0777) == 0 ? NULL : explain("Could not create the folder");
}

const char *item_rename(const char *from, const char *to) {
	return rename(from, to) == 0 ? NULL : explain("Could not rename it");
}
