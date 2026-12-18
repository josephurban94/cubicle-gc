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

typedef struct {
	char from[FILE_PATH_SIZE], to[FILE_PATH_SIZE]; /* what is being worked on now */
	uint8_t *block;
	uint64_t cluster; /* the smallest amount of space a file can take */
	uint64_t space;   /* needed on the drive */
	long file_bits;   /* the largest file size it can hold, if above 0 */
	uint64_t done, total;
	int passes;       /* how many times every byte is read or written */
	uint64_t reported; /* done when progress was last shown */
	int percent;
	bool checking;
	Sha256 contents;  /* of everything, when moving */
	size_t root_len;
	CopyProgress progress;
	void *context;
	const char *error;
} Job;

static bool stop(Job *j, const char *error) {
	j->error = error;
	return false;
}

static bool advance(Job *j, uint64_t bytes) {
	j->done += bytes;
	int percent = j->total ? j->done * 100 / (j->total * j->passes) : 0;
	if (percent > 100) /* the original grew */
		percent = 100;
	/* Showing progress takes time, which matters if there are many small files. */
	if (percent == j->percent && j->done - j->reported < BLOCK_SIZE)
		return true;
	j->percent = percent;
	j->reported = j->done;
	return j->progress(j->context, j->checking, percent) || stop(j, j->passes == 4 ? "Stopped. Unfinished copy removed" : "Stopped");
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
		return stop(j, file < 0 && errno == EFBIG ? "This drive cannot read files over 4 GB" : "Could not read the original");
	/* Otherwise FAT would only be found too small after a long copy. */
	if (j->file_bits > 0 && j->file_bits < 64 && (uint64_t)st.st_size >> (j->file_bits - 1))
		return stop(j, "This drive cannot hold files over 4 GB");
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

static bool hash_contents(Job *j, const char *path, Sha256 *sha) {
	int file = open(path, O_RDONLY);
	if (file < 0)
		return stop(j, "Could not read it to check it");
	ssize_t len;
	bool ok = true;
	while (ok && (len = read_block(file, j->block)) > 0) {
		sha256_add(sha, j->block, len);
		ok = advance(j, len);
	}
	close(file);
	return ok && (len == 0 || stop(j, "Could not read it to check it"));
}

static bool hash_file(Job *j, const char *path, uint8_t hash[32]) {
	Sha256 sha;
	sha256_init(&sha);
	if (!hash_contents(j, path, &sha))
		return false;
	sha256_finish(&sha, hash);
	return true;
}

/* Adds an item's name, kind and contents to the hash of everything. */
static bool hash_item(Job *j, bool is_dir) {
	const char *name = j->from + j->root_len;
	sha256_add(&j->contents, (const uint8_t *)name, strlen(name) + 1);
	sha256_add(&j->contents, (const uint8_t *)(is_dir ? "d" : "f"), 1);
	return is_dir || hash_contents(j, j->from, &j->contents);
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
		if (name_is_unusable(inside.items[i].name)) {
			ok = stop(j, INSIDE_UNUSABLE);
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

static const char *run_copy(Job *j, const char *to, bool is_dir, bool replace) {
	j->passes = 4; /* read, written, and read back on both sides */
	if (!advance(j, 0))
		return j->error;

	/* FlippyDrive does not tell how much space it has, so it can only be found
	   to be full while writing. */
	char folder[FILE_PATH_SIZE];
	snprintf(folder, sizeof folder, "%s", to);
	char *slash = strrchr(folder, '/');
	if (slash)
		slash[1] = '\0';
	struct statvfs drive;
	bool space_known = statvfs(folder, &drive) == 0 && drive.f_frsize > 0;
	j->cluster = space_known ? drive.f_frsize : 1;
	/* FAT holds files under 4 GB. FlippyDrive does not tell its limit: -1. */
	j->file_bits = pathconf(folder, _PC_FILESIZEBITS);
	if (!walk(j, is_dir, measure))
		return j->error;
	if (space_known && j->space / drive.f_frsize > drive.f_bavail)
		return "There is not enough space on the drive";

	char temporary[FILE_PATH_SIZE];
	strcpy(temporary, j->to);
	bool ok = walk(j, is_dir, copy);
	if (ok) {
		/* Forget what was read and written, so that checking uses the drive. */
		refresh_drives(j->from, j->to);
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
	/* After a read error the copy may still be there. */
	if (stat(temporary, &st) != 0)
		return errno == ENOENT ? j->error : "Failed. A copy ending in ~ may remain";
	if (item_delete(temporary, is_dir) != NULL)
		return "Failed. An incomplete copy ending in ~ remains";
	return j->error;
}

static bool hash_everything(Job *j, const char *path, bool is_dir, uint8_t hash[32]) {
	strcpy(j->from, path);
	j->root_len = strlen(path);
	sha256_init(&j->contents);
	if (!walk(j, is_dir, hash_item))
		return false;
	sha256_finish(&j->contents, hash);
	return true;
}

static const char *run_move(Job *j, const char *from, const char *to, bool is_dir, bool replace, bool *moved) {
	char old[FILE_PATH_SIZE];
	strcpy(old, j->to); /* where a file being replaced waits */
	j->passes = 2;
	j->checking = true;
	j->cluster = 1;
	uint8_t before[32], after[32];
	if (!advance(j, 0) || !walk(j, is_dir, measure) || !hash_everything(j, from, is_dir, before))
		return j->error;

	if (replace && rename(to, old) != 0)
		return "Could not replace the file";
	if (rename(from, to) != 0) {
		const char *error = errno == ENOSYS ? "This drive cannot do that" : "Could not move it";
		if (replace && rename(old, to) != 0)
			return "Could not move it. The old file has ~ added";
		return error;
	}
	*moved = true;

	/* Forget what was read, so that checking uses the drive. */
	storage_refresh(to);
	if (!hash_everything(j, to, is_dir, after))
		return "Moved, but it could not be checked";
	if (memcmp(before, after, sizeof after) != 0)
		return "Moved, but its contents have changed";
	return replace && remove(old) != 0 ? "Moved. The old file has ~ added" : NULL;
}

/* A path names a drive by starting with its root, so two paths that start with
   the same roots are refreshed the same way. An empty path means every drive. */
void refresh_drives(const char *a, const char *b) {
	storage_refresh(a);
	bool same = a[0] && b[0];
	for (int i = 0; i < storage_place_count && same; i++) {
		const char *root = storage_places[i].path;
		size_t len = strlen(root);
		same = (strncmp(a, root, len) == 0) == (strncmp(b, root, len) == 0);
	}
	if (!same)
		storage_refresh(b);
}

bool path_is_inside(const char *path, const char *folder) {
	size_t len = strlen(folder);
	return strncasecmp(path, folder, len) == 0 && path[len] == '/';
}

/* What copying and moving have in common. Moves if moved is not NULL. */
static const char *start(const char *from, const char *to, bool is_dir, bool replace, CopyProgress progress, void *context, bool *moved) {
	/* Removing the old file would free the clusters of the one being pasted. */
	const char *twins = replace ? file_twins(from, to) : NULL;
	if (twins)
		return twins;
	Job *j = calloc(1, sizeof *j);
	if (!j)
		return "Not enough memory";
	j->progress = progress;
	j->context = context;
	j->percent = -1;
	/* Aligned so that drives can fill it directly. */
	j->block = aligned_alloc(32, BLOCK_SIZE);
	const char *error;
	if (!j->block) {
		error = "Not enough memory";
	} else if (strlen(from) >= sizeof j->from) {
		error = "The path is too long";
	} else if ((error = temporary_name(to, j->to)) == NULL) {
		strcpy(j->from, from);
		error = moved ? run_move(j, from, to, is_dir, replace, moved) : run_copy(j, to, is_dir, replace);
	}
	free(j->block);
	free(j);
	return error;
}

const char *copy_item(const char *from, const char *to, bool is_dir, bool replace, CopyProgress progress, void *context) {
	if (is_dir && path_is_inside(to, from))
		return "A folder cannot be copied into itself";
	return start(from, to, is_dir, replace, progress, context, NULL);
}

const char *move_item(const char *from, const char *to, bool is_dir, bool replace, CopyProgress progress, void *context, bool *moved) {
	*moved = false;
	if (is_dir && path_is_inside(to, from))
		return "A folder cannot be moved into itself";
	return start(from, to, is_dir, replace, progress, context, moved);
}
