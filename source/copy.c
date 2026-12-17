#include "copy.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include "file.h"
#include "list.h"
#include "sha256.h"
#include "storage.h"

#define BLOCK_SIZE (1024 * 1024)
#define PATH_MAX_LEN 1024

typedef struct {
	char from[PATH_MAX_LEN], to[PATH_MAX_LEN]; /* what is being worked on now */
	uint8_t *block;
	uint64_t cluster; /* the smallest amount of space a file can take */
	uint64_t space;   /* needed on the drive */
	uint64_t done, total;
	uint64_t reported; /* done when progress was last shown */
	int percent;
	bool checking;
	CopyProgress progress;
	void *context;
	const char *error;
} Job;

static bool stop(Job *j, const char *error) {
	j->error = error;
	return false;
}

/* Every byte counts four times: read, written, and read back on both sides. */
static bool advance(Job *j, uint64_t bytes) {
	j->done += bytes;
	int percent = j->total ? j->done * 100 / (j->total * 4) : 0;
	if (percent > 100) /* the original grew */
		percent = 100;
	/* Showing progress takes time, which matters if there are many small files. */
	if (percent == j->percent && j->done - j->reported < BLOCK_SIZE)
		return true;
	j->percent = percent;
	j->reported = j->done;
	return j->progress(j->context, j->checking, percent) || stop(j, "Stopped. Unfinished copy removed");
}

/* Reads until the block is full or the file ends. Returns -1 on failure. */
static ssize_t read_block(int file, uint8_t *block) {
	size_t len = 0;
	while (len < BLOCK_SIZE) {
		ssize_t n = read(file, block + len, BLOCK_SIZE - len);
		if (n < 0)
			return -1;
		if (n == 0)
			break;
		len += n;
	}
	return len;
}

static bool write_block(int file, const uint8_t *block, size_t len) {
	while (len) {
		ssize_t n = write(file, block, len);
		if (n <= 0)
			return false;
		block += n;
		len -= n;
	}
	return true;
}

static bool measure(Job *j, bool is_dir) {
	if (is_dir) {
		j->space += j->cluster;
		return true;
	}
	struct stat st;
	int file = open(j->from, O_RDONLY);
	bool ok = file >= 0 && fstat(file, &st) == 0;
	if (file >= 0)
		close(file);
	if (!ok)
		return stop(j, "Could not read the original");
	j->total += st.st_size;
	j->space += (st.st_size + j->cluster - 1) / j->cluster * j->cluster;
	return true;
}

static bool copy(Job *j, bool is_dir) {
	if (is_dir)
		return mkdir(j->to, 0777) == 0 ||
		       stop(j, errno == ENOSYS ? "This drive cannot create folders" : "Could not create a folder");

	struct stat st;
	int in = open(j->from, O_RDONLY);
	ssize_t len = in >= 0 && fstat(in, &st) == 0 ? read_block(in, j->block) : -1;
	/* FlippyDrive's internal flash can only have one file open. */
	if (in >= 0 && (len < 0 || st.st_size <= BLOCK_SIZE)) {
		close(in);
		in = -1;
	}
	if (len < 0)
		return stop(j, "Could not read the original");

	int out = open(j->to, O_WRONLY | O_CREAT | O_TRUNC, 0666);
	if (out < 0) {
		bool one_file = errno == EMFILE;
		if (in >= 0)
			close(in);
		return stop(j, one_file ? "Files over 1 MB cannot be copied within this drive" : "Could not create the copy");
	}
	bool ok = true;
	while (ok && len > 0) {
		ok = write_block(out, j->block, len) || stop(j, "Could not write: is the card full?");
		ok = ok && advance(j, 2 * (uint64_t)len);
		len = ok && in >= 0 ? read_block(in, j->block) : 0;
		if (len < 0)
			ok = stop(j, "Could not read the original");
	}
	if (in >= 0)
		close(in);
	bool flushed = fsync(out) == 0;
	flushed = close(out) == 0 && flushed;
	return ok && (flushed || stop(j, "Could not write: is the card full?"));
}

static bool hash_file(Job *j, const char *path, uint8_t hash[32]) {
	Sha256 sha;
	sha256_init(&sha);
	int file = open(path, O_RDONLY);
	if (file < 0)
		return stop(j, "Could not read it back to check the copy");
	ssize_t len;
	bool ok = true;
	while (ok && (len = read_block(file, j->block)) > 0) {
		sha256_add(&sha, j->block, len);
		ok = advance(j, len);
	}
	close(file);
	if (ok && len < 0)
		return stop(j, "Could not read it back to check the copy");
	sha256_finish(&sha, hash);
	return ok;
}

static bool check(Job *j, bool is_dir) {
	if (is_dir) {
		DIR *dir = opendir(j->to);
		if (dir)
			closedir(dir);
		return dir || stop(j, "The copy did not match the original");
	}
	uint8_t original[32], copied[32];
	return hash_file(j, j->from, original) && hash_file(j, j->to, copied) &&
	       (memcmp(original, copied, sizeof copied) == 0 || stop(j, "The copy did not match the original"));
}

/* Does something to an item and then to everything inside it. */
static bool walk(Job *j, bool is_dir, bool (*action)(Job *, bool is_dir)) {
	if (!action(j, is_dir))
		return false;
	if (!is_dir)
		return true;

	size_t from_len = strlen(j->from), to_len = strlen(j->to);
	if (from_len + 2 > sizeof j->from)
		return stop(j, "A path is too long");
	strcpy(j->from + from_len, "/");
	List inside = { 0 };
	bool complete;
	bool ok = (list_add_folder(&inside, j->from, &complete) && complete) || stop(j, "Could not read the original");
	for (int i = 0; ok && i < inside.count; i++) {
		size_t len = strlen(inside.items[i].name) + 2;
		if (from_len + len > sizeof j->from || to_len + len > sizeof j->to) {
			ok = stop(j, "A path is too long");
			break;
		}
		sprintf(j->from + from_len, "/%s", inside.items[i].name);
		sprintf(j->to + to_len, "/%s", inside.items[i].name);
		ok = walk(j, inside.items[i].is_dir, action);
	}
	list_clear(&inside);
	j->from[from_len] = j->to[to_len] = '\0';
	return ok;
}

/* A name ending in ~ may be someone's only copy, so never reuse one. */
static bool temporary_name(const char *to, char name[PATH_MAX_LEN]) {
	for (int i = 1; i < 100; i++) {
		struct stat st;
		if (snprintf(name, PATH_MAX_LEN, i == 1 ? "%s~" : "%s~%d", to, i) >= PATH_MAX_LEN)
			return false;
		if (stat(name, &st) != 0)
			return true;
	}
	return false;
}

static const char *run(Job *j, const char *to, bool is_dir, bool replace) {
	j->percent = -1;
	if (!advance(j, 0))
		return j->error;

	/* FlippyDrive does not tell how much space it has, so it can only be found
	   to be full while writing. */
	char folder[PATH_MAX_LEN];
	snprintf(folder, sizeof folder, "%s", to);
	char *slash = strrchr(folder, '/');
	if (slash)
		slash[1] = '\0';
	struct statvfs drive;
	bool space_known = statvfs(folder, &drive) == 0 && drive.f_frsize > 0;
	j->cluster = space_known ? drive.f_frsize : 1;
	if (!walk(j, is_dir, measure))
		return j->error;
	if (space_known && j->space / drive.f_frsize > drive.f_bavail)
		return "There is not enough space on the drive";

	char temporary[PATH_MAX_LEN];
	strcpy(temporary, j->to);
	bool ok = walk(j, is_dir, copy);
	if (ok) {
		/* Forget what was read and written, so that checking uses the drive. */
		storage_refresh(j->from);
		storage_refresh(j->to);
		j->checking = true;
		ok = walk(j, is_dir, check);
	}
	if (ok && replace) {
		if (remove(to) != 0)
			ok = stop(j, "Could not replace the file");
		else if (rename(temporary, to) != 0)
			return "Copied, but with ~ added to the name"; /* now the only one */
	} else if (ok && rename(temporary, to) != 0) {
		ok = stop(j, "Could not name the copy");
	}
	if (ok)
		return NULL;

	struct stat st;
	if (stat(temporary, &st) == 0 && item_delete(temporary, is_dir) != NULL)
		return "Failed. An incomplete copy ending in ~ remains";
	return j->error;
}

bool path_is_inside(const char *path, const char *folder) {
	size_t len = strlen(folder);
	return strncasecmp(path, folder, len) == 0 && path[len] == '/';
}

const char *copy_item(const char *from, const char *to, bool is_dir, bool replace, CopyProgress progress, void *context) {
	if (is_dir && path_is_inside(to, from))
		return "A folder cannot be copied into itself";

	Job *j = calloc(1, sizeof *j);
	if (!j)
		return "Not enough memory";
	j->progress = progress;
	j->context = context;
	/* Aligned so that drives can fill it directly. */
	j->block = aligned_alloc(32, BLOCK_SIZE);
	const char *error;
	if (!j->block) {
		error = "Not enough memory";
	} else if (strlen(from) >= sizeof j->from || !temporary_name(to, j->to)) {
		error = "The path is too long";
	} else {
		strcpy(j->from, from);
		error = run(j, to, is_dir, replace);
	}
	free(j->block);
	free(j);
	return error;
}
