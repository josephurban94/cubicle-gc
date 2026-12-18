#include "file.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "list.h"
#include "storage.h"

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
	/* The limit is for the text. With Windows line ends the file may be up to
	   twice as large. */
	if (st.st_size > 2 * FILE_MAX_SIZE)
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
	/* Text never contains this byte, and almost everything else does. */
	if (memchr(b->data, '\0', st.st_size)) {
		buf_free(b);
		return "This is not a plain text file";
	}
	b->gap_start = st.st_size;
	*crlf = convert_crlf(b);
	if (b->gap_start > FILE_MAX_SIZE) {
		buf_free(b);
		return "File is too large (4 MB limit)";
	}
	return NULL;
}

/* Only one thread uses files. Locking them for every character is very slow. */
static bool write_text(FILE *f, const Buffer *b, bool crlf) {
	size_t len = buf_len(b);
	for (size_t i = 0; i < len; i++) {
		char c = buf_at(b, i);
		if (crlf && c == '\n' && putc_unlocked('\r', f) == EOF)
			return false;
		if (putc_unlocked(c, f) == EOF)
			return false;
	}
	return true;
}

/* True if the file contains exactly what write_text() should have written. */
static bool text_matches(const char *path, const Buffer *b, bool crlf) {
	FILE *f = fopen(path, "rb");
	if (!f)
		return false;
	bool same = true;
	size_t len = buf_len(b);
	for (size_t i = 0; same && i < len; i++) {
		unsigned char c = buf_at(b, i);
		same = (!crlf || c != '\n' || getc_unlocked(f) == '\r') && getc_unlocked(f) == c;
	}
	same = same && getc_unlocked(f) == EOF && !ferror(f);
	fclose(f);
	return same;
}

static const char twins[] = "Same file under two names. Repair the card first";

const char *file_twins(const char *a, const char *b) {
	/* FAT gives a file's first cluster as its number. Empty files have none, and
	   FlippyDrive gives 0 for everything, so those cannot be told apart. */
	struct stat sa, sb;
	return stat(a, &sa) == 0 && stat(b, &sb) == 0 && sa.st_ino != 0 && sa.st_ino == sb.st_ino &&
	       sa.st_dev == sb.st_dev ? twins : NULL;
}

const char *temporary_name(const char *path, char name[FILE_PATH_SIZE]) {
	/* A name can have 255 characters, so a longer one is cut to make room,
	   but not in the middle of a UTF-8 character. */
	const char *slash = strrchr(path, '/');
	int keep = strlen(path);
	if (slash && strlen(slash + 1) > 250) {
		keep = slash + 1 - path + 250;
		while ((path[keep] & 0xC0) == 0x80)
			keep--;
	}
	for (int i = 1; i < 100; i++) {
		struct stat st;
		if (snprintf(name, FILE_PATH_SIZE, i == 1 ? "%.*s~" : "%.*s~%d", keep, path, i) >= FILE_PATH_SIZE)
			return "The path is too long";
		if (stat(name, &st) == 0) {
			/* Left by a power cut while renaming. Replacing path would free both. */
			if (file_twins(path, name))
				return twins;
			continue;
		}
		/* After a read error the name may belong to a file that must be kept. */
		return errno == ENOENT ? NULL : "The drive could not check the name with ~ added";
	}
	return "Too many files ending in ~";
}

const char *file_save(const char *path, const Buffer *b, bool crlf) {
	char temporary[FILE_PATH_SIZE];
	const char *taken = temporary_name(path, temporary);
	if (taken)
		return taken;

	FILE *f = fopen(temporary, "wb");
	if (!f)
		return "Could not create the file";
	bool ok = write_text(f, b, crlf);
	ok = fflush(f) == 0 && ok;
	ok = fsync(fileno(f)) == 0 && ok;
	ok = fclose(f) == 0 && ok;
	const char *error = ok ? NULL : "Could not write: is the card full?";
	if (ok) {
		/* Forget what was written, so that checking uses the drive. */
		storage_refresh(path);
		if (!text_matches(temporary, b, crlf))
			error = "Could not save: the file did not match when read back";
	}
	if (error)
		return remove(temporary) == 0 ? error : "Not saved. A bad copy ending in ~ may remain";

	/* FAT cannot rename over an existing file. If the old one cannot be removed,
	   for example because it is read-only, more saves would only add ~ files. */
	struct stat st;
	if (remove(path) != 0 && stat(path, &st) == 0)
		return remove(temporary) == 0 ? "Could not replace the file. Use Save as"
		                              : "Could not replace the file. Saved with ~ added";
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
	if (mkdir(path, 0777) != 0)
		return explain("Could not create the folder");
	/* exFAT follows only 10 folders deep, and deeper ones cannot be opened. */
	struct stat st;
	if (stat(path, &st) != 0) {
		rmdir(path);
		return "This folder is too deep for this drive";
	}
	return NULL;
}

const char *item_rename(const char *from, const char *to) {
	return rename(from, to) == 0 ? NULL : explain("Could not rename it");
}

/* The path is extended while looking inside folders, then restored. */
static bool delete_tree(char path[FILE_PATH_SIZE], bool is_dir) {
	if (!is_dir)
		return remove(path) == 0;

	size_t len = strlen(path), space = FILE_PATH_SIZE - len;
	if (space < 2)
		return false;
	strcpy(path + len, "/");
	/* List everything first, as the folder must not change while it is read. */
	List inside = { 0 };
	bool complete, ok = list_add_folder(&inside, path, &complete) && complete;
	for (int i = 0; ok && i < inside.count; i++)
		ok = snprintf(path + len, space, "/%s", inside.items[i].name) < (int)space &&
		     delete_tree(path, inside.items[i].is_dir);
	list_clear(&inside);
	path[len] = '\0';
	return ok && rmdir(path) == 0;
}

/* True if the file shares its clusters with the same name with or without ~. */
static bool has_twin(const char *path) {
	char name[FILE_PATH_SIZE];
	if (temporary_name(path, name) == twins)
		return true;
	/* A name ending in ~ or ~ and a number is checked against the name without. */
	const char *tilde = strrchr(path, '~');
	if (!tilde || tilde == path || tilde[-1] == '/')
		return false;
	const char *end = tilde + 1;
	while (*end >= '0' && *end <= '9')
		end++;
	snprintf(name, FILE_PATH_SIZE, "%.*s", (int)(tilde - path), path);
	return !*end && file_twins(path, name);
}

const char *item_delete(const char *path, bool is_dir) {
	char buffer[FILE_PATH_SIZE];
	if (snprintf(buffer, sizeof buffer, "%s", path) >= (int)sizeof buffer)
		return "The path is too long";
	/* Deleting either name would free the clusters of the other. */
	if (!is_dir && has_twin(path))
		return twins;
	if (delete_tree(buffer, is_dir))
		return NULL;
	return is_dir ? "Could not delete everything in the folder" : "Could not delete the file";
}
