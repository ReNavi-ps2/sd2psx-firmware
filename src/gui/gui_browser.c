#include "gui_browser.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "card_config.h"
#include "card_folders.h"
#include "card_saves.h"
#include "config.h"
#include "game_db/game_db.h"
#include "gui_internal.h"
#include "hardware/timer.h"
#include "input.h"
#include "ps1/ps1_cardman.h"
#include "ps1/ps1_mmce.h"
#include "ps2/mmceman/ps2_mmceman.h"
#include "ps2/ps2_cardman.h"
#include "settings.h"

#define ROWS 4
#define MAX_CARDS 250
#define FRAME_US 250000

typedef struct {
    char folder[MAX_GAME_ID_LENGTH];
    uint8_t order[6]; /* BOOT, then numbered cards by number, then names by title */
} card_entry_t;

static lv_obj_t *active;

static lv_obj_t *scr_cards, *cards_badge, *cards_folder, *cards_position, *cards_rows[ROWS];
static lv_style_t scroll_style;
static lv_anim_t scroll_animation;
static card_entry_t *cards;
static int card_count, card_selected, card_top;

static lv_obj_t *scr_saves, *saves_badge, *saves_position, *saves_size, *saves_title, *saves_name;
static gui_icon_t saves_icon;
static card_save_t save;
static int save_count, save_index, save_frame;
static uint64_t save_frame_time;

static bool is_ps1(void) {
    return settings_get_mode(true) == MODE_PS1;
}

void gui_icon_create(gui_icon_t *icon, lv_obj_t *parent, int x, int y) {
    static const uint8_t palette[8] = {0, 0, 0, 0xff, 0xff, 0xff, 0xff, 0xff};
    memcpy(icon->data, palette, sizeof(palette));
    icon->dsc = (lv_img_dsc_t){
        .header = {.cf = LV_IMG_CF_INDEXED_1BIT, .w = 32, .h = 32},
        .data_size = sizeof(icon->data),
        .data = icon->data,
    };
    icon->image = lv_img_create(parent);
    lv_img_set_src(icon->image, &icon->dsc);
    lv_obj_set_pos(icon->image, x, y);
    lv_obj_add_flag(icon->image, LV_OBJ_FLAG_HIDDEN);
}

void gui_icon_set(gui_icon_t *icon, const uint8_t *bits) {
    if (!bits) {
        lv_obj_add_flag(icon->image, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    memcpy(icon->data + 8, bits, sizeof(icon->data) - 8);
    lv_img_cache_invalidate_src(&icon->dsc);
    lv_obj_clear_flag(icon->image, LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(icon->image);
}

/* ---- Cards */
static int compare_cards(const void *a, const void *b) {
    const card_entry_t *x = a, *y = b;
    int order = memcmp(x->order, y->order, sizeof(x->order));
    return order ? order : strcmp(x->folder, y->folder);
}

static bool add_card(const char *name, void *arg) {
    int *last = arg;
    card_entry_t *card = &cards[card_count++];
    memset(card, 0, sizeof(*card));
    snprintf(card->folder, sizeof(card->folder), "%s", name);
    card_folder_kind_t kind = card_folder_kind(name);
    card->order[0] = (uint8_t)kind;
    if (kind == CARD_FOLDER_NUMBERED) {
        int number = atoi(name + 4);
        card->order[1] = (uint8_t)(number >> 8);
        card->order[2] = (uint8_t)number;
        if (number > *last && number < UINT16_MAX)
            *last = number;
    } else if (kind == CARD_FOLDER_NAMED) {
        static char title[128];
        snprintf(title, sizeof(title), "%s", name);
        game_db_get_game_name(name, title);
        for (size_t i = 1; i < sizeof(card->order) && title[i - 1]; ++i)
            card->order[i] = (uint8_t)toupper((unsigned char)title[i - 1]);
    }
    return card_count < MAX_CARDS;
}

static void load_cards(void) {
    int last = 0;
    card_count = 0;
    if (!cards)
        cards = malloc(sizeof(card_entry_t) * (MAX_CARDS + 1));
    if (!cards)
        return;
    for_each_card_folder(is_ps1() ? ps1_cardman_get_home() : ps2_cardman_get_home(), add_card, &last);
    /* The last row creates the next numbered card. */
    int limit = is_ps1() ? settings_get_ps1_maxcardidx() : settings_get_ps2_maxcardidx();
    if (last < (limit ? limit : UINT16_MAX - 1)) {
        card_entry_t *card = &cards[card_count++];
        memset(card, 0, sizeof(*card));
        card->order[0] = UINT8_MAX;
        snprintf(card->folder, sizeof(card->folder), "Card%d", (last + 1) & UINT16_MAX);
    }
    qsort(cards, (size_t)card_count, sizeof(*cards), compare_cards);

    const char *current = is_ps1() ? ps1_cardman_get_folder_name() : ps2_cardman_get_folder_name();
    card_selected = 0;
    for (int i = 0; i < card_count; ++i)
        if (strcmp(cards[i].folder, current) == 0)
            card_selected = i;
    card_top = LV_MAX(0, LV_MIN(card_selected - 1, card_count - ROWS));
}

static void card_title(const card_entry_t *card, char *title, size_t size) {
    card_folder_kind_t kind = card_folder_kind(card->folder);
    title[0] = 0;
    if (card->order[0] == UINT8_MAX) {
        snprintf(title, size, "+ New card");
        return;
    }
    card_config_read_channel_name(card->folder, kind == CARD_FOLDER_BOOT ? "BootCard" : card->folder, "1", title, size);
    if (!title[0] && kind == CARD_FOLDER_NAMED)
        game_db_get_game_name(card->folder, title);
    if (title[0])
        return;
    if (kind == CARD_FOLDER_BOOT)
        snprintf(title, size, "Boot card");
    else if (kind == CARD_FOLDER_NUMBERED)
        snprintf(title, size, "Card %s", card->folder + 4);
    else
        snprintf(title, size, "%s", card->folder);
}

static void show_cards(void) {
    static char title[128];
    const char *current = is_ps1() ? ps1_cardman_get_folder_name() : ps2_cardman_get_folder_name();
    if (card_selected < card_top)
        card_top = card_selected;
    if (card_selected >= card_top + ROWS)
        card_top = card_selected - ROWS + 1;
    for (int i = 0; i < ROWS; ++i) {
        int n = card_top + i;
        bool selected = n == card_selected;
        title[0] = 0;
        if (n < card_count) {
            /* The mark of the current card, as in the menus. */
            bool mark = strcmp(cards[n].folder, current) == 0;
            title[0] = mark ? '>' : ' ';
            card_title(&cards[n], title + 1, sizeof(title) - 1);
        }
        lv_label_set_long_mode(cards_rows[i], selected ? LV_LABEL_LONG_SCROLL_CIRCULAR : LV_LABEL_LONG_CLIP);
        lv_label_set_text(cards_rows[i], title);
        ui_label_invert(cards_rows[i], selected && n < card_count);
    }
    lv_label_set_text_static(cards_badge, gui_console_name());
    lv_label_set_text(cards_folder, card_count ? cards[card_selected].folder : "No cards");
    lv_label_set_text_fmt(cards_position, "%d/%d", card_count ? card_selected + 1 : 0, card_count);
}

/* ---- Saves */
static void show_save(void) {
    save_index = save_count > 0 ? (save_index + save_count) % save_count : 0;
    const char *message = NULL, *hint = "";
    if (!is_ps1() && ps2_cardman_builtin_active()) {
        message = "Boot card";
        hint = "It has no saves";
    } else if (!is_ps1() && !ps2_cardman_is_idle()) {
        message = "Loading card";
        hint = "Try again";
    } else {
        save.frames = 0;
        save_count = is_ps1() ? card_saves_ps1(ps1_cardman_read_sector, save_index, &save)
                              : card_saves_ps2(ps2_cardman_read_sector, save_index, &save);
        if (save_count < 0)
            message = "Not formatted";
        else if (save_count == 0)
            message = "No saves";
        else if (save_index >= save_count) /* deleted by the console meanwhile */
            message = "Card changed";
    }

    lv_label_set_text_static(saves_badge, gui_console_name());
    bool icon = !message && save.frames;
    save_frame = 0;
    save_frame_time = time_us_64();
    gui_icon_set(&saves_icon, icon ? save.icon[0] : NULL);
    lv_obj_set_x(saves_title, icon ? 36 : 0);
    lv_obj_set_width(saves_title, icon ? DISPLAY_WIDTH - 36 : DISPLAY_WIDTH);
    lv_obj_set_x(saves_name, icon ? 36 : 0);
    lv_obj_set_width(saves_name, icon ? DISPLAY_WIDTH - 36 : DISPLAY_WIDTH);
    lv_label_set_text(saves_title, message ? message : save.title);
    lv_label_set_text(saves_name, message ? hint : save.name);
    if (message) {
        lv_label_set_text_static(saves_position, "Saves");
        lv_label_set_text_static(saves_size, "");
    } else {
        lv_label_set_text_fmt(saves_position, "Save %d/%d", save_index + 1, save_count);
        lv_label_set_text_fmt(saves_size, is_ps1() ? "%u BLK" : "%uKB", (unsigned)save.size);
    }
}

void gui_browser_task(void) {
    if (!active || active != scr_saves || save.frames < 2 || lv_obj_has_flag(saves_icon.image, LV_OBJ_FLAG_HIDDEN))
        return;
    if (time_us_64() - save_frame_time < FRAME_US)
        return;
    save_frame_time = time_us_64();
    save_frame = (save_frame + 1) % save.frames;
    gui_icon_set(&saves_icon, save.icon[save_frame]);
}

/* ---- Common */
lv_obj_t *gui_browser_screen(void) {
    return active;
}

void gui_browser_close(void) {
    active = NULL;
    free(cards);
    cards = NULL;
    card_count = 0;
}

static void evt_cards(lv_event_t *event) {
    uint32_t key = lv_indev_get_key(lv_indev_get_act());
    if (key == INPUT_KEY_ENTER && card_count) {
        if (is_ps1())
            ps1_mmce_set_folder(cards[card_selected].folder);
        else
            ps2_mmceman_set_folder(cards[card_selected].folder);
        gui_browser_close();
    } else if (key == INPUT_KEY_BACK || key == INPUT_KEY_MENU) {
        gui_browser_close();
    } else if ((key == INPUT_KEY_NEXT || key == INPUT_KEY_PREV) && card_count) {
        card_selected = (card_selected + (key == INPUT_KEY_NEXT ? 1 : card_count - 1)) % card_count;
        show_cards();
    }
    lv_event_stop_bubbling(event);
}

static void evt_saves(lv_event_t *event) {
    uint32_t key = lv_indev_get_key(lv_indev_get_act());
    if (key == INPUT_KEY_BACK || key == INPUT_KEY_MENU) {
        gui_browser_close();
    } else if (key == INPUT_KEY_NEXT || key == INPUT_KEY_PREV) {
        save_index += key == INPUT_KEY_NEXT ? 1 : -1;
        show_save();
    }
    lv_event_stop_bubbling(event);
}

static lv_obj_t *tiny_label(lv_obj_t *parent, int x, int y, const char *text) {
    lv_obj_t *label = ui_label_create_at(parent, x, y, text);
    lv_obj_set_style_text_font(label, &gui_tiny_font, 0);
    return label;
}

static lv_obj_t *scrolling_label(lv_obj_t *parent, int x, int y, int width) {
    lv_obj_t *label = ui_label_create_at(parent, x, y, "");
    lv_label_set_long_mode(label, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_width(label, width);
    lv_obj_add_style(label, &scroll_style, 0);
    return label;
}

static void create_cards_screen(void) {
    scr_cards = ui_scr_create();
    lv_obj_add_event_cb(scr_cards, evt_cards, LV_EVENT_KEY, NULL);
    cards_badge = ui_badge(scr_cards, "");
    cards_folder = ui_label_create_at(scr_cards, 29, 2, "");
    lv_obj_set_width(cards_folder, 75);
    lv_label_set_long_mode(cards_folder, LV_LABEL_LONG_CLIP);
    cards_position = tiny_label(scr_cards, 0, 0, "");
    lv_obj_align(cards_position, LV_ALIGN_TOP_RIGHT, 1, 3);
    ui_rule(scr_cards, 11);
    for (int i = 0; i < ROWS; ++i) {
        cards_rows[i] = scrolling_label(scr_cards, 0, 13 + i * 10, DISPLAY_WIDTH);
        lv_obj_set_height(cards_rows[i], 10);
        lv_obj_set_style_pad_top(cards_rows[i], 1, 0);
    }
    ui_rule(scr_cards, 54);
    tiny_label(scr_cards, 0, 58, "HOLD L: BACK");
    lv_obj_align(tiny_label(scr_cards, 0, 0, "HOLD R: USE"), LV_ALIGN_TOP_RIGHT, 1, 58);
}

static void create_saves_screen(void) {
    scr_saves = ui_scr_create();
    lv_obj_add_event_cb(scr_saves, evt_saves, LV_EVENT_KEY, NULL);
    saves_badge = ui_badge(scr_saves, "");
    saves_position = ui_label_create_at(scr_saves, 29, 2, "");
    saves_size = tiny_label(scr_saves, 0, 0, "");
    lv_obj_align(saves_size, LV_ALIGN_TOP_RIGHT, 1, 3);
    ui_rule(scr_saves, 11);
    gui_icon_create(&saves_icon, scr_saves, 0, 16);
    saves_title = scrolling_label(scr_saves, 0, 17, DISPLAY_WIDTH);
    lv_obj_set_style_text_font(saves_title, &gui_tall_font, 0);
    saves_name = scrolling_label(scr_saves, 0, 38, DISPLAY_WIDTH);
    ui_rule(scr_saves, 52);
    ui_label_create_at(scr_saves, 0, 55, "<");
    lv_obj_align(tiny_label(scr_saves, 0, 0, "HOLD L: BACK"), LV_ALIGN_TOP_MID, 0, 57);
    lv_obj_align(ui_label_create_at(scr_saves, 0, 0, ">"), LV_ALIGN_TOP_RIGHT, 0, 55);
}

/* The screens exist only while they are open: the LVGL heap has no room for everything at once. */
static void open_screen(void (*create)(void), lv_obj_t **screen) {
    static bool styled;
    if (!styled) {
        styled = true;
        lv_anim_init(&scroll_animation);
        lv_anim_set_delay(&scroll_animation, 1000);
        lv_style_init(&scroll_style);
        lv_style_set_anim(&scroll_style, &scroll_animation);
    }
    gui_browser_close();
    gui_browser_collect();
    if (!*screen) /* reopened before it was left */
        create();
    active = *screen;
}

void gui_browser_open_cards(void) {
    open_screen(create_cards_screen, &scr_cards);
    load_cards();
    show_cards();
}

void gui_browser_open_saves(void) {
    open_screen(create_saves_screen, &scr_saves);
    save_index = save_count = 0;
    show_save();
}

void gui_browser_collect(void) {
    lv_obj_t **screens[] = {&scr_cards, &scr_saves};
    for (int i = 0; i < 2; ++i) {
        lv_obj_t *screen = *screens[i];
        if (screen && screen != active && screen != lv_scr_act()) {
            lv_obj_del(screen);
            *screens[i] = NULL;
        }
    }
}
