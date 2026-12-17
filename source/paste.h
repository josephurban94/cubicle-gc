/* Pasting what was copied or cut, and asking about names that are taken. */
#ifndef CUBICLE_PASTE_H
#define CUBICLE_PASTE_H

#include "app.h"

/* Pastes the clipboard into the folder being browsed. */
void paste_start(App *app);

/* Shows the question about a name that is taken. */
void paste_ask(App *app);

/* Carries on with the answer that is selected. */
void paste_choose(App *app);

/* Carries on, with a name the user typed for the next item. */
void paste_as(App *app, const char *path);

/* Gives up at a question. */
void paste_stop(App *app);

void paste_free(App *app);

#endif
