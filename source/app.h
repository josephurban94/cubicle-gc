/* The program itself: screens and what each button does. Hardware independent. */
#ifndef CUBICLE_APP_H
#define CUBICLE_APP_H

#include <sys/stat.h>

#include "editor.h"
#include "input.h"
#include "keyboard.h"
#include "list.h"

#define VERSION "v0.1.0" /* the same as the release's tag */
#define PATH_SIZE 768
#define HISTORY_SIZE 32

typedef enum {
	SCREEN_EDIT,
	SCREEN_NAME, /* typing a name */
	SCREEN_MENU,
	SCREEN_BROWSE,
	SCREEN_CONFIRM,
	SCREEN_ACTIONS, /* what to do in the folder being browsed */
	SCREEN_DELETE,  /* asking whether to */
	SCREEN_TAKEN,   /* asking what to do because a name is taken while pasting */
} Screen;

/* What browsing or confirming will lead to. */
typedef enum {
	TASK_OPEN,
	TASK_SAVE,    /* under a name chosen by the user */
	TASK_RESAVE,  /* over a file that is not the one that was opened */
	TASK_CLOSE,
} Task;

/* What the name being typed is for. */
typedef enum { NAME_SAVE, NAME_NEW_FILE, NAME_NEW_FOLDER, NAME_RENAME, NAME_PASTE } Naming;

typedef enum { ACTION_NEW_FILE, ACTION_NEW_FOLDER, ACTION_PASTE, ACTION_COPY, ACTION_CUT, ACTION_RENAME, ACTION_DELETE, ACTION_COUNT } Action;

typedef enum { CHOICE_ASK, CHOICE_SKIP, CHOICE_RENAME, CHOICE_REPLACE, CHOICE_MERGE, CHOICE_SKIP_ALL, CHOICE_REPLACE_ALL, CHOICE_COUNT } Choice;

/* Something that was copied, to be deleted at the end of a move. */
typedef struct {
	char *from, *to;
	struct stat stat;
	bool merged; /* a folder whose contents were pasted one by one */
} Original;

typedef struct App App;
struct App {
	Editor doc;
	bool editing; /* a document is open, though Save as may be browsing */
	bool closing; /* Close is waiting for the text to be saved */
	char path[PATH_SIZE]; /* empty until the document has a file */
	bool crlf;
	off_t file_size; /* of the file when last opened or saved */
	time_t file_time;

	Screen screen;
	Task task;
	Keyboard keyboard;
	Naming naming;
	Editor name;
	List list;
	char folder[PATH_SIZE]; /* ends in a slash; empty for the list of devices */
	char target[PATH_SIZE]; /* the item in folder that actions apply to; may be empty */
	int target_pos;
	Action actions[ACTION_COUNT]; /* what each item in the list of actions does */
	struct stat target_stat;
	char history[HISTORY_SIZE][PATH_SIZE]; /* folders visited, for Back and Forward */
	int history_count, history_pos;
	const char *message;    /* shown until the next input; may be NULL */

	char clipboard[PATH_SIZE]; /* what Paste will copy or move; may be empty */
	bool clipboard_cut;
	struct stat clipboard_stat; /* to notice a swapped card before pasting */
	char progress[96];

	/* Pasting. Paths in the list are relative to both folders or files, and the
	   last one is next. Merging a folder replaces it with what is inside. */
	char paste_from[PATH_SIZE], paste_to[PATH_SIZE];
	List paste_items;
	Original *originals; /* only used when moving */
	int original_count;
	int pasted, skipped;
	bool cut, same_drive;
	bool keep_merged; /* pasted into the folder above its own: never overwrite while merging */
	Choice choices[CHOICE_COUNT]; /* what each item in the list of choices does */
	Choice paste_all;             /* for every taken name, or CHOICE_ASK */
	struct stat taken_stat;       /* what has the name being asked about */

	/* If set, shows the screen at once and tells whether B is held. Called during
	   work that takes a while. */
	bool (*redraw)(App *app);

	bool wide; /* the TV shows the picture in 16:9 */
	bool started; /* the drives have been looked for */
	bool quit;

	unsigned held_before, ignored;
	Repeat select_repeat, cursor_repeat, a_repeat, b_repeat, x_repeat, enter_repeat;
};

bool app_init(App *app);
void app_free(App *app);
/* Call once per frame. Returns true if any input was active. */
bool app_update(App *app, const Input *in);

/* The folder that the name being typed is for. */
void name_folder(const App *app, char folder[PATH_SIZE]);

/* The last part of a path. */
const char *path_name(const char *path);

#endif
