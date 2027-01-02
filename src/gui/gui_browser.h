#pragma once
/* Two screens opened from the menu: the list of cards and the saves on the current card. */

#include <stdbool.h>

#include "lvgl.h"

void gui_browser_open_cards(void);
void gui_browser_open_saves(void);
/* The screen that is open, or NULL. */
lv_obj_t *gui_browser_screen(void);
void gui_browser_close(void);
/* Deletes the screens that were left; call it outside their events. */
void gui_browser_collect(void);
/* Animates the icon of the shown save. */
void gui_browser_task(void);

/* A 32x32 image for the icon of a save. The data stays in the image, one icon per object. */
typedef struct {
    lv_obj_t *image;
    lv_img_dsc_t dsc;
    uint8_t data[8 + 32 * 32 / 8];
} gui_icon_t;
void gui_icon_create(gui_icon_t *icon, lv_obj_t *parent, int x, int y);
/* NULL hides the icon. */
void gui_icon_set(gui_icon_t *icon, const uint8_t *bits);
