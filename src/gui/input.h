#pragma once

#if WITH_GUI
#include "lvgl.h"
#endif

void input_flip(void);
void input_init(void);
void input_task(void);
#if WITH_GUI
void input_update_display(lv_obj_t *line);
#endif
int input_get_pressed(void);
int input_is_down_raw(int idx);
void input_flush(void);
void input_ignore_held(void);
int input_is_any_down(void);
int input_hold_percent(void);

enum {
    INPUT_KEY_NEXT = 50,
    INPUT_KEY_PREV = 51,
    INPUT_KEY_ENTER = 52,
    INPUT_KEY_BACK = 53,
    INPUT_KEY_MENU = 54,
    INPUT_KEY_BOOT = 55
};
