#pragma once
/* Reads the saves on the emulated card for the display: titles of PS1 and PS2 saves and PS1 icons. */

#include <stdbool.h>
#include <stdint.h>

#define SAVE_ICON_SIZE 32 /* 16x16 doubled, so four dots stand for the brightness of one pixel */
#define SAVE_ICON_FRAMES 3

typedef struct {
    char title[65]; /* printable ASCII */
    char name[33];  /* product code and file name, or the PS2 folder */
    uint32_t size;  /* PS1: blocks, PS2: KB */
    uint8_t frames; /* icon frames, 0 without an icon */
    uint8_t icon[SAVE_ICON_FRAMES][SAVE_ICON_SIZE * SAVE_ICON_SIZE / 8]; /* 1 bit, left pixel in bit 7 */
} card_save_t;

/* Reads one sector, 128 bytes on PS1 and 512 on PS2. Returns 0 on success. */
typedef int (*card_read_t)(int sector, void *buf);

/* Returns the number of saves and fills `save` with number `index` if there is one; -1 if the card
 * is not formatted or cannot be read. Uses static buffers: one caller at a time. */
int card_saves_ps1(card_read_t read, int index, card_save_t *save);
int card_saves_ps2(card_read_t read, int index, card_save_t *save);
