#include "card_folders.h"

#include <string.h>

#include "game_db/game_db.h"
#include "sd.h"

card_folder_kind_t card_folder_kind(const char *name) {
    if (strcmp(name, "BOOT") == 0)
        return CARD_FOLDER_BOOT;
    if (strncmp(name, "Card", 4) == 0 && name[4 + strspn(name + 4, "0123456789")] == 0)
        return name[4] && strlen(name) <= 9 ? CARD_FOLDER_NUMBERED : CARD_FOLDER_OTHER;
    return name[0] && strlen(name) < MAX_GAME_ID_LENGTH ? CARD_FOLDER_NAMED : CARD_FOLDER_OTHER;
}

void for_each_card_folder(const char *cards_dir, bool (*visit)(const char *name, void *arg), void *arg) {
    char name[MAX_GAME_ID_LENGTH + 1];
    int dir_fd = sd_open(cards_dir, O_RDONLY);
    if (dir_fd < 0)
        return;
    int it_fd = -1;
    bool more = true;
    while (more && (it_fd = sd_iterate_dir(dir_fd, it_fd)) != -1) {
        /* A name that does not fit is cut to an empty one, so clear it each time. */
        memset(name, 0, sizeof(name));
        if (sd_is_dir(it_fd) && sd_get_name(it_fd, name, sizeof(name)) && card_folder_kind(name) != CARD_FOLDER_OTHER)
            more = visit(name, arg);
    }
    if (it_fd != -1)
        sd_close(it_fd);
    sd_close(dir_fd);
}

typedef struct {
    const char *name;
    int index;
    bool found;
} named_position_t;

static bool count_named(const char *name, void *arg) {
    named_position_t *position = arg;
    if (card_folder_kind(name) != CARD_FOLDER_NAMED)
        return true;
    position->index++;
    position->found = strcmp(name, position->name) == 0;
    return !position->found;
}

int named_card_folder_index(const char *cards_dir, const char *name) {
    named_position_t position = {.name = name};
    for_each_card_folder(cards_dir, count_named, &position);
    return position.found ? position.index : 0;
}
