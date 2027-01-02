/* Host stand-ins for the hardware, storage and card manager APIs the GUI calls. */
#include <stdio.h>
#include <string.h>

#include "sim.h"
#include "settings.h"
#include "input.h"
#include "sd.h"
#include "card_folders.h"
#include "ps1/ps1_cardman.h"
#include "ps2/ps2_cardman.h"

sim_state_t sim;
uint64_t sim_clock_us;
uint8_t sim_fb[64][128];

uint64_t time_us_64(void) { return sim_clock_us; }

/* Display */
int oled_init(void) { return 1; }
void oled_write_pixels(int x, int y, int w, int h, const uint8_t *pixels) {
    for (int j = 0; j < h; ++j)
        for (int i = 0; i < w; ++i)
            sim_fb[y + j][x + i] = pixels[j * w + i] ? 1 : 0;
}
void oled_show(void) {}
void oled_flip(bool flip) { (void)flip; }
bool oled_is_powered_on(void) { return true; }
void oled_set_contrast(uint8_t v) { (void)v; }
void oled_update_last_action_time(void) {}

/* Buttons: one queued key per read, then a release. */
static int key_queue[16], key_head, key_tail;
void sim_push_key(int key) { key_queue[key_tail++ % 16] = key; }
int input_get_pressed(void) { return key_head == key_tail ? 0 : key_queue[key_head++ % 16]; }
int input_is_any_down(void) { return 0; }
void input_flush(void) {}
void input_flip(void) {}
int input_hold_percent(void) { return sim.hold; }
void input_update_display(lv_obj_t *line) { lv_obj_add_flag(line, LV_OBJ_FLAG_HIDDEN); }

/* Settings */
int settings_get_mode(bool current) { (void)current; return sim.mode; }
void settings_set_mode(int mode) { if (mode == MODE_PS1 || mode == MODE_PS2) sim.mode = mode; }
bool settings_get_mca_enabled(void) { return sim.mca; }
int settings_get_usb_mode(bool current) { (void)current; return sim.mca ? USB_MODE_MCA : USB_MODE_UART; }
void settings_set_usb_mode(int mode) { if (mode != USB_MODE_MASS) sim.mca = mode == USB_MODE_MCA; }
bool settings_get_tap_switches_card(void) { return sim.tap_switches_card; }
void settings_set_tap_switches_card(bool enabled) { sim.tap_switches_card = enabled; }
int settings_get_ps2_variant(void) { return sim.variant; }
uint8_t settings_get_ps2_cardsize(void) { return sim.cardsize_mb; }
void settings_set_ps2_cardsize(uint8_t size) { sim.cardsize_mb = size; }
uint8_t settings_get_display_contrast(void) { return sim.contrast; }
void settings_set_display_contrast(uint8_t v) { sim.contrast = v; }
uint8_t settings_get_display_timeout(void) { return sim.display_timeout; }
void settings_set_display_timeout(uint8_t v) { sim.display_timeout = v; }
uint8_t settings_get_display_dim_timeout(void) { return sim.dim_timeout; }
void settings_set_display_dim_timeout(uint8_t v) { sim.dim_timeout = v; }
bool settings_get_display_flipped(void) { return sim.flipped; }
void settings_set_display_flipped(bool v) { sim.flipped = v; }
bool settings_get_ps1_autoboot(void) { return sim.ps1_autoboot; }
void settings_set_ps1_autoboot(bool v) { sim.ps1_autoboot = v; }
bool settings_get_ps1_game_id(void) { return sim.ps1_game_id; }
void settings_set_ps1_game_id(bool v) { sim.ps1_game_id = v; }
bool settings_get_ps1_controllercombo(void) { return sim.ps1_combos; }
void settings_set_ps1_controllercombo(bool v) { sim.ps1_combos = v; }
bool settings_get_ps2_autoboot(void) { return sim.ps2_autoboot; }
void settings_set_ps2_autoboot(bool v) { sim.ps2_autoboot = v; }
bool settings_get_ps2_opengate(void) { return true; }
void settings_set_ps2_opengate(bool v) { (void)v; }
bool settings_get_ps2_game_id(void) { return sim.ps2_game_id; }
void settings_set_ps2_game_id(bool v) { sim.ps2_game_id = v; }

/* Card managers */
int ps2_magicgate;
uint32_t ps2_cardman_get_card_size(void) { return sim.card_size; }
int ps2_cardman_get_idx(void) { return sim.card_idx; }
int ps2_cardman_get_channel(void) { return sim.channel; }
const char *ps2_cardman_get_folder_name(void) { return sim.folder; }
ps2_cardman_state_t ps2_cardman_get_state(void) { return (ps2_cardman_state_t)sim.card_state; }
char *ps2_cardman_get_progress_text(void) { static char t[] = "Rd 1843.20 kB/s"; return t; }
void ps2_cardman_set_progress_cb(cardman_cb_t func) { (void)func; }
void ps2_cardman_set_variant(int variant) { sim.variant = variant; }
bool ps2_mc_data_interface_write_occured(void) { return false; }
void ps2_mmceman_next_ch(bool d) { (void)d; }
void ps2_mmceman_prev_ch(bool d) { (void)d; }
void ps2_mmceman_next_idx(bool d) { (void)d; }
void ps2_mmceman_prev_idx(bool d) { (void)d; }
int ps1_cardman_get_idx(void) { return sim.card_idx; }
int ps1_cardman_get_channel(void) { return sim.channel; }
const char *ps1_cardman_get_folder_name(void) { return sim.folder; }
ps1_cardman_state_t ps1_cardman_get_state(void) { return (ps1_cardman_state_t)sim.card_state; }
bool ps1_mc_data_interface_write_occured(void) { return false; }
void ps1_mmce_next_ch(bool d) { (void)d; }
void ps1_mmce_prev_ch(bool d) { (void)d; }
void ps1_mmce_next_idx(bool d) { (void)d; }
void ps1_mmce_prev_idx(bool d) { (void)d; }

/* Names and images */
void card_config_read_channel_name(const char *folder, const char *base, const char *channel, char *name,
                                   size_t max) {
    (void)folder; (void)base; (void)channel;
    bool current = !folder || (sim.folder && strcmp(folder, sim.folder) == 0);
    if (current) snprintf(name, max, "%s", sim.title ? sim.title : "");
}
void game_db_get_current_name(char *const name) { strcpy(name, sim.title ? sim.title : ""); }
void game_db_get_game_name(const char *id, char *name) {
    if (strcmp(id, "SLUS-20062") == 0) strcpy(name, "Example Game");
    else if (strcmp(id, "SCES-51719") == 0) strcpy(name, "Another Game With A Long Title");
}

uint8_t card_config_get_max_channels(const char *folder, const char *base) { (void)folder; (void)base; return sim.channels; }

/* Cards on the SD card and their contents */
card_folder_kind_t card_folder_kind(const char *name) {
    return strcmp(name, "BOOT") == 0 ? CARD_FOLDER_BOOT : strncmp(name, "Card", 4) == 0 ? CARD_FOLDER_NUMBERED : CARD_FOLDER_NAMED;
}
void for_each_card_folder(const char *dir, bool (*visit)(const char *, void *), void *arg) {
    static const char *const names[] = {"SLUS-20062", "Card2", "BOOT", "SCES-51719", "Card1", "Demo saves"};
    (void)dir;
    for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); ++i)
        if (!visit(names[i], arg)) break;
}
static int read_card(int sector, void *buf, int size) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", sim.cards_dir, size == 128 ? "ps1.mcd" : "ps2.mcd");
    FILE *f = fopen(path, "rb");
    int ok = f && !fseek(f, (long)sector * size, SEEK_SET) && fread(buf, 1, size, f) == (size_t)size;
    if (f) fclose(f);
    return ok ? 0 : -1;
}
int ps1_cardman_read_sector(int sector, void *buf) { return sim.no_saves ? -1 : read_card(sector, buf, 128); }
int ps2_cardman_read_sector(int sector, void *buf) { return read_card(sector, buf, 512); }
const char *ps1_cardman_get_home(void) { return ""; }
const char *ps2_cardman_get_home(void) { return ""; }
bool ps2_cardman_builtin_active(void) { return false; }
bool ps2_cardman_is_idle(void) { return true; }
void ps1_mmce_set_folder(const char *name) { sim.folder = name; }
void ps2_mmceman_set_folder(const char *name) { static char folder[32]; snprintf(folder, sizeof(folder), "%s", name); sim.folder = folder; }
uint8_t settings_get_ps1_maxcardidx(void) { return 0; }
uint8_t settings_get_ps2_maxcardidx(void) { return 0; }

/* OpenGate */
void opengate_builtin_status(opengate_status_t *status) { *status = sim.boot; }
void opengate_builtin_cancel(void) { sim.boot.view = OPENGATE_VIEW_NONE; }
bool ps2_cardman_opengate_skip(void) { return false; }

#include "splash_data.inc" /* generated from src/splash.c by render.sh */
uint8_t splash_img[sizeof(default_splash)];
bool splash_game_image_available;
bool custom_boot_splash_available; /* screenshots show the default splash */
void splash_init(void) { memcpy(splash_img, default_splash, sizeof(splash_img)); }
void splash_load_usb(void) { memcpy(splash_img, usb_splash, sizeof(splash_img)); }
bool splash_reset_default(void) {
    bool was_custom = custom_boot_splash_available;
    custom_boot_splash_available = false;
    return was_custom;
}
void splash_update_current(const char *f, const char *b, int c) { (void)f; (void)b; (void)c; }

/* CIV and SD card */
void keystore_init(void) {}
int keystore_deploy(void) { return sim.civ_result; }
char *keystore_error(int rc) { (void)rc; return "civ.bin not\nfound"; }
sd_cid_t sd_get_CID(void) {
    sd_cid_t cid = {0};
    cid.mid = 0x0003;
    cid.oid[0] = 'S';
    cid.oid[1] = 'D';
    cid.mdt_month = 6;
    cid.mdt_year_high = 0;
    cid.mdt_year_low = 24;
    return cid;
}

#ifndef SIM_VERSION
#define SIM_VERSION "1.0.0"
#endif
const char *sd2psx_version = SIM_VERSION;
const char *sd2psx_commit = "d25b5c2";
const char *sd2psx_branch = "main";
const char *sd2psx_variant = "SD2PSX";
