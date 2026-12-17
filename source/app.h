/* The program itself: screens and what each button does. Hardware independent. */
#ifndef CUBICLE_APP_H
#define CUBICLE_APP_H

#include <sys/stat.h>

#include "editor.h"
#include "input.h"
#include "keyboard.h"
#include "list.h"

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
} Screen;

/* What browsing or confirming will lead to. */
typedef enum {
	TASK_OPEN,
	TASK_SAVE,    /* under a name chosen by the user */
	TASK_RESAVE,  /* over a file that is not the one that was opened */
	TASK_NEW,
	TASK_EXIT,
} Task;

/* What the name being typed is for. */
typedef enum { NAME_SAVE, NAME_NEW_FILE, NAME_NEW_FOLDER, NAME_RENAME, NAME_PASTE } Naming;

typedef enum { ACTION_NEW_FILE, ACTION_NEW_FOLDER, ACTION_PASTE, ACTION_COPY, ACTION_RENAME, ACTION_DELETE, ACTION_COUNT } Action;

typedef struct App App;
struct App {
	Editor doc;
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

	char clipboard[PATH_SIZE]; /* what Paste will copy; may be empty */
	char progress[48];

	/* If set, shows the screen at once and tells whether B is held. Called during
	   work that takes a while. */
	bool (*redraw)(App *app);

	bool wide; /* the TV shows the picture in 16:9 */
	bool quit;

	unsigned held_before, ignored;
	Repeat select_repeat, cursor_repeat, a_repeat, b_repeat, x_repeat, start_repeat;
};

bool app_init(App *app);
void app_free(App *app);
/* Call once per frame. Returns true if any input was active. */
bool app_update(App *app, const Input *in);

/* The last part of a path. */
const char *path_name(const char *path);

#endif
