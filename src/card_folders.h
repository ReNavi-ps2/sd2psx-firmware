#pragma once
/* Folders of the cards on the SD card. */

#include <stdbool.h>

typedef enum {
    CARD_FOLDER_OTHER,    /* not a card, or a name too long for the card manager */
    CARD_FOLDER_BOOT,     /* BOOT */
    CARD_FOLDER_NUMBERED, /* Card1, Card2, ... */
    CARD_FOLDER_NAMED,    /* game IDs and other names */
} card_folder_kind_t;
card_folder_kind_t card_folder_kind(const char *name);
/* Calls visit for every card folder in the order of the directory, until it returns false. */
void for_each_card_folder(const char *cards_dir, bool (*visit)(const char *name, void *arg), void *arg);
/* Position among the named folders as in try_set_named_card_folder(), from 1; 0 if there is none. */
int named_card_folder_index(const char *cards_dir, const char *name);
