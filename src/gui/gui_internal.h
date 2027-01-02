#pragma once
/* Drawing helpers and fonts of gui.c for the other screens. */

#include "lvgl.h"

extern const lv_font_t gui_tiny_font; /* 3x5, capitals and digits */
extern const lv_font_t gui_tall_font; /* 8x16 */

lv_obj_t *ui_scr_create(void);
lv_obj_t *ui_label_create_at(lv_obj_t *parent, int x, int y, const char *text);
lv_obj_t *ui_badge(lv_obj_t *parent, const char *text);
lv_obj_t *ui_rule(lv_obj_t *parent, int y);
void ui_label_invert(lv_obj_t *label, bool inverted);
const char *gui_console_name(void);
