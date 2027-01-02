#include "gui.h"

#include <debug.h>
#include <game_db/game_db.h>
#include <ps1/ps1_mmce.h>
#include <ps2/card_emu/ps2_mc_data_interface.h>
#include <ps2/mmceman/ps2_mmceman.h>
#include <ps2/history_tracker/ps2_history_tracker.h>
#include <src/core/lv_disp.h>
#include <src/core/lv_obj.h>
#include <src/core/lv_obj_class.h>
#include <src/core/lv_obj_style.h>
#include <src/core/lv_obj_tree.h>
#include <src/hal/lv_hal_disp.h>
#include <src/misc/lv_anim.h>
#include <src/misc/lv_style.h>
#include <src/widgets/lv_label.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "card_config.h"
#include "config.h"
#include "debug.h"
#include "hardware/timer.h"
#include "input.h"
#include "keystore.h"
#include "oled.h"
#include "ps1/ps1_cardman.h"
#include "ps1/ps1_mc_data_interface.h"
#include "ps2/ps2_cardman.h"
#include "ps2/opengate_builtin.h"
#include "splash.h"
#include "settings.h"
#include "gui_menu.h"
#include "gui_browser.h"
#include "gui_internal.h"
#include "card_saves.h"
#include "ui_theme_mono.h"
#include "version/version.h"

#if LOG_LEVEL_GUI == 0
    #define log(x...)
#else
    #define log(level, fmt, x...) LOG_PRINT(LOG_LEVEL_GUI, level, fmt, ##x)
#endif

static uint64_t time_screen;

/* Displays the line at the bottom for long pressing buttons */
static lv_obj_t *g_navbar, *g_progress_bar, *g_progress_text, *g_progress_pct, *g_write_indicator;

static lv_obj_t *scr_card_switch, *scr_main, *scr_splash, *scr_menu;
static lv_obj_t *main_status, *main_capacity, *main_note;
static lv_obj_t *main_left_hint, *main_right_hint, *main_menu_hint, *main_hold;
static lv_obj_t *main_channels;
static int main_channel, main_channel_count;
static lv_obj_t *main_channel_word;
static gui_icon_t main_icon;
static lv_obj_t *scr_boot, *boot_title, *boot_percent, *boot_detail, *boot_bar, *boot_hint;
static opengate_status_t boot_status;
static lv_style_t style_inv, main_scroll_style;
static lv_anim_t main_scroll_animation;
static lv_obj_t *scr_main_idx_lbl, *scr_main_channel_lbl, *src_main_title_lbl;

static int have_oled;
static lv_obj_t *splash_image, *splash_version;
static bool usb_screen, wait_button_release;
static bool usb_nav_hidden;
static enum {
    UI_STATE_SPLASH,
    UI_STATE_MAIN,
    UI_STATE_MENU,
    UI_STATE_BROWSER,
    UI_STATE_SWITCHING,
    UI_STATE_GAME_IMG
} ui_state;
static int current_progress;
static int displayed_progress = -1;
static bool refresh_gui;
static bool installing_exploit;

#define COLOR_FG lv_color_white()
#define COLOR_BG lv_color_black()

#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define PROGRESS_WIDTH (DISPLAY_WIDTH - 10)

/* Large numerals share the normal font for any non-numeric text. */
#define NUMBER(a, b, c, d, e, f, g) {a, a, b, b, c, c, d, d, e, e, f, f, g, g}
static const uint8_t number_glyphs[][14] = {
    NUMBER(0x3c, 0x66, 0x66, 0x66, 0x66, 0x66, 0x3c),
    NUMBER(0x18, 0x38, 0x18, 0x18, 0x18, 0x18, 0x3c),
    NUMBER(0x3c, 0x66, 0x06, 0x0c, 0x30, 0x60, 0x7e),
    NUMBER(0x3c, 0x66, 0x06, 0x1c, 0x06, 0x66, 0x3c),
    NUMBER(0x0c, 0x1c, 0x2c, 0x4c, 0x7e, 0x0c, 0x0c),
    NUMBER(0x7e, 0x60, 0x7c, 0x06, 0x06, 0x66, 0x3c),
    NUMBER(0x1c, 0x30, 0x60, 0x7c, 0x66, 0x66, 0x3c),
    NUMBER(0x7e, 0x06, 0x0c, 0x18, 0x30, 0x30, 0x30),
    NUMBER(0x3c, 0x66, 0x66, 0x3c, 0x66, 0x66, 0x3c),
    NUMBER(0x3c, 0x66, 0x66, 0x3e, 0x06, 0x0c, 0x38),
    NUMBER(0x62, 0x64, 0x08, 0x10, 0x20, 0x46, 0x86),
};
#undef NUMBER

static const uint8_t *number_bitmap(const lv_font_t *font, uint32_t c) {
    (void)font;
    if (c >= '0' && c <= '9')
        return number_glyphs[c - '0'];
    return c == '%' ? number_glyphs[10] : NULL;
}

static bool number_metrics(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t c, uint32_t next) {
    (void)next;
    if (!number_bitmap(font, c))
        return false;
    *dsc = (lv_font_glyph_dsc_t){.adv_w = 11, .box_w = 8, .box_h = 14, .bpp = 1};
    return true;
}

static const lv_font_t number_font = {
    .get_glyph_dsc = number_metrics,
    .get_glyph_bitmap = number_bitmap,
    .line_height = 16,
    .fallback = LV_FONT_DEFAULT,
};

/* 3x5 pixel font for the boot splash version string. Lowercase letters render as
 * capitals; each glyph is 15 packed bits, top-left pixel in bit 7 of the first byte. */
static const struct {
    char c;
    uint8_t bitmap[2];
} tiny_glyphs[] = {
    {'0', {0xf6, 0xde}}, /* ### #.# #.# #.# ### */
    {'1', {0x59, 0x2e}}, /* .#. ##. .#. .#. ### */
    {'2', {0xe7, 0xce}}, /* ### ..# ### #.. ### */
    {'3', {0xe5, 0x9e}}, /* ### ..# .## ..# ### */
    {'4', {0xb7, 0x92}}, /* #.# #.# ### ..# ..# */
    {'5', {0xf3, 0x9e}}, /* ### #.. ### ..# ### */
    {'6', {0xf3, 0xde}}, /* ### #.. ### #.# ### */
    {'7', {0xe4, 0xa4}}, /* ### ..# ..# .#. .#. */
    {'8', {0xf7, 0xde}}, /* ### #.# ### #.# ### */
    {'9', {0xf7, 0x9e}}, /* ### #.# ### ..# ### */
    {'A', {0x57, 0xda}}, /* .#. #.# ### #.# #.# */
    {'B', {0xd7, 0x5c}}, /* ##. #.# ##. #.# ##. */
    {'C', {0x72, 0x46}}, /* .## #.. #.. #.. .## */
    {'D', {0xd6, 0xdc}}, /* ##. #.# #.# #.# ##. */
    {'E', {0xf3, 0x4e}}, /* ### #.. ##. #.. ### */
    {'F', {0xf3, 0x48}}, /* ### #.. ##. #.. #.. */
    {'G', {0x72, 0xd6}}, /* .## #.. #.# #.# .## */
    {'H', {0xb7, 0xda}}, /* #.# #.# ### #.# #.# */
    {'I', {0xe9, 0x2e}}, /* ### .#. .#. .#. ### */
    {'J', {0x24, 0xd4}}, /* ..# ..# ..# #.# .#. */
    {'K', {0xb7, 0x5a}}, /* #.# #.# ##. #.# #.# */
    {'L', {0x92, 0x4e}}, /* #.. #.. #.. #.. ### */
    {'M', {0xbf, 0xda}}, /* #.# ### ### #.# #.# */
    {'N', {0xd6, 0xda}}, /* ##. #.# #.# #.# #.# */
    {'O', {0x56, 0xd4}}, /* .#. #.# #.# #.# .#. */
    {'P', {0xd7, 0x48}}, /* ##. #.# ##. #.. #.. */
    {'Q', {0x56, 0xe6}}, /* .#. #.# #.# ##. .## */
    {'R', {0xd7, 0x5a}}, /* ##. #.# ##. #.# #.# */
    {'S', {0x71, 0x1c}}, /* .## #.. .#. ..# ##. */
    {'T', {0xe9, 0x24}}, /* ### .#. .#. .#. .#. */
    {'U', {0xb6, 0xde}}, /* #.# #.# #.# #.# ### */
    {'V', {0xb6, 0xd4}}, /* #.# #.# #.# #.# .#. */
    {'W', {0xb7, 0xfa}}, /* #.# #.# ### ### #.# */
    {'X', {0xb5, 0x5a}}, /* #.# #.# .#. #.# #.# */
    {'Y', {0xb5, 0x24}}, /* #.# #.# .#. .#. .#. */
    {'Z', {0xe5, 0x4e}}, /* ### ..# .#. #.. ### */
    {'.', {0x00, 0x04}}, /* ... ... ... ... .#. */
    {':', {0x08, 0x20}}, /* ... .#. ... .#. ... */
    {'-', {0x03, 0x80}}, /* ... ... ### ... ... */
    {'_', {0x00, 0x0e}}, /* ... ... ... ... ### */
    {'+', {0x0b, 0xa0}}, /* ... .#. ### .#. ... */
    {'/', {0x25, 0x48}}, /* ..# ..# .#. #.. #.. */
};

static const uint8_t *tiny_bitmap(const lv_font_t *font, uint32_t c) {
    (void)font;
    if (c >= 'a' && c <= 'z')
        c -= 'a' - 'A';
    for (size_t i = 0; i < sizeof(tiny_glyphs) / sizeof(tiny_glyphs[0]); ++i)
        if ((uint32_t)tiny_glyphs[i].c == c)
            return tiny_glyphs[i].bitmap;
    return NULL;
}

static bool tiny_metrics(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t c, uint32_t next) {
    (void)next;
    if (c == ' ') {
        *dsc = (lv_font_glyph_dsc_t){.adv_w = 3};
        return true;
    }
    if (!tiny_bitmap(font, c))
        return false;
    *dsc = (lv_font_glyph_dsc_t){.adv_w = 4, .box_w = 3, .box_h = 5, .bpp = 1};
    return true;
}

const lv_font_t gui_tiny_font = {
    .get_glyph_dsc = tiny_metrics,
    .get_glyph_bitmap = tiny_bitmap,
    .line_height = 5,
};

/* The normal font at double height, for titles. */
static const uint8_t *tall_bitmap(const lv_font_t *font, uint32_t c) {
    (void)font;
    static uint8_t tall[16]; /* LVGL draws a glyph before it asks for the next one */
    lv_font_glyph_dsc_t dsc;
    const uint8_t *src = lv_font_unscii_8.get_glyph_bitmap(LV_FONT_DEFAULT, c);
    if (!src || !lv_font_unscii_8.get_glyph_dsc(LV_FONT_DEFAULT, &dsc, c, 0) || dsc.box_w * dsc.box_h > 64)
        return NULL;
    memset(tall, 0, sizeof(tall));
    for (int y = 0, out = 0; y < dsc.box_h * 2; ++y)
        for (int x = 0; x < dsc.box_w; ++x, ++out) {
            int in = y / 2 * dsc.box_w + x;
            if (src[in / 8] & (0x80 >> (in % 8)))
                tall[out / 8] |= 0x80 >> (out % 8);
        }
    return tall;
}

static bool tall_metrics(const lv_font_t *font, lv_font_glyph_dsc_t *dsc, uint32_t c, uint32_t next) {
    (void)font;
    if (!lv_font_unscii_8.get_glyph_dsc(LV_FONT_DEFAULT, dsc, c, next))
        return false;
    dsc->box_h *= 2;
    dsc->ofs_y *= 2;
    return true;
}

const lv_font_t gui_tall_font = {
    .get_glyph_dsc = tall_metrics,
    .get_glyph_bitmap = tall_bitmap,
    .line_height = 17,
};


static void ui_goto_screen(lv_obj_t *scr) {
    if (lv_scr_act() != scr) {
        UI_GOTO_SCREEN(scr);
        time_screen = time_us_64();
    }
}

lv_obj_t *ui_scr_create(void) {
    lv_obj_t *obj = lv_obj_create(NULL);
    lv_obj_add_flag(obj, LV_OBJ_FLAG_EVENT_BUBBLE);
    lv_group_add_obj(lv_group_get_default(), obj);
    return obj;
}

static lv_obj_t *ui_label_create(lv_obj_t *parent, const char *text) {
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text_static(label, text ? text : "");
    return label;
}

lv_obj_t *ui_label_create_at(lv_obj_t *parent, int x, int y, const char *text) {
    lv_obj_t *label = ui_label_create(parent, text);
    lv_obj_set_align(label, LV_ALIGN_TOP_LEFT);
    lv_obj_set_pos(label, (lv_coord_t)x, (lv_coord_t)y);
    return label;
}

static lv_obj_t *ui_band(lv_obj_t *parent, int y, const char *text) {
    lv_obj_t *label = ui_label_create_at(parent, 0, y, text);
    lv_obj_add_style(label, &style_inv, 0);
    lv_obj_set_size(label, DISPLAY_WIDTH, 12);
    lv_obj_set_style_pad_top(label, 2, 0);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    return label;
}

static lv_obj_t *ui_panel(lv_obj_t *parent, int x, int y, int width, int height) {
    lv_obj_t *panel = lv_obj_create(parent);
    lv_obj_remove_style_all(panel);
    lv_obj_clear_flag(panel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(panel, x, y);
    lv_obj_set_size(panel, width, height);
    lv_obj_set_style_border_width(panel, 1, 0);
    lv_obj_set_style_border_color(panel, COLOR_FG, 0);
    return panel;
}

lv_obj_t *ui_rule(lv_obj_t *parent, int y) {
    lv_obj_t *rule = lv_obj_create(parent);
    lv_obj_remove_style_all(rule);
    lv_obj_set_pos(rule, 0, y);
    lv_obj_set_size(rule, DISPLAY_WIDTH, 1);
    lv_obj_set_style_bg_color(rule, COLOR_FG, 0);
    lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
    return rule;
}

/* The console in an inverted box in the top left corner. */
lv_obj_t *ui_badge(lv_obj_t *parent, const char *text) {
    lv_obj_t *badge = ui_label_create_at(parent, 0, 0, text);
    lv_obj_add_style(badge, &style_inv, 0);
    lv_obj_set_size(badge, 27, 11);
    lv_obj_set_style_pad_top(badge, 2, 0);
    lv_obj_set_style_pad_left(badge, 2, 0);
    return badge;
}

void ui_label_invert(lv_obj_t *label, bool inverted) {
    lv_obj_remove_style(label, &style_inv, 0);
    if (inverted)
        lv_obj_add_style(label, &style_inv, 0);
}

/* An object drawn by a callback instead of one child per segment: the LVGL heap is small. */
static lv_obj_t *ui_drawn(lv_obj_t *parent, int x, int y, int width, int height, lv_event_cb_t draw) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, width, height);
    lv_obj_add_event_cb(obj, draw, LV_EVENT_DRAW_MAIN, NULL);
    return obj;
}

static void draw_box(lv_event_t *event, int x, int y, int width, int height, bool filled) {
    lv_area_t area;
    lv_obj_get_coords(lv_event_get_target(event), &area);
    area.x1 += x;
    area.y1 += y;
    area.x2 = area.x1 + width - 1;
    area.y2 = area.y1 + height - 1;
    lv_draw_rect_dsc_t dsc;
    lv_draw_rect_dsc_init(&dsc);
    dsc.bg_color = dsc.border_color = COLOR_FG;
    dsc.bg_opa = filled ? LV_OPA_COVER : LV_OPA_TRANSP;
    dsc.border_width = filled ? 0 : 1;
    lv_draw_rect(lv_event_get_draw_ctx(event), &dsc, &area);
}

/* One segment per channel, the current one thick. With many channels, a position on a line. */
static void draw_channels(lv_event_t *event) {
    const int bar = lv_obj_get_width(lv_event_get_target(event));
    int count = main_channel_count, index = LV_CLAMP(1, main_channel, count) - 1;
    if (count <= 1)
        return;
    if (count > 16) {
        draw_box(event, 0, 1, bar, 1, true);
        draw_box(event, (bar - 8) * index / (count - 1), 0, 8, 3, true);
        return;
    }
    for (int i = 0; i < count; ++i) {
        int x = bar * i / count, width = bar * (i + 1) / count - x - 2;
        draw_box(event, x, i == index ? 0 : 1, width, i == index ? 3 : 1, true);
    }
}

static int hold_percent = -1;

static void draw_hold(lv_event_t *event) {
    lv_obj_t *band = lv_event_get_target(event);
    const int width = lv_obj_get_width(band), height = lv_obj_get_height(band);
    if (hold_percent == 100)
        draw_box(event, 0, 0, width, height, true);
    else
        draw_box(event, 0, height - 3, width * hold_percent / 100, 3, true);
}

/* Replaces the whole bottom line while a button is held. The card changes when the button is released. */
static void update_hold(void) {
    int percent = wait_button_release ? -1 : input_hold_percent();
    if (percent == hold_percent)
        return;
    hold_percent = percent;
    if (percent < 0) {
        lv_obj_add_flag(main_hold, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(main_left_hint, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(main_menu_hint, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(main_right_hint, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_t *text = lv_obj_get_child(main_hold, 0);
    lv_label_set_text_static(text, percent == 100 ? "RELEASE" : "KEEP HOLDING");
    lv_obj_set_style_text_color(text, percent == 100 ? COLOR_BG : COLOR_FG, 0);
    lv_obj_add_flag(main_left_hint, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(main_menu_hint, LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(main_right_hint, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clear_flag(main_hold, LV_OBJ_FLAG_HIDDEN);
    lv_obj_invalidate(main_hold);
}

static void update_bar(void) {
    int progress = LV_CLAMP(0, current_progress, 100);
    if (progress == displayed_progress)
        return;
    displayed_progress = progress;
    lv_obj_set_width(g_progress_bar, PROGRESS_WIDTH * progress / 100);
    lv_label_set_text_fmt(g_progress_pct, "%d%%", progress);
    lv_label_set_text(g_progress_text, ps2_cardman_get_progress_text());
}

static void flush_cb(lv_disp_drv_t *disp_drv, const lv_area_t *area, lv_color_t *color_p) {
    if (have_oled) {
        oled_write_pixels(area->x1, area->y1, lv_area_get_width(area), lv_area_get_height(area), (const uint8_t *)color_p);
        if (lv_disp_flush_is_last(disp_drv))
            oled_show();
    }
    lv_disp_flush_ready(disp_drv);
}

static void keypad_read(lv_indev_drv_t *drv, lv_indev_data_t *data) {
    (void)drv;
    int pressed;

    data->state = LV_INDEV_STATE_RELEASED;
    if (usb_screen || wait_button_release) {
        input_flush();
        if (!usb_screen && !input_is_any_down()) wait_button_release = false;
        return;
    }
    if (!oled_is_powered_on())
        return;

    data->state = LV_INDEV_STATE_RELEASED;

    pressed = input_get_pressed();
    if (pressed) {
        data->state = LV_INDEV_STATE_PRESSED;
        data->key = (lv_key_t)pressed;
    }
}

static void create_nav(void) {
    static lv_style_t style_line;
    lv_style_init(&style_line);
    lv_style_set_line_width(&style_line, 1);
    lv_style_set_line_color(&style_line, COLOR_FG);

    g_navbar = lv_line_create(lv_layer_top());
    lv_obj_add_style(g_navbar, &style_line, 0);
}

static void gui_tick(void) {
    static uint64_t prev_time;
    static uint32_t delay = 0;

    if (!prev_time)
        prev_time = time_us_64();
    uint64_t now_time = time_us_64();
    uint32_t diff_ms = (uint32_t)((now_time - prev_time) / 1000);

    if (diff_ms > delay) {
        prev_time = now_time;
        lv_tick_inc(diff_ms);
        delay = lv_timer_handler();
        gui_menu_collect();
        gui_browser_collect();
    } else {
        // log(LOG_TRACE, "%s delay %u not reached\n", __func__, delay);
    }
}

static void reload_card_cb(int progress, bool done) {
    current_progress = progress;
    if (done) {
        ps2_cardman_set_progress_cb(NULL);
        input_flush();
        refresh_gui = true;
        if (ui_state != UI_STATE_SPLASH)
            ui_state = UI_STATE_MAIN;
    } else if (time_us_64() > GUI_SCREEN_IMAGE_TIMEOUT_US){
        ui_state = UI_STATE_SWITCHING;
    }
}

static void evt_scr_main(lv_event_t *event) {
    if (event->code == LV_EVENT_SCREEN_LOADED && event->current_target == scr_main) {
        bool tap_card = settings_get_tap_switches_card();
        lv_label_set_text_static(main_left_hint, tap_card ? "<Card" : "< Ch");
        lv_label_set_text_static(main_right_hint, tap_card ? "Card>" : "Ch >");
    } else if (event->code == LV_EVENT_KEY) {
        uint32_t key = lv_indev_get_key(lv_indev_get_act());
        log(LOG_INFO, "main screen got key %d\n", (int)key);
        if (key == INPUT_KEY_MENU) {
            log(LOG_INFO, "activate menu!\n");
            lv_scr_load(scr_menu);
            gui_menu_reset();
            lv_event_stop_bubbling(event);
            ui_state = UI_STATE_MENU;
        }
        if (key == INPUT_KEY_PREV || key == INPUT_KEY_NEXT || key == INPUT_KEY_BACK || key == INPUT_KEY_ENTER) {
            if (ui_state == UI_STATE_GAME_IMG) {
                ui_state = UI_STATE_MAIN;
            } else {
                if (event->current_target == scr_main && settings_get_tap_switches_card()) {
                    switch (key) {
                        case INPUT_KEY_PREV: key = INPUT_KEY_BACK; break;
                        case INPUT_KEY_NEXT: key = INPUT_KEY_ENTER; break;
                        case INPUT_KEY_BACK: key = INPUT_KEY_PREV; break;
                        case INPUT_KEY_ENTER: key = INPUT_KEY_NEXT; break;
                    }
                }
                if (settings_get_mode(true) == MODE_PS1) {
                    switch (key) {
                        case INPUT_KEY_PREV: ps1_mmce_prev_ch(true); break;
                        case INPUT_KEY_NEXT: ps1_mmce_next_ch(true); break;
                        case INPUT_KEY_BACK: ps1_mmce_prev_idx(true); break;
                        case INPUT_KEY_ENTER: ps1_mmce_next_idx(true); break;
                    }
                } else {
                    switch (key) {
                        case INPUT_KEY_PREV: ps2_mmceman_prev_ch(true); break;
                        case INPUT_KEY_NEXT: ps2_mmceman_next_ch(true); break;
                        case INPUT_KEY_BACK: ps2_mmceman_prev_idx(true); break;
                        case INPUT_KEY_ENTER: ps2_mmceman_next_idx(true); break;
                    }
                }
                ui_state = UI_STATE_MAIN;
            }

        }
        time_screen = time_us_64();
    }
}

static void evt_scr_menu(lv_event_t *event) {
    if (event->code == LV_EVENT_KEY) {
        uint32_t key = lv_indev_get_key(lv_indev_get_act());
        log(LOG_INFO, "menu screen got key %d\n", (int)key);
        if (key == INPUT_KEY_BACK || key == INPUT_KEY_MENU) {
            ui_state = UI_STATE_MAIN;
            lv_event_stop_bubbling(event);
        }
        time_screen = time_us_64();
    }
}

const char *gui_console_name(void) {
    if (settings_get_mode(true) != MODE_PS2)
        return "PS1";
    switch (settings_get_ps2_variant()) {
        case PS2_VARIANT_PROTO: return "PRO";
        case PS2_VARIANT_COH: return "COH";
        case PS2_VARIANT_SC2: return "SC2";
        default: return "PS2";
    }
}

static void update_main_status(void) {
    if (!main_status)
        return;

    int mode = settings_get_mode(true);
    lv_label_set_text_static(main_status, gui_console_name());

    uint32_t size = mode == MODE_PS2 ? ps2_cardman_get_card_size() : 128u * 1024;
    if (size >= PS2_CARD_SIZE_1G)
        lv_label_set_text_fmt(main_capacity, "%uGB", (unsigned)(size >> 30));
    else if (size >= PS2_CARD_SIZE_1M)
        lv_label_set_text_fmt(main_capacity, "%uMB", (unsigned)(size >> 20));
    else if (size)
        lv_label_set_text_fmt(main_capacity, "%uKB", (unsigned)(size >> 10));
    else
        lv_label_set_text_static(main_capacity, "--");

    lv_label_set_text_static(main_note, mode == MODE_PS2 && !ps2_magicgate ? "NO CIV" :
                                        settings_get_mca_enabled() ? "PS3 USB" : "");
}

/* On PS1 the icon of the first save stands at the left, and the text moves aside. */
static void update_main_icon(void) {
    static card_save_t save; /* too large for the stack */
    save.frames = 0;
    if (settings_get_mode(true) == MODE_PS1)
        card_saves_ps1(ps1_cardman_read_sector, 0, &save);
    gui_icon_set(&main_icon, save.frames ? save.icon[0] : NULL);

    const int x = save.frames ? 36 : 0;
    lv_obj_set_x(src_main_title_lbl, x);
    lv_obj_set_width(src_main_title_lbl, DISPLAY_WIDTH - x);
    lv_obj_set_x(main_channels, x);
    lv_obj_set_width(main_channels, DISPLAY_WIDTH - x);
    /* No room for both words next to the icon. */
    bool note = lv_label_get_text(main_note)[0] && x;
    lv_obj_set_x(main_channel_word, x);
    lv_obj_set_x(main_note, 36);
    if (note)
        lv_obj_add_flag(main_channel_word, LV_OBJ_FLAG_HIDDEN);
    else
        lv_obj_clear_flag(main_channel_word, LV_OBJ_FLAG_HIDDEN);
}

/* The title is the channel or game name; a card without one is its own title. */
static void update_main_card(int idx, int channel, bool boot, bool numbered, const char *folder, const char *name) {
    const char *card_folder = folder;
    char card[16];
    if (boot)
        folder = "Boot card";
    else if (numbered) {
        snprintf(card, sizeof(card), "Card %d", idx);
        folder = card;
    }
    lv_label_set_text(scr_main_idx_lbl, name[0] ? folder : "");
    lv_label_set_text(src_main_title_lbl, name[0] ? name : folder);

    main_channel = channel;
    main_channel_count = card_config_get_max_channels(card_folder, boot ? "BootCard" : card_folder);
    lv_label_set_text_fmt(scr_main_channel_lbl, "%02d/%02d", main_channel, main_channel_count);
    update_main_icon();
    lv_obj_invalidate(main_channels);
}

void gui_menu_open_cards(void) {
    gui_browser_open_cards();
    ui_state = UI_STATE_BROWSER;
}

void gui_menu_open_saves(void) {
    gui_browser_open_saves();
    ui_state = UI_STATE_BROWSER;
}

void gui_menu_select_mode(uint8_t mode) {
    settings_set_mode(mode);
    gui_request_refresh();
    if (mode == MODE_PS2) {
        keystore_init();
        update_main_status();
    }
}

void gui_menu_select_variant(int variant) {
    ps2_cardman_set_variant(variant);
    update_main_status();
    gui_request_refresh();
}

const char *gui_menu_deploy_civ(void) {
    int result = keystore_deploy();
    refresh_gui = true;
    return result == 0 ? "Success!" : keystore_error(result);
}

void gui_menu_start_usb_storage(void) {
    if (settings_get_usb_mode(true) == USB_MODE_MASS)
        return;
    settings_set_usb_mode(USB_MODE_MASS);
    gui_usb_storage(true);
}

void gui_mca_mode_changed(void) {
    gui_menu_refresh_usb();
    update_main_status();
    gui_request_refresh();
}

static void create_main_screen(void) {
    scr_main = ui_scr_create();
    lv_obj_add_event_cb(scr_main, evt_scr_main, LV_EVENT_ALL, NULL);

    lv_anim_init(&main_scroll_animation);
    lv_anim_set_delay(&main_scroll_animation, 1000);
    lv_style_init(&main_scroll_style);
    lv_style_set_anim(&main_scroll_style, &main_scroll_animation);

    /* Header: console, card or game ID, capacity. */
    main_status = ui_badge(scr_main, "");
    scr_main_idx_lbl = ui_label_create_at(scr_main, 29, 2, "");
    lv_label_set_long_mode(scr_main_idx_lbl, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_width(scr_main_idx_lbl, 80);
    lv_obj_add_style(scr_main_idx_lbl, &main_scroll_style, 0);
    main_capacity = ui_label_create(scr_main, "");
    lv_obj_set_style_text_font(main_capacity, &gui_tiny_font, 0);
    lv_obj_align(main_capacity, LV_ALIGN_TOP_RIGHT, 1, 3);
    ui_rule(scr_main, 11);

    src_main_title_lbl = ui_label_create_at(scr_main, 0, 14, "");
    lv_obj_set_style_text_font(src_main_title_lbl, &gui_tall_font, 0);
    lv_label_set_long_mode(src_main_title_lbl, LV_LABEL_LONG_SCROLL_CIRCULAR);
    lv_obj_set_width(src_main_title_lbl, DISPLAY_WIDTH);
    lv_obj_add_style(src_main_title_lbl, &main_scroll_style, 0);

    main_channel_word = ui_label_create_at(scr_main, 0, 35, "CHANNEL");
    lv_obj_set_style_text_font(main_channel_word, &gui_tiny_font, 0);
    gui_icon_create(&main_icon, scr_main, 0, 14);
    main_note = ui_label_create_at(scr_main, 36, 35, "");
    lv_obj_set_style_text_font(main_note, &gui_tiny_font, 0);
    scr_main_channel_lbl = ui_label_create(scr_main, "");
    lv_obj_align(scr_main_channel_lbl, LV_ALIGN_TOP_RIGHT, 0, 33);
    main_channels = ui_drawn(scr_main, 0, 43, DISPLAY_WIDTH, 3, draw_channels);
    update_main_status();

    ui_rule(scr_main, 49);
    main_left_hint = ui_label_create_at(scr_main, 0, 54, "< Ch");
    main_menu_hint = ui_label_create_at(scr_main, 48, 54, "Menu");
    main_right_hint = ui_label_create(scr_main, "Ch >");
    lv_obj_align(main_right_hint, LV_ALIGN_TOP_RIGHT, 0, 54);

    main_hold = ui_drawn(scr_main, 0, 51, DISPLAY_WIDTH, 13, draw_hold);
    lv_obj_align(ui_label_create(main_hold, ""), LV_ALIGN_TOP_MID, 0, 1);
    lv_obj_add_flag(main_hold, LV_OBJ_FLAG_HIDDEN);

    g_write_indicator = lv_obj_create(scr_main);
    lv_obj_remove_style_all(g_write_indicator);
    lv_obj_set_pos(g_write_indicator, 76, 35);
    lv_obj_set_size(g_write_indicator, 5, 5);
    lv_obj_set_style_bg_color(g_write_indicator, COLOR_FG, 0);
    lv_obj_set_style_bg_opa(g_write_indicator, LV_OPA_COVER, 0);
    lv_obj_add_flag(g_write_indicator, LV_OBJ_FLAG_HIDDEN);
}

/* A hold puts the normal card in the slot while the console has not read anything yet.
 * Short presses do nothing then: they would change the card in the middle of the boot. */
static void evt_scr_boot(lv_event_t *event) {
    if (event->code != LV_EVENT_KEY)
        return;
    uint32_t key = lv_indev_get_key(lv_indev_get_act());
    if (key == INPUT_KEY_MENU) {
        evt_scr_main(event);
        return;
    }
    bool ended = boot_status.view == OPENGATE_VIEW_DONE || boot_status.view == OPENGATE_VIEW_FAILED;
    if (ended || key == INPUT_KEY_BACK || key == INPUT_KEY_ENTER) {
        if (!ps2_cardman_opengate_skip() && ended)
            opengate_builtin_cancel();
    }
    time_screen = time_us_64();
}

static void draw_boot_bar(lv_event_t *event) {
    draw_box(event, 0, 0, DISPLAY_WIDTH, 9, false);
    draw_box(event, 2, 2, (DISPLAY_WIDTH - 4) * boot_status.percent / 100, 5, true);
}

static void create_boot_screen(void) {
    scr_boot = ui_scr_create();
    lv_obj_add_event_cb(scr_boot, evt_scr_boot, LV_EVENT_ALL, NULL);
    ui_badge(scr_boot, "PS2");
    ui_label_create_at(scr_boot, 32, 2, "ReNavi");
    ui_rule(scr_boot, 11);
    boot_title = ui_label_create_at(scr_boot, 0, 15, "");
    lv_obj_set_style_text_font(boot_title, &gui_tall_font, 0);
    boot_percent = ui_label_create(scr_boot, "");
    lv_obj_set_style_text_font(boot_percent, &gui_tall_font, 0);
    lv_obj_align(boot_percent, LV_ALIGN_TOP_RIGHT, 0, 15);
    boot_detail = ui_label_create_at(scr_boot, 0, 37, "");
    boot_bar = ui_drawn(scr_boot, 0, 36, DISPLAY_WIDTH, 9, draw_boot_bar);
    ui_rule(scr_boot, 49);
    boot_hint = ui_label_create_at(scr_boot, 0, 54, "");
}

/* Redraws only on a change: drawing takes time on the core that reads the SD card. */
static void update_boot_screen(void) {
    static opengate_view_t shown;
    opengate_status_t status;
    opengate_builtin_status(&status);
    if (status.view == shown && status.percent == boot_status.percent && status.detail == boot_status.detail)
        return;
    boot_status = status;
    shown = status.view;
    if (shown == OPENGATE_VIEW_NONE)
        return;

    static const char *const titles[] = {
        [OPENGATE_VIEW_WAIT] = "Waiting",
        [OPENGATE_VIEW_LOADING] = "Loading",
        [OPENGATE_VIEW_DONE] = "Started",
        [OPENGATE_VIEW_FAILED] = "Not started",
    };
    bool loading = shown == OPENGATE_VIEW_LOADING;
    lv_label_set_text_static(boot_title, titles[shown]);
    lv_label_set_text(boot_hint, shown == OPENGATE_VIEW_WAIT ? "Hold:normal card" : status.hint);
    if (shown == OPENGATE_VIEW_DONE)
        lv_label_set_text_fmt(boot_detail, "in %u.%u s", status.tenths / 10, status.tenths % 10);
    else
        lv_label_set_text(boot_detail, shown == OPENGATE_VIEW_WAIT ? "for the PS2" : status.detail);
    if (loading) {
        lv_label_set_text_fmt(boot_percent, "%d%%", status.percent);
        lv_obj_clear_flag(boot_bar, LV_OBJ_FLAG_HIDDEN);
        lv_obj_invalidate(boot_bar);
    } else {
        lv_label_set_text_static(boot_percent, "");
        lv_obj_add_flag(boot_bar, LV_OBJ_FLAG_HIDDEN);
    }
    oled_update_last_action_time();
}

/* The boot screen takes the place of the main screen while there is something to show. */
static lv_obj_t *main_or_boot_screen(void) {
    if (settings_get_mode(true) == MODE_PS2)
        update_boot_screen();
    else
        boot_status.view = OPENGATE_VIEW_NONE;
    return boot_status.view == OPENGATE_VIEW_NONE ? scr_main : scr_boot;
}

static void create_cardswitch_screen(void) {
    scr_card_switch = ui_scr_create();
    ui_band(scr_card_switch, 0, "Loading card");

    g_progress_pct = ui_label_create_at(scr_card_switch, 4, 15, "0%");
    lv_obj_set_style_text_font(g_progress_pct, &number_font, 0);

    ui_panel(scr_card_switch, 3, 36, DISPLAY_WIDTH - 6, 11);
    g_progress_bar = lv_obj_create(scr_card_switch);
    lv_obj_remove_style_all(g_progress_bar);
    lv_obj_set_pos(g_progress_bar, 5, 38);
    lv_obj_set_size(g_progress_bar, 0, 7);
    lv_obj_set_style_bg_color(g_progress_bar, COLOR_FG, 0);
    lv_obj_set_style_bg_opa(g_progress_bar, LV_OPA_COVER, 0);

    g_progress_text = ui_label_create_at(scr_card_switch, 4, 51, "");
}

/* Tiny text on a background box so it stays readable over any splash image. */
static void splash_tag_create(lv_obj_t *parent, const char *text, lv_align_t align) {
    lv_obj_t *label = ui_label_create(parent, text);
    lv_obj_set_style_text_font(label, &gui_tiny_font, 0);
    lv_obj_set_style_text_color(label, COLOR_FG, 0);
    lv_obj_set_style_bg_color(label, COLOR_BG, 0);
    lv_obj_set_style_bg_opa(label, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_left(label, 1, 0);
    lv_obj_set_style_pad_ver(label, 1, 0);
    lv_obj_align(label, align, 0, -1);
}

static void create_splash(void) {
    // Create the splash screen object
    scr_splash = ui_scr_create();

    // Create an lv_img_dsc_t for the buffer
    static const lv_img_dsc_t splash_img_dsc = {
        .header.always_zero = 0,
        .header.w = 128,
        .header.h = 64,
        .data_size =  sizeof(splash_img),
        .header.cf = LV_IMG_CF_INDEXED_1BIT,
        .data = splash_img,
    };

    // Add the image to the splash screen
    splash_image = lv_img_create(scr_splash);
    lv_img_set_src(splash_image, &splash_img_dsc);
    lv_obj_center(splash_image);

    lv_obj_add_event_cb(scr_splash, evt_scr_main, LV_EVENT_ALL, NULL);

    /* Build info drawn over the boot splash only: the version in the bottom right
     * (nightly builds add the commit; left out on a custom splash image) and a "D"
     * in the bottom left for debug builds. */
    splash_version = lv_obj_create(scr_splash);
    lv_obj_remove_style_all(splash_version);
    lv_obj_set_size(splash_version, LV_PCT(100), LV_PCT(100));
    lv_obj_clear_flag(splash_version, LV_OBJ_FLAG_SCROLLABLE);

    static char version[48];
    if (strcmp(sd2psx_version, "nightly") == 0 || strcmp(sd2psx_version, "None") == 0)
        snprintf(version, sizeof(version), "%s %s", sd2psx_version, sd2psx_commit);
    else
        snprintf(version, sizeof(version), "%s", sd2psx_version);
    if (!custom_boot_splash_available)
        splash_tag_create(splash_version, version, LV_ALIGN_BOTTOM_RIGHT);
#ifdef DEBUG_USB_UART
    splash_tag_create(splash_version, "D", LV_ALIGN_BOTTOM_LEFT);
#endif
}

/* The splash screen is reused for game images and USB storage; drop the build info once
 * the boot splash is over. */
static void remove_splash_version(void) {
    if (splash_version) {
        lv_obj_del(splash_version);
        splash_version = NULL;
    }
}

void gui_usb_storage(bool enabled) {
    if (usb_screen == enabled)
        return;
    usb_screen = enabled;
    input_flush();
    if (enabled) {
        remove_splash_version();
        usb_nav_hidden = lv_obj_has_flag(g_navbar, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(g_navbar, LV_OBJ_FLAG_HIDDEN);
        splash_load_usb();
        lv_img_cache_invalidate_src(lv_img_get_src(splash_image));
        lv_obj_invalidate(splash_image);
        lv_scr_load(scr_splash);
        oled_update_last_action_time();
        lv_refr_now(NULL);
    } else {
        if (!usb_nav_hidden) lv_obj_clear_flag(g_navbar, LV_OBJ_FLAG_HIDDEN);
        wait_button_release = true;
        ui_state = UI_STATE_MAIN;
        refresh_gui = true;
        ui_goto_screen(scr_main);
    }
}

static void create_ui(void) {
    lv_style_init(&style_inv);
    lv_style_set_bg_opa(&style_inv, LV_OPA_COVER);
    lv_style_set_bg_color(&style_inv, COLOR_FG);
    lv_style_set_border_color(&style_inv, COLOR_BG);
    lv_style_set_line_color(&style_inv, COLOR_BG);
    lv_style_set_arc_color(&style_inv, COLOR_BG);
    lv_style_set_text_color(&style_inv, COLOR_BG);
    lv_style_set_outline_color(&style_inv, COLOR_BG);

    create_nav();
    create_main_screen();
    create_boot_screen();
    scr_menu = ui_scr_create();
    lv_obj_add_event_cb(scr_menu, evt_scr_menu, LV_EVENT_ALL, NULL);
    gui_menu_create(scr_menu);
    create_cardswitch_screen();
    create_splash();

    /* start at the main screen */
    ui_state = UI_STATE_SPLASH;
    ui_goto_screen(scr_splash);
}

static void update_activity(void) {
    static uint64_t last_update = 0U;
    static bool write_occured = false;
    static bool visible = false;
    uint64_t time = time_us_64();
    if (ps1_mc_data_interface_write_occured() || ps2_mc_data_interface_write_occured()) {
        write_occured = true;
        oled_update_last_action_time();
    }
    if ((time - last_update) > 200 * 1000) {
        if (write_occured) {
            if (!visible) {
                lv_obj_clear_flag(g_write_indicator, LV_OBJ_FLAG_HIDDEN);
                visible = true;
            }
            last_update = time;
        } else if (visible) {
            lv_obj_add_flag(g_write_indicator, LV_OBJ_FLAG_HIDDEN);
            refresh_gui |= settings_get_mode(true) == MODE_PS1; /* the first save may be new */
            last_update = time;
            visible = false;
        }
        write_occured = false;
    }
}

void gui_init(void) {
    if (!lv_is_initialized()) {
        have_oled = oled_init();
        if (settings_get_display_flipped())
            input_flip();
        /* Buttons held at start-up skip OpenGate, they do not open the menu. */
        wait_button_release = input_is_any_down();

        lv_init();

        log(LOG_INFO, "lv_init done \n");

        static lv_disp_draw_buf_t disp_buf;
        /* Sixteen rows at a time. The OLED driver retains the complete 1-bit frame. */
        _Static_assert(sizeof(lv_color_t) == 1, "The OLED flush uses 8-bit LVGL pixels");
        static lv_color_t draw_buf[DISPLAY_WIDTH * 16];
        lv_disp_draw_buf_init(&disp_buf, draw_buf, NULL, ARRAY_SIZE(draw_buf));

        static lv_disp_drv_t disp_drv;
        lv_disp_drv_init(&disp_drv);
        disp_drv.draw_buf = &disp_buf;
        disp_drv.flush_cb = flush_cb;
        disp_drv.hor_res = DISPLAY_WIDTH;
        disp_drv.ver_res = DISPLAY_HEIGHT;

        lv_disp_t *disp;
        disp = lv_disp_drv_register(&disp_drv);

        static lv_indev_drv_t indev_drv;
        lv_indev_drv_init(&indev_drv);
        indev_drv.type = LV_INDEV_TYPE_KEYPAD;
        indev_drv.read_cb = keypad_read;

        lv_indev_t *indev = lv_indev_drv_register(&indev_drv);
        lv_group_t *g = lv_group_create();
        lv_group_set_default(g);
        lv_indev_set_group(indev, g);

        lv_theme_t *th = ui_theme_mono_init(disp, 1, LV_FONT_DEFAULT);
        lv_disp_set_theme(disp, th);

        /* Load the splash image first: the splash screen depends on whether it is custom. */
        splash_init();
        create_ui();

        refresh_gui = false;
        installing_exploit = false;
        ui_state = UI_STATE_SPLASH;
    } else {
        refresh_gui = true;
    }
}

void gui_request_refresh(void) {
    refresh_gui = true;
    oled_update_last_action_time();
}

void gui_do_ps1_card_switch(void) {
    log(LOG_INFO, "switching the card now!\n");
    /* OpenGate: the labels are compared with the values from the last time this mode was
     * shown, so coming back to the same PS1 card would leave the PS2 card name. */
    refresh_gui = true;

    if (ui_state != UI_STATE_SPLASH) {
        ui_state = UI_STATE_MAIN;
    }
    time_screen = time_us_64();
    oled_update_last_action_time();
}

void gui_do_ps2_card_switch(void) {
    current_progress = 0;
    displayed_progress = -1;
    refresh_gui = true; /* OpenGate: see gui_do_ps1_card_switch() */

    oled_update_last_action_time();

    ps2_cardman_set_progress_cb(reload_card_cb);

    if (ui_state != UI_STATE_SPLASH) {
        ui_state = UI_STATE_SWITCHING;
    }
}

void gui_task(void) {
    if (usb_screen) {
        input_flush();
        oled_update_last_action_time();
        gui_tick();
        return;
    }
    if (ui_state != UI_STATE_SPLASH)
        remove_splash_version();
    update_hold();
    if (lv_scr_act() == scr_main)
        lv_obj_add_flag(g_navbar, LV_OBJ_FLAG_HIDDEN);
    else if (!wait_button_release)
        input_update_display(g_navbar);
    update_activity();

    char card_name[127];
    const char *folder_name = NULL;

    if (time_us_64() > GUI_SCREEN_IMAGE_TIMEOUT_US) {
        switch (ui_state) {
            case UI_STATE_GAME_IMG:
                ui_goto_screen(scr_splash);
                break;
            case UI_STATE_SPLASH:
                // After initial splash time - move to main screen
                ui_state = UI_STATE_MAIN;
                __attribute__((fallthrough));
            case UI_STATE_MAIN:
                ui_goto_screen(main_or_boot_screen());
                break;
            case UI_STATE_SWITCHING:
                ui_goto_screen(scr_card_switch);
                update_bar();
                oled_update_last_action_time();
                break;
            case UI_STATE_MENU:
                ui_goto_screen(scr_menu);
                break;
            case UI_STATE_BROWSER:
                if (gui_browser_screen()) {
                    gui_browser_task();
                    ui_goto_screen(gui_browser_screen());
                } else {
                    ui_state = UI_STATE_MAIN;
                }
                break;
            default:
                break;
        }
    }

    if (ui_state == UI_STATE_MAIN) {

        if (settings_get_mode(true) == MODE_PS1) {
            static int displayed_card_idx = -1;
            static int displayed_card_channel = -1;
            static ps1_cardman_state_t cardman_state = PS1_CM_STATE_NORMAL;
            static char card_channel_s[8];


            if (displayed_card_idx != ps1_cardman_get_idx() || displayed_card_channel != ps1_cardman_get_channel() || cardman_state != ps1_cardman_get_state() ||
                refresh_gui) {
                update_main_status();
                displayed_card_idx = ps1_cardman_get_idx();
                displayed_card_channel = ps1_cardman_get_channel();
                folder_name = ps1_cardman_get_folder_name();
                cardman_state = ps1_cardman_get_state();
                memset(card_name, 0, sizeof(card_name));

                snprintf(card_channel_s, sizeof(card_channel_s), "%d", displayed_card_channel);

                card_config_read_channel_name(folder_name,
                                                cardman_state == PS1_CM_STATE_BOOT ? "BootCard" : folder_name,
                                                card_channel_s,
                                                card_name,
                                                sizeof(card_name));
                if (!card_name[0] && cardman_state == PS1_CM_STATE_GAMEID) {
                    game_db_get_current_name(card_name);
                }
                if (!card_name[0] && cardman_state == PS1_CM_STATE_NAMED) {
                    game_db_get_game_name(folder_name, card_name);
                }

                update_main_card(displayed_card_idx, displayed_card_channel, cardman_state == PS1_CM_STATE_BOOT,
                                 cardman_state == PS1_CM_STATE_NORMAL, folder_name, card_name);
                splash_update_current(folder_name, cardman_state == PS1_CM_STATE_BOOT ? "BootCard" : folder_name, ps1_cardman_get_channel());
                // Make sure to go back to main screen here in case we were on the splash screen due to a game image being shown, otherwise the screen won't update until the next timeout
                time_screen = time_us_64();
            }

            refresh_gui = false;
        } else if (settings_get_mode(true) == MODE_PS2){
            static int displayed_card_idx = -1;
            static int displayed_card_channel = -1;
            static ps2_cardman_state_t cardman_state = PS2_CM_STATE_NORMAL;
            static char card_channel_s[8];


            if (displayed_card_idx != ps2_cardman_get_idx() || displayed_card_channel != ps2_cardman_get_channel() || cardman_state != ps2_cardman_get_state() ||
                refresh_gui) {
                displayed_card_idx = ps2_cardman_get_idx();
                displayed_card_channel = ps2_cardman_get_channel();
                folder_name = ps2_cardman_get_folder_name();
                cardman_state = ps2_cardman_get_state();
                update_main_status();
                memset(card_name, 0, sizeof(card_name));

                snprintf(card_channel_s, sizeof(card_channel_s), "%d", displayed_card_channel);

                card_config_read_channel_name(folder_name,
                                                cardman_state == PS2_CM_STATE_BOOT ? "BootCard" : folder_name,
                                                card_channel_s,
                                                card_name,
                                                sizeof(card_name));
                if (!card_name[0] && cardman_state == PS2_CM_STATE_GAMEID) {
                    game_db_get_current_name(card_name);
                }
                if (!card_name[0] && cardman_state == PS2_CM_STATE_NAMED) {
                    game_db_get_game_name(folder_name, card_name);
                }

                update_main_card(displayed_card_idx, displayed_card_channel, cardman_state == PS2_CM_STATE_BOOT,
                                 cardman_state == PS2_CM_STATE_NORMAL, folder_name, card_name);
                splash_update_current(folder_name, cardman_state == PS2_CM_STATE_BOOT ? "BootCard" : folder_name, ps2_cardman_get_channel());

                refresh_gui = false;
            }
        }
    }
    if (splash_game_image_available
        && (ui_state == UI_STATE_MAIN)
        && boot_status.view == OPENGATE_VIEW_NONE
        && (time_us_64() - time_screen > GUI_SCREEN_IMAGE_TIMEOUT_US)) {
            ui_state = UI_STATE_GAME_IMG;
    }

    gui_tick();
}
