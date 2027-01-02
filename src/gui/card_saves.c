#include "card_saves.h"

#include <stdio.h>
#include <string.h>

static uint16_t get16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t get32(const uint8_t *p) { return get16(p) | (uint32_t)get16(p + 2) << 16; }

/* Shift-JIS symbols 0x8140..0x8197 that have an ASCII form, 0 for the others. */
static char sjis_symbol(uint8_t low) {
    static const struct { uint8_t low; char c; } symbols[] = {
        {0x40, ' '}, {0x43, ','}, {0x44, '.'}, {0x46, ':'}, {0x47, ';'}, {0x48, '?'}, {0x49, '!'}, {0x51, '_'},
        {0x5b, '-'}, {0x5c, '-'}, {0x5d, '-'}, {0x5e, '/'}, {0x60, '~'}, {0x62, '|'}, {0x65, '\''}, {0x66, '\''},
        {0x67, '"'}, {0x68, '"'}, {0x69, '('}, {0x6a, ')'}, {0x6d, '['}, {0x6e, ']'}, {0x6f, '{'}, {0x70, '}'},
        {0x7b, '+'}, {0x7c, '-'}, {0x81, '='}, {0x83, '<'}, {0x84, '>'}, {0x90, '$'}, {0x93, '%'}, {0x94, '#'},
        {0x95, '&'}, {0x96, '*'}, {0x97, '@'},
    };
    for (unsigned i = 0; i < sizeof(symbols) / sizeof(symbols[0]); ++i)
        if (symbols[i].low == low)
            return symbols[i].c;
    return 0;
}

/* The display font has ASCII only. Full-width letters become ASCII; if most of the title is
 * Japanese, `fallback` is used instead. `split` is the offset of the second line, or 0. */
static void convert_title(char *out, size_t max, const uint8_t *sjis, size_t length, size_t split, const char *fallback) {
    size_t n = 0;
    unsigned known = 0, unknown = 0;
    for (size_t i = 0; i < length && sjis[i] && n + 1 < max; ++i) {
        if (split && i >= split) {
            split = 0;
            if (n && out[n - 1] != ' ' && n + 2 < max)
                out[n++] = ' ';
        }
        uint8_t c = sjis[i];
        char ascii = 0;
        if (c >= 0x20 && c < 0x7f) {
            ascii = (char)c;
        } else if (((c >= 0x81 && c <= 0x9f) || (c >= 0xe0 && c <= 0xfc)) && i + 1 < length) {
            uint8_t low = sjis[++i];
            if (c == 0x81)
                ascii = sjis_symbol(low);
            else if (c == 0x82 && low >= 0x4f && low <= 0x58)
                ascii = (char)('0' + low - 0x4f);
            else if (c == 0x82 && low >= 0x60 && low <= 0x79)
                ascii = (char)('A' + low - 0x60);
            else if (c == 0x82 && low >= 0x81 && low <= 0x9a)
                ascii = (char)('a' + low - 0x81);
        }
        if (!ascii)
            ++unknown;
        else if (ascii != ' ')
            ++known;
        if (ascii == ' ' && (!n || out[n - 1] == ' '))
            continue;
        out[n++] = ascii ? ascii : '?';
    }
    while (n && out[n - 1] == ' ')
        --n;
    out[n] = 0;
    if (unknown >= known)
        snprintf(out, max, "%s", fallback);
}

static void copy_name(char *out, const uint8_t *name, size_t length) {
    size_t n = 0;
    for (; n < length && name[n]; ++n)
        out[n] = name[n] >= 0x20 && name[n] < 0x7f ? (char)name[n] : '?';
    out[n] = 0;
}

/* ---- PS1: 128-byte frames, 64 per block; frames 1..15 describe blocks 1..15. */
#define PS1_BLOCKS 15

static unsigned brightness(const uint8_t *palette, unsigned color) {
    uint16_t rgb = get16(palette + color * 2); /* 0 is transparent */
    return (rgb & 31) * 2 + (rgb >> 5 & 31) * 5 + (rgb >> 10 & 31);
}

/* Ordered dithering with the contrast stretched to what this icon uses. */
static void draw_icon(uint8_t *out, const uint8_t *pixels, const uint8_t *palette) {
    static const uint8_t bayer[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    unsigned low = 255, high = 0;
    for (int i = 0; i < 256; ++i) {
        unsigned value = brightness(palette, pixels[i / 2] >> (i % 2 * 4) & 15);
        if (value < low) low = value;
        if (value > high) high = value;
    }
    memset(out, 0, SAVE_ICON_SIZE * SAVE_ICON_SIZE / 8);
    if (high == low)
        return;
    for (int y = 0; y < SAVE_ICON_SIZE; ++y)
        for (int x = 0; x < SAVE_ICON_SIZE; ++x) {
            int i = y / 2 * 16 + x / 2;
            unsigned value = brightness(palette, pixels[i / 2] >> (i % 2 * 4) & 15);
            if ((value - low) * 16 / (high - low) > bayer[y % 4][x % 4])
                out[y * SAVE_ICON_SIZE / 8 + x / 8] |= 0x80 >> (x % 8);
        }
}

int card_saves_ps1(card_read_t read, int index, card_save_t *save) {
    static uint8_t frame[128], palette[32];
    if (read(0, frame) != 0 || frame[0] != 'M' || frame[1] != 'C')
        return -1;
    int count = 0, block = 0;
    for (int i = 1; i <= PS1_BLOCKS; ++i) {
        if (read(i, frame) != 0)
            return -1;
        if (get32(frame) != 0x51) /* first block of a save */
            continue;
        if (count++ == index) {
            block = i;
            save->size = (get32(frame + 4) + 8191) / 8192;
            copy_name(save->name, frame + 10, 20);
        }
    }
    if (!block)
        return count;

    save->frames = 0;
    if (read(block * 64, frame) != 0)
        return -1;
    if (frame[0] != 'S' || frame[1] != 'C') {
        snprintf(save->title, sizeof(save->title), "%s", save->name);
        return count;
    }
    convert_title(save->title, sizeof(save->title), frame + 4, 64, 0, save->name);
    int frames = frame[2] >= 0x11 && frame[2] <= 0x13 ? frame[2] - 0x10 : 0;
    memcpy(palette, frame + 0x60, sizeof(palette));
    for (int i = 0; i < frames; ++i) {
        if (read(block * 64 + 1 + i, frame) != 0)
            break;
        draw_icon(save->icon[i], frame, palette);
        save->frames = (uint8_t)(i + 1);
    }
    return count;
}

/* ---- PS2: see doc/mcfat-filesystem-spec.md */
#define PS2_PAGE 512
#define MODE_FILE 0x0010
#define MODE_DIR 0x0020
#define MODE_EXISTS 0x8000
#define CLUSTER_END 0xffffffffu

static struct {
    card_read_t read;
    bool failed;
    uint32_t cached; /* page in the buffer */
    uint32_t pages, offset, clusters;
    uint32_t ifc[32];
    uint8_t page[PS2_PAGE];
} ps2;

static const uint8_t *ps2_page(uint32_t page) {
    if (page != ps2.cached) {
        ps2.cached = page;
        if (ps2.read((int)page, ps2.page) != 0) {
            ps2.failed = true;
            ps2.cached = CLUSTER_END;
            memset(ps2.page, 0, sizeof(ps2.page));
        }
    }
    return ps2.page;
}

/* Entry `index` of a table of 32-bit numbers that starts at an absolute cluster. */
static uint32_t ps2_word(uint32_t cluster, uint32_t index) {
    return get32(ps2_page(cluster * ps2.pages + index / (PS2_PAGE / 4)) + index % (PS2_PAGE / 4) * 4);
}

static uint32_t ps2_next(uint32_t cluster) {
    const uint32_t per_cluster = ps2.pages * (PS2_PAGE / 4);
    uint32_t indirect = cluster / per_cluster;
    if (cluster >= ps2.clusters || indirect / per_cluster >= 32)
        return CLUSTER_END;
    uint32_t fat = ps2_word(ps2_word(ps2.ifc[indirect / per_cluster], indirect % per_cluster), cluster % per_cluster);
    return fat & 0x80000000u && fat != CLUSTER_END ? fat & 0x7fffffffu : CLUSTER_END;
}

typedef struct {
    uint32_t cluster, index, count;
} ps2_dir_t;

/* One directory entry fills a page. NULL at the end. */
static const uint8_t *ps2_read_dir(ps2_dir_t *dir) {
    if (dir->index >= dir->count || ps2.failed)
        return NULL;
    if (dir->index && dir->index % ps2.pages == 0)
        dir->cluster = ps2_next(dir->cluster);
    if (dir->cluster >= ps2.clusters)
        return NULL;
    return ps2_page((ps2.offset + dir->cluster) * ps2.pages + dir->index++ % ps2.pages);
}

int card_saves_ps2(card_read_t read, int index, card_save_t *save) {
    static const char magic[] = "Sony PS2 Memory Card Format ";
    ps2.read = read;
    ps2.failed = false;
    ps2.cached = CLUSTER_END;
    const uint8_t *page = ps2_page(0);
    if (memcmp(page, magic, sizeof(magic) - 1) != 0 || get16(page + 0x28) != PS2_PAGE)
        return -1;
    ps2.pages = get16(page + 0x2a);
    ps2.offset = get32(page + 0x34);
    ps2.clusters = get32(page + 0x38);
    if (!ps2.pages || ps2.pages > 16 || ps2.offset > 0x400000 || ps2.clusters > 0x400000)
        return -1;
    ps2_dir_t root = {.cluster = get32(page + 0x3c)};
    for (int i = 0; i < 32; ++i)
        ps2.ifc[i] = get32(page + 0x50 + i * 4);

    if (root.cluster >= ps2.clusters)
        return -1;
    page = ps2_page((ps2.offset + root.cluster) * ps2.pages);
    root.count = get32(page + 4);
    if (!(get16(page) & MODE_DIR) || root.count < 2 || root.count > 4096)
        return -1;

    int count = 0;
    ps2_dir_t folder = {0};
    while ((page = ps2_read_dir(&root))) {
        if ((get16(page) & (MODE_EXISTS | MODE_DIR)) != (MODE_EXISTS | MODE_DIR) || root.index <= 2) /* . and .. */
            continue;
        if (count++ == index) {
            copy_name(save->name, page + 0x40, 32);
            folder.cluster = get32(page + 0x10);
            folder.count = get32(page + 4);
        }
    }
    if (ps2.failed)
        return -1;
    if (!folder.count)
        return count;

    save->frames = 0;
    uint32_t bytes = 0, icon_sys = CLUSTER_END;
    if (folder.count > 4096)
        folder.count = 4096;
    while ((page = ps2_read_dir(&folder))) {
        if ((get16(page) & (MODE_EXISTS | MODE_FILE)) != (MODE_EXISTS | MODE_FILE))
            continue;
        bytes += (get32(page + 4) + 1023) & ~1023u;
        if (strncmp((const char *)page + 0x40, "icon.sys", 32) == 0)
            icon_sys = get32(page + 0x10);
    }
    save->size = bytes / 1024;
    page = icon_sys < ps2.clusters ? ps2_page((ps2.offset + icon_sys) * ps2.pages) : NULL;
    if (page && memcmp(page, "PS2D", 4) == 0)
        convert_title(save->title, sizeof(save->title), page + 0xc0, 68, get16(page + 6), save->name);
    else
        snprintf(save->title, sizeof(save->title), "%s", save->name);
    return ps2.failed ? -1 : count;
}
