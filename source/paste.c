#include "paste.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "app_internal.h"
#include "copy.h"
#include "file.h"
#include "storage.h"

static void forget_originals(App *app) {
	for (int i = 0; i < app->original_count; i++) {
		free(app->originals[i].from);
		free(app->originals[i].to);
	}
	free(app->originals);
	app->originals = NULL;
	app->original_count = 0;
}

static ListItem *next_item(App *app) {
	return &app->paste_items.items[app->paste_items.count - 1];
}

static void next_item_done(App *app) {
	free(next_item(app)->name);
	app->paste_items.count--;
}

static bool paste_paths(App *app, char from[PATH_SIZE], char to[PATH_SIZE]) {
	const char *name = next_item(app)->name;
	return snprintf(from, PATH_SIZE, "%s%s", app->paste_from, name) < PATH_SIZE &&
	       snprintf(to, PATH_SIZE, "%s%s", app->paste_to, name) < PATH_SIZE;
}

static bool show_progress(void *context, bool checking, int percent) {
	App *app = context;
	const char *name = next_item(app)->name;
	snprintf(app->progress, sizeof app->progress, "%s %.24s %d%%   Hold B to stop", checking ? "Checking" : "Copying",
	         path_name(name[0] ? name : app->paste_from), percent);
	app->message = app->progress;
	return !app->redraw || !app->redraw(app);
}

static bool note_original(App *app, const char *from, const char *to, bool merged) {
	Original *originals = realloc(app->originals, (app->original_count + 1) * sizeof *originals);
	if (!originals)
		return false;
	app->originals = originals;
	Original *o = &originals[app->original_count];
	*o = (Original){ .from = strdup(from), .to = strdup(to), .merged = merged };
	if (!o->from || !o->to || stat(from, &o->stat) != 0) {
		free(o->from);
		free(o->to);
		return false;
	}
	app->original_count++;
	return true;
}

/* Finishes a move, once everything has been copied and checked. */
static const char *delete_originals(App *app) {
	const char *error = NULL;
	if (app->original_count) {
		app->message = "Deleting the originals. Do not turn off the console";
		if (app->redraw)
			app->redraw(app);
		storage_refresh(app->paste_from);
	}
	/* Backwards, so that merged folders come after what was in them. */
	for (int i = app->original_count - 1; i >= 0 && !error; i--) {
		const Original *o = &app->originals[i];
		struct stat st;
		bool found = stat(o->from, &st) == 0, own_file = file_is_same(app);
		if (o->merged) {
			/* Anything that was skipped is still in it, and then it stays. */
			if (found && S_ISDIR(st.st_mode) && rmdir(o->from) == 0)
				follow_move(app, o->from, o->to, own_file);
		} else if (!found || !same_item(&st, &o->stat)) {
			error = "Copied. The card has changed, so originals were kept";
		} else if (item_delete(o->from, S_ISDIR(st.st_mode)) != NULL) {
			error = "Copied, but some originals could not be deleted";
		} else {
			follow_move(app, o->from, o->to, own_file);
		}
	}
	return error;
}

static void finish_paste(App *app, const char *error) {
	const char *unfinished = NULL;
	list_clear(&app->paste_items);
	if (app->cut && !error)
		unfinished = delete_originals(app);
	forget_originals(app);
	struct stat st;
	/* What is left after a partial move may be pasted again. */
	if (app->cut && app->pasted && stat(app->clipboard, &st) == 0)
		app->clipboard_stat = st;
	else if (app->cut && app->pasted)
		app->clipboard[0] = '\0';

	browse(app, app->task);
	select_name(app, app->pasted ? path_name(app->paste_to) : app->target);
	app->message = app->progress;
	bool moved = app->cut && (app->same_drive || !error);
	if (error && app->pasted)
		snprintf(app->progress, sizeof app->progress, "%s %d, then: %s", moved ? "Moved" : "Copied", app->pasted, error);
	else if (error || unfinished)
		app->message = error ? error : unfinished;
	else if (!app->pasted)
		app->message = moved ? "Nothing was moved" : "Nothing was copied";
	else if (app->skipped)
		snprintf(app->progress, sizeof app->progress, "%s and checked. Skipped: %d", moved ? "Moved" : "Copied", app->skipped);
	else
		app->message = moved ? "Moved and checked" : "Copied and checked";
}

/* Copies or moves the next item, and takes it off the list. */
static const char *paste_next(App *app, const char *from, const char *to, bool replace) {
	bool is_dir = next_item(app)->is_dir, moved = false, own_file = file_is_same(app);
	const char *error;
	if (app->cut && app->same_drive) {
		error = move_item(from, to, is_dir, replace, show_progress, app, &moved);
		if (moved)
			follow_move(app, from, to, own_file);
	} else if (app->cut && !note_original(app, from, to, false)) {
		error = "Could not read the original";
	} else {
		error = copy_item(from, to, is_dir, replace, show_progress, app);
	}
	/* If this replaced the open file, the text in the editor is now the only copy.
	   Saving must ask first, even if both files have the same size and date. */
	if (replace && own_file && strcasecmp(to, app->path) == 0 && (!error || moved || !file_is_same(app))) {
		app->doc.modified = true;
		app->file_size = -1;
	}
	if (!error) {
		app->pasted++;
		next_item_done(app);
	}
	return error;
}

static void add_choice(App *app, Choice choice, const char *label) {
	app->choices[app->list.count] = choice;
	list_add(&app->list, label, false);
}

/* True if pasting there would destroy an original. This can happen when a folder
   is merged with one that it is inside of. */
static bool is_original(const App *app, const char *to) {
	return strcasecmp(to, app->paste_from) == 0 || path_is_inside(to, app->paste_from);
}

void paste_ask(App *app) {
	char from[PATH_SIZE], to[PATH_SIZE];
	bool is_dir = next_item(app)->is_dir, merging = next_item(app)->name[0];
	bool same_kind = is_dir == S_ISDIR(app->taken_stat.st_mode);
	bool original = paste_paths(app, from, to) && is_original(app, to);
	bool keep = merging && app->keep_merged && !is_dir;
	app->screen = SCREEN_TAKEN;
	list_clear(&app->list);
	add_choice(app, CHOICE_SKIP, "Skip");
	add_choice(app, CHOICE_RENAME, "Choose another name");
	if ((original && merging) || keep)
		app->message = "Cannot overwrite something that is being pasted";
	else if (same_kind && !original)
		add_choice(app, is_dir ? CHOICE_MERGE : CHOICE_REPLACE, is_dir ? "Merge the folders" : "Overwrite");
	if (merging) {
		add_choice(app, CHOICE_SKIP_ALL, "Skip all");
		/* If this was already chosen, it does not help here. */
		if (app->paste_all != CHOICE_REPLACE && !app->keep_merged)
			add_choice(app, CHOICE_REPLACE_ALL, "Overwrite all");
	}
}

/* Pastes what is inside the next folder instead of the folder itself. */
static const char *merge(App *app, const char *from) {
	char path[PATH_SIZE];
	List inside = { 0 };
	bool complete;
	const char *error = NULL;
	if (snprintf(path, sizeof path, "%s/", from) >= PATH_SIZE)
		return "A path is too long";
	if (!list_add_folder(&inside, path, &complete) || !complete)
		error = "Could not read the original";

	char *folder = strdup(next_item(app)->name);
	if (!folder)
		error = "Not enough memory";
	next_item_done(app);
	for (int i = inside.count - 1; i >= 0 && !error; i--) {
		if (name_is_unusable(inside.items[i].name))
			error = INSIDE_UNUSABLE;
		else if (snprintf(path, sizeof path, "%s/%s", folder, inside.items[i].name) >= PATH_SIZE)
			error = "A path is too long";
		else if (!list_add(&app->paste_items, path, inside.items[i].is_dir))
			error = "Not enough memory";
	}
	free(folder);
	list_clear(&inside);
	return error;
}

/* Pastes until everything is done or the user must be asked something. The
   choice is for the next item only. */
static void continue_paste(App *app, Choice choice) {
	char from[PATH_SIZE], to[PATH_SIZE];
	const char *error = NULL;
	app->screen = SCREEN_BROWSE;
	show_folder(app);
	refresh_drives(app->paste_from, app->paste_to);

	while (app->paste_items.count && !error) {
		bool is_dir = next_item(app)->is_dir, merging = next_item(app)->name[0], replace = false;
		if (!paste_paths(app, from, to)) {
			error = "A path is too long";
			break;
		}
		struct stat st;
		bool taken = stat(to, &st) == 0;
		if (!taken && errno != ENOENT) {
			error = NAME_UNKNOWN;
			break;
		}
		/* Agreeing to merge a folder includes the folders inside it. */
		bool merge_too = taken && is_dir && S_ISDIR(st.st_mode) && merging;
		if (choice == CHOICE_SKIP || (taken && !merge_too && app->paste_all == CHOICE_SKIP)) {
			next_item_done(app);
			app->skipped++;
			choice = CHOICE_ASK;
			continue;
		}
		if (taken) {
			bool both_files = !is_dir && !S_ISDIR(st.st_mode);
			if (is_dir && path_is_inside(to, from)) {
				error = "A folder cannot be put inside itself";
				break;
			}
			if ((choice == CHOICE_REPLACE || choice == CHOICE_MERGE) && !same_item(&st, &app->taken_stat)) {
				error = "The card has changed, so nothing was replaced";
				break;
			}
			if (choice == CHOICE_ASK)
				choice = app->paste_all;
			if (merge_too || choice == CHOICE_MERGE) {
				if (app->cut && !note_original(app, from, to, true))
					error = "Could not read the original";
				else
					error = merge(app, from);
				choice = CHOICE_ASK;
				continue;
			}
			replace = both_files && choice == CHOICE_REPLACE && !is_original(app, to) && !(merging && app->keep_merged);
			if (!replace) {
				app->taken_stat = st;
				paste_ask(app);
				return;
			}
		}
		choice = CHOICE_ASK;
		error = paste_next(app, from, to, replace);
	}
	finish_paste(app, error);
}

void paste_start(App *app) {
	struct stat st;
	strcpy(app->paste_from, app->clipboard);
	list_clear(&app->paste_items);
	app->pasted = app->skipped = 0;
	app->cut = app->clipboard_cut;
	app->same_drive = device_of(app->clipboard) == device_of(app->folder);
	app->paste_all = CHOICE_ASK;
	/* Pasted into the folder above its own, merging may reach originals not yet
	   copied, under names the card takes as one but strcasecmp() does not (É, é). */
	size_t len = strlen(app->folder);
	const char *slash = NULL;
	if (len && strncasecmp(app->clipboard, app->folder, len) == 0)
		slash = strchr(app->clipboard + len, '/');
	app->keep_merged = slash && slash > app->clipboard + len && slash[1] && !strchr(slash + 1, '/');
	storage_refresh(app->paste_from);
	if (stat(app->paste_from, &st) != 0)
		finish_paste(app, "What you copied is no longer there");
	else if (!same_item(&st, &app->clipboard_stat))
		finish_paste(app, "The card has changed, so nothing was pasted");
	else if (snprintf(app->paste_to, PATH_SIZE, "%s%s", app->folder, path_name(app->clipboard)) >= PATH_SIZE)
		finish_paste(app, "The path is too long");
	else if (!list_add(&app->paste_items, "", S_ISDIR(st.st_mode)))
		finish_paste(app, "Not enough memory");
	else
		continue_paste(app, CHOICE_ASK);
}

void paste_choose(App *app) {
	Choice choice = app->choices[app->list.selected];
	if (choice == CHOICE_RENAME) {
		const char *name = next_item(app)->name;
		ask_name(app, NAME_PASTE, path_name(name[0] ? name : app->paste_to));
		return;
	}
	if (choice == CHOICE_SKIP_ALL || choice == CHOICE_REPLACE_ALL) {
		app->paste_all = choice == CHOICE_SKIP_ALL ? CHOICE_SKIP : CHOICE_REPLACE;
		choice = CHOICE_ASK;
	}
	continue_paste(app, choice);
}

/* Pastes the next item under the name that was typed, then the rest. */
void paste_as(App *app, const char *path) {
	char from[PATH_SIZE], to[PATH_SIZE];
	struct stat st;
	refresh_drives(app->paste_from, path);
	if (stat(path, &st) == 0) {
		app->message = "That name is already taken. Choose another";
		return;
	}
	if (errno != ENOENT) {
		app->message = NAME_UNKNOWN;
		return;
	}
	app->screen = SCREEN_BROWSE;
	show_folder(app);
	paste_paths(app, from, to);
	bool whole = !next_item(app)->name[0];
	const char *error = paste_next(app, from, path, false);
	if (error) {
		finish_paste(app, error);
		return;
	}
	if (whole)
		strcpy(app->paste_to, path);
	continue_paste(app, CHOICE_ASK);
}

void paste_stop(App *app) {
	finish_paste(app, app->pasted ? "Stopped" : "Stopped. Nothing was copied");
}

void paste_free(App *app) {
	list_clear(&app->paste_items);
	forget_originals(app);
}
