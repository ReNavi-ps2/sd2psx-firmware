#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "card_saves.h"

static FILE *card;
static int sector_size, reads;
static int read_sector(int sector, void *buf) {
    ++reads;
    return fseek(card, (long)sector * sector_size, SEEK_SET) || fread(buf, 1, sector_size, card) != (size_t)sector_size;
}
static void open_card(const char *dir, const char *name, int size) {
    char path[512];
    snprintf(path, sizeof(path), "%s/%s", dir, name);
    if (card) fclose(card);
    card = fopen(path, "rb");
    assert(card);
    sector_size = size;
}
static void expect(int (*list)(card_read_t, int, card_save_t *), int index, int count, const char *title, unsigned size, int frames) {
    static card_save_t save;
    memset(&save, 0xee, sizeof(save));
    reads = 0;
    int n = list(read_sector, index, &save);
    printf("%d/%d '%s' '%s' %u, %d frames, %d reads\n", index + 1, n, save.title, save.name, (unsigned)save.size, save.frames, reads);
    assert(n == count && strcmp(save.title, title) == 0 && save.size == size && save.frames == frames);
}

int main(int argc, char **argv) {
    assert(argc == 2);
    card_save_t save;
    open_card(argv[1], "ps1.mcd", 128);
    expect(card_saves_ps1, 0, 3, "FF7/SAVE01/01:47", 1, 1);
    expect(card_saves_ps1, 1, 3, "METAL GEAR SOLID", 2, 3);
    expect(card_saves_ps1, 2, 3, "BISLPS-00001KANA", 1, 2);
    assert(card_saves_ps1(read_sector, 3, &save) == 3);
    open_card(argv[1], "empty.mcd", 128);
    assert(card_saves_ps1(read_sector, 0, &save) == 0);
    open_card(argv[1], "ps2.mcd", 512);
    expect(card_saves_ps2, 0, 3, "Your System Configuration", 5, 0);
    expect(card_saves_ps2, 1, 3, "Gran Turismo 4 Game data", 294, 0);
    expect(card_saves_ps2, 2, 3, "BOOT", 5, 0);
    open_card(argv[1], "blank.mcd", 512);
    assert(card_saves_ps2(read_sector, 0, &save) == -1);
    open_card(argv[1], "blank.mcd", 128);
    assert(card_saves_ps1(read_sector, 0, &save) == -1);
    puts("Card saves tests passed");
    return 0;
}
