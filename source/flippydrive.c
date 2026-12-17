#include "flippydrive.h"

#include <errno.h>
#include <fcntl.h>
#include <malloc.h>
#include <ogc/machine/processor.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/iosupport.h>
#include <time.h>

#include "flippy.h"

/* A multiple of the flash memory's 4 KB sectors. */
#define BLOCK_SIZE 8192

typedef struct {
	flippyfileinfo *info; /* info->file.size is kept up to date when writing */
	char path[FLIPPY_MAX_PATH];
	bool flash;
	bool open;
	bool changed;
	off_t pos;
} File;

static int fail(struct _reent *r, flippyresult result) {
	switch (result) {
	case FLIPPY_RESULT_NO_FILE:
	case FLIPPY_RESULT_NO_PATH: r->_errno = ENOENT; break;
	case FLIPPY_RESULT_EXIST: r->_errno = EEXIST; break;
	case FLIPPY_RESULT_NOT_ENABLED: r->_errno = ENOSYS; break;
	case FLIPPY_RESULT_TOO_MANY_OPEN_FILES: r->_errno = EMFILE; break;
	default: r->_errno = EIO;
	}
	return -1;
}

static bool is_flash(const struct _reent *r) {
	return r->deviceData != NULL;
}

/* Removes the drive name and any slash at the end. */
static bool drive_path(char out[FLIPPY_MAX_PATH], const char *path) {
	const char *colon = strchr(path, ':');
	if (colon)
		path = colon + 1;
	size_t len = strlen(path);
	while (len > 1 && path[len - 1] == '/')
		len--;
	if (len >= FLIPPY_MAX_PATH)
		return false;
	memcpy(out, path, len);
	out[len] = '\0';
	return true;
}

/* Opening for writing creates the file if needed but never shortens it. */
static flippyresult open_file(flippyfileinfo *info, bool flash, const char *path, bool write) {
	u32 flags = FLIPPY_FLAG_DEFAULT | (write ? FLIPPY_FLAG_WRITE : 0);
	return flash ? flippy_flash_open(info, path, flags) : flippy_open(info, path, flags);
}

static flippyresult open_dir(flippydirinfo *info, bool flash, const char *path) {
	return flash ? flippy_flash_opendir(info, path) : flippy_opendir(info, path);
}

static flippyresult delete_file(bool flash, const char *path) {
	return flash ? flippy_flash_unlink(path) : flippy_unlink(path);
}

/* Returns FLIPPY_RESULT_NO_FILE at the end of the folder. */
static flippyresult next_entry(flippydirinfo *info, flippyfilestat *entry) {
	flippyfilestat *found;
	flippyresult result = flippy_readdir(info, entry, &found);
	return result == FLIPPY_RESULT_OK && !found ? FLIPPY_RESULT_NO_FILE : result;
}

static void describe(const flippyfilestat *entry, struct stat *st) {
	struct tm time = {
		.tm_year = (entry->date >> 9 & 127) + 80,
		.tm_mon = (entry->date >> 5 & 15) - 1,
		.tm_mday = entry->date & 31,
		.tm_hour = entry->time >> 11 & 31,
		.tm_min = entry->time >> 5 & 63,
		.tm_sec = (entry->time & 31) * 2,
	};
	memset(st, 0, sizeof *st);
	st->st_mode = entry->type == FLIPPY_TYPE_DIR ? S_IFDIR | 0777 : S_IFREG | 0666;
	st->st_size = entry->size;
	st->st_mtime = mktime(&time);
}

static int file_open(struct _reent *r, void *data, const char *path, int flags, int mode) {
	(void)mode;
	File *f = data;
	bool write = (flags & O_ACCMODE) != O_RDONLY;
	memset(f, 0, sizeof *f);
	f->flash = is_flash(r);
	if (!drive_path(f->path, path))
		return fail(r, FLIPPY_RESULT_INVALID_NAME);
	f->info = memalign(32, sizeof *f->info);
	if (!f->info)
		return fail(r, FLIPPY_RESULT_NOT_ENOUGH_CORE);

	flippyresult result = open_file(f->info, f->flash, f->path, write);
	if (result == FLIPPY_RESULT_OK && write && flags & O_TRUNC && f->info->file.size > 0) {
		flippy_close(f->info);
		result = delete_file(f->flash, f->path);
		if (result == FLIPPY_RESULT_OK)
			result = open_file(f->info, f->flash, f->path, write);
	}
	if (result != FLIPPY_RESULT_OK) {
		free(f->info);
		return fail(r, result);
	}
	/* The drive takes 32-bit positions, so reading past 4 GB would return
	   data from the start of the file. */
	if (f->info->file.size > UINT32_MAX) {
		flippy_close(f->info);
		free(f->info);
		r->_errno = EFBIG;
		return -1;
	}
	f->open = true;
	return 0;
}

/* The drive does not report failed writes, not even when it is full. Closing
   the file and checking its size shows whether everything arrived. The file
   stays closed, so nothing more can be written to it. */
static int file_sync(struct _reent *r, void *data) {
	File *f = data;
	if (!f->changed)
		return 0;
	f->changed = false;
	u64 size = f->info->file.size;
	flippyresult result = flippy_close(f->info);
	f->open = false;
	if (result == FLIPPY_RESULT_OK)
		result = open_file(f->info, f->flash, f->path, false);
	if (result == FLIPPY_RESULT_OK) {
		if (f->info->file.size != size)
			result = FLIPPY_RESULT_DISK_ERR;
		flippy_close(f->info);
	}
	return result == FLIPPY_RESULT_OK ? 0 : fail(r, result);
}

static int file_close(struct _reent *r, void *data) {
	File *f = data;
	int result = file_sync(r, f);
	if (f->open && flippy_close(f->info) != FLIPPY_RESULT_OK)
		result = fail(r, FLIPPY_RESULT_DISK_ERR);
	free(f->info);
	return result;
}

static ssize_t file_write(struct _reent *r, void *data, const char *text, size_t len) {
	File *f = data;
	if (!len)
		return 0;
	if (!f->open)
		return fail(r, FLIPPY_RESULT_DISK_ERR);
	if ((u64)f->pos + len > UINT32_MAX) {
		r->_errno = EFBIG;
		return -1;
	}
	f->changed = true;
	if (flippy_pwrite(f->info, text, len, f->pos) != FLIPPY_RESULT_OK)
		return fail(r, FLIPPY_RESULT_DISK_ERR);
	f->pos += len;
	if ((u64)f->pos > f->info->file.size)
		f->info->file.size = f->pos;
	return len;
}

static ssize_t file_read(struct _reent *r, void *data, char *text, size_t len) {
	File *f = data;
	off_t left = (off_t)f->info->file.size - f->pos;
	if (left <= 0)
		return 0;
	if ((off_t)len > left)
		len = left;
	if (!f->open || flippy_pread(f->info, text, len, f->pos) != FLIPPY_RESULT_OK)
		return fail(r, FLIPPY_RESULT_DISK_ERR);
	f->pos += len;
	return len;
}

static off_t file_seek(struct _reent *r, void *data, off_t offset, int from) {
	File *f = data;
	if (from == SEEK_CUR)
		offset += f->pos;
	else if (from == SEEK_END)
		offset += f->info->file.size;
	if (offset < 0) {
		r->_errno = EINVAL;
		return -1;
	}
	return f->pos = offset;
}

static int file_fstat(struct _reent *r, void *data, struct stat *st) {
	(void)r;
	File *f = data;
	memset(st, 0, sizeof *st);
	st->st_mode = S_IFREG | 0666;
	st->st_size = f->info->file.size;
	st->st_blksize = BLOCK_SIZE; /* how much is read or written at once */
	return 0;
}

/* The drive decides whether something exists, because it treats some different
   names as the same one. Only the folder it is in knows its date. */
static int file_stat(struct _reent *r, const char *path, struct stat *st) {
	STACK_ALIGN(flippyfileinfo, info, 1, 32);
	STACK_ALIGN(flippydirinfo, dir, 1, 32);
	flippyfilestat entry = { 0 };
	char folder[FLIPPY_MAX_PATH];
	if (!drive_path(folder, path))
		return fail(r, FLIPPY_RESULT_INVALID_NAME);

	flippyresult result = open_file(info, is_flash(r), folder, false);
	if (result == FLIPPY_RESULT_OK) {
		entry.size = info->file.size;
		flippy_close(info);
	} else if (open_dir(dir, is_flash(r), folder) == FLIPPY_RESULT_OK) {
		flippy_closedir(dir);
		entry.type = FLIPPY_TYPE_DIR;
	} else {
		return fail(r, result);
	}
	describe(&entry, st);

	char *slash = strrchr(folder, '/');
	if (!slash)
		return 0;
	char name[FLIPPY_MAX_PATH];
	strcpy(name, slash + 1);
	slash[slash == folder] = '\0';
	if (open_dir(dir, is_flash(r), folder) == FLIPPY_RESULT_OK) {
		while (next_entry(dir, &entry) == FLIPPY_RESULT_OK) {
			if (strcasecmp(entry.name, name) == 0) {
				describe(&entry, st);
				break;
			}
		}
		flippy_closedir(dir);
	}
	return 0;
}

/* Also removes an empty folder. The drive refuses if anything is in it. */
static int file_unlink(struct _reent *r, const char *path) {
	char name[FLIPPY_MAX_PATH];
	if (!drive_path(name, path))
		return fail(r, FLIPPY_RESULT_INVALID_NAME);
	flippyresult result = delete_file(is_flash(r), name);
	return result == FLIPPY_RESULT_OK ? 0 : fail(r, result);
}

/* True if the file contains exactly this. */
static bool flash_file_is(const char *path, const u8 *data, u32 size) {
	static u8 block[BLOCK_SIZE] ATTRIBUTE_ALIGN(32);
	STACK_ALIGN(flippyfileinfo, info, 1, 32);
	if (open_file(info, true, path, false) != FLIPPY_RESULT_OK)
		return false;
	bool same = info->file.size == size;
	for (u32 at = 0; same && at < size; at += BLOCK_SIZE) {
		u32 len = size - at < BLOCK_SIZE ? size - at : BLOCK_SIZE;
		same = flippy_pread(info, block, len, at) == FLIPPY_RESULT_OK && memcmp(block, data + at, len) == 0;
	}
	flippy_close(info);
	return same;
}

/* The internal flash cannot rename, so copy the file and check the copy before
   deleting the original. Only one file at a time can be open there. This does
   not work for folders, or if only capital letters change. */
static flippyresult flash_rename(const char *from, const char *to) {
	STACK_ALIGN(flippyfileinfo, info, 1, 32);
	STACK_ALIGN(flippydirinfo, dir, 1, 32);
	if (strcasecmp(from, to) == 0)
		return FLIPPY_RESULT_NOT_ENABLED;
	if (open_dir(dir, true, from) == FLIPPY_RESULT_OK) {
		flippy_closedir(dir);
		return FLIPPY_RESULT_NOT_ENABLED;
	}
	flippyresult result = open_file(info, true, to, false);
	if (result == FLIPPY_RESULT_OK) {
		flippy_close(info);
		return FLIPPY_RESULT_EXIST;
	}
	if (result != FLIPPY_RESULT_NO_FILE)
		return result;

	result = open_file(info, true, from, false);
	if (result != FLIPPY_RESULT_OK)
		return result;
	u32 size = info->file.size;
	u8 *data = memalign(32, size + 32);
	result = data ? flippy_pread(info, data, size, 0) : FLIPPY_RESULT_NOT_ENOUGH_CORE;
	flippy_close(info);

	if (result == FLIPPY_RESULT_OK)
		result = open_file(info, true, to, true);
	if (result == FLIPPY_RESULT_OK) {
		flippy_pwrite(info, data, size, 0);
		flippy_close(info);
		if (flash_file_is(to, data, size)) {
			result = flippy_flash_unlink(from);
		} else {
			flippy_flash_unlink(to);
			result = FLIPPY_RESULT_DISK_ERR;
		}
	}
	free(data);
	return result;
}

static int file_rename(struct _reent *r, const char *old_path, const char *new_path) {
	char from[FLIPPY_MAX_PATH], to[FLIPPY_MAX_PATH];
	if (!drive_path(from, old_path) || !drive_path(to, new_path))
		return fail(r, FLIPPY_RESULT_INVALID_NAME);
	flippyresult result = is_flash(r) ? flash_rename(from, to) : flippy_rename(from, to);
	return result == FLIPPY_RESULT_OK ? 0 : fail(r, result);
}

/* The internal flash cannot do this. */
static int make_dir(struct _reent *r, const char *path, int mode) {
	(void)mode;
	char name[FLIPPY_MAX_PATH];
	if (!drive_path(name, path))
		return fail(r, FLIPPY_RESULT_INVALID_NAME);
	flippyresult result = is_flash(r) ? FLIPPY_RESULT_NOT_ENABLED : flippy_mkdir(name);
	return result == FLIPPY_RESULT_OK ? 0 : fail(r, result);
}

static DIR_ITER *dir_open(struct _reent *r, DIR_ITER *dir, const char *path) {
	flippydirinfo **info = dir->dirStruct;
	char name[FLIPPY_MAX_PATH];
	flippyresult result = FLIPPY_RESULT_INVALID_NAME;
	*info = memalign(32, sizeof **info);
	if (*info && drive_path(name, path))
		result = open_dir(*info, is_flash(r), name);
	if (result == FLIPPY_RESULT_OK)
		return dir;
	free(*info);
	fail(r, result);
	return NULL;
}

static int dir_next(struct _reent *r, DIR_ITER *dir, char *name, struct stat *st) {
	flippydirinfo **info = dir->dirStruct;
	flippyfilestat entry;
	flippyresult result = next_entry(*info, &entry);
	if (result != FLIPPY_RESULT_OK)
		return fail(r, result);
	strcpy(name, entry.name);
	if (st)
		describe(&entry, st);
	return 0;
}

static int dir_close(struct _reent *r, DIR_ITER *dir) {
	(void)r;
	flippydirinfo **info = dir->dirStruct;
	flippy_closedir(*info);
	free(*info);
	return 0;
}

#define DRIVE(drive_name, flash) { \
	.name = drive_name, \
	.structSize = sizeof(File), \
	.open_r = file_open, \
	.close_r = file_close, \
	.write_r = file_write, \
	.read_r = file_read, \
	.seek_r = file_seek, \
	.fstat_r = file_fstat, \
	.stat_r = file_stat, \
	.lstat_r = file_stat, \
	.unlink_r = file_unlink, \
	.rmdir_r = file_unlink, \
	.rename_r = file_rename, \
	.mkdir_r = make_dir, \
	.fsync_r = file_sync, \
	.dirStateSize = sizeof(flippydirinfo *), \
	.diropen_r = dir_open, \
	.dirnext_r = dir_next, \
	.dirclose_r = dir_close, \
	.deviceData = flash, \
}

static const devoptab_t sd_card = DRIVE("fldrv", NULL);
static const devoptab_t internal_flash = DRIVE("fdffs", (void *)"flash");

const char *flippydrive_connect(void) {
	static char version[16];
	if (!version[0] && flippy_init() == FLIPPY_RESULT_OK) {
		const flippyversion *v = flippy_getversion();
		snprintf(version, sizeof version, "%u.%u.%u", v->major, v->minor, v->build);
		AddDevice(&sd_card);
		AddDevice(&internal_flash);
	}
	return version[0] ? version : NULL;
}
