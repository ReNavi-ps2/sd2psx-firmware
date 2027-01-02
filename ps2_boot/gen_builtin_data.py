#!/usr/bin/env python3
"""Synthetic 8 MB OpenGate card generator (no donor base_card_pages.bin, no 0x80000000 shadow pages)."""
import pathlib, re, struct, sys

HERE = pathlib.Path(__file__).resolve().parent
STAGE1 = HERE / "obj/stage1.bin"
STAGE2 = HERE / "obj/stage2.bin"
RESTORE = HERE / "sysclib_restore.bin"
OUT = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else (HERE.parent / "src/ps2/opengate_builtin_data.inc")
IRX_INC = HERE.parent / "src/ps2/opengate_boot_irx.inc"
ECC_HEADER = HERE.parent / "src/ps2/card_emu/opengate_ecc_layout.h"

# 8 MB memory card geometry
ALLOC_OFFSET = 41            # cluster 41 -> page 82
ALLOC_END = 8135             # up to backup block 1022
CLUSTERS_PER_CARD = 8192     # 16,384 pages = 8 MB
IFC_CLUSTER = 8              # pages 16..17
FAT_FIRST_CLUSTER = 9        # pages 18..19
# XMCMAN has 36 cache buffers; load N of a cold cache goes to buffer N. The bad ECC
# flips bit 15 of entry 4's data pointer only if the trigger page is the 2nd page of
# load 35, and the descriptor page must then be load 39, the one that reuses entry 4.
# Clusters 0 and 1 share a FAT cluster: without that FAT loads fall on even numbers only.
ECC_TRIGGER_PAGE = 51        # fat_cl = 25, 2nd page (load 35)
FAKE_DESC_PAGE = 80          # fat_cl = 40, 1st page (load 39)
DESC_CLUSTER = 8115          # FAT offset 179: must be >= 128, only page 81 lands at 0x91E0
STAGE1_CLUSTER = 8117
# Developer consoles (sd2psx only). Old ones have a short SECRMAN ("secrman_for_tool"):
# XMCMAN is loaded 0x1800 lower, bit 15 of entry 4's pointer is already set there, and
# the table is reached from entry 0 (load 36) with four other bits. The page is read
# five times, so the firmware gives every read its own ECC and covers both layouts.
# (byte past the end of the last buffer, bit)
DEX_FLIPS = [(0x05, 4), (0x05, 7), (0x06, 0), (0x06, 1), (0x45, 7)]
DEX_CLUSTER = 17 * 256       # load 36
STAGE1_PAGE = (ALLOC_OFFSET + STAGE1_CLUSTER) * 2   # 16316
IRX_BASE_PAGE = 16288
RESTORE_BASE_PAGE = 16330
STAGE2_BASE_PAGE = 16340
TARGET_SYSCLIB = 0x00008FE0

ECC_TABLE = [
    0x00,0x87,0x96,0x11,0xa5,0x22,0x33,0xb4,0xb4,0x33,0x22,0xa5,0x11,0x96,0x87,0x00,
    0xc3,0x44,0x55,0xd2,0x66,0xe1,0xf0,0x77,0x77,0xf0,0xe1,0x66,0xd2,0x55,0x44,0xc3,
    0xd2,0x55,0x44,0xc3,0x77,0xf0,0xe1,0x66,0x66,0xe1,0xf0,0x77,0xc3,0x44,0x55,0xd2,
    0x11,0x96,0x87,0x00,0xb4,0x33,0x22,0xa5,0xa5,0x22,0x33,0xb4,0x00,0x87,0x96,0x11,
    0xe1,0x66,0x77,0xf0,0x44,0xc3,0xd2,0x55,0x55,0xd2,0xc3,0x44,0xf0,0x77,0x66,0xe1,
    0x22,0xa5,0xb4,0x33,0x87,0x00,0x11,0x96,0x96,0x11,0x00,0x87,0x33,0xb4,0xa5,0x22,
    0x33,0xb4,0xa5,0x22,0x96,0x11,0x00,0x87,0x87,0x00,0x11,0x96,0x22,0xa5,0xb4,0x33,
    0xf0,0x77,0x66,0xe1,0x55,0xd2,0xc3,0x44,0x44,0xc3,0xd2,0x55,0xe1,0x66,0x77,0xf0,
    0xf0,0x77,0x66,0xe1,0x55,0xd2,0xc3,0x44,0x44,0xc3,0xd2,0x55,0xe1,0x66,0x77,0xf0,
    0x33,0xb4,0xa5,0x22,0x96,0x11,0x00,0x87,0x87,0x00,0x11,0x96,0x22,0xa5,0xb4,0x33,
    0x22,0xa5,0xb4,0x33,0x87,0x00,0x11,0x96,0x96,0x11,0x00,0x87,0x33,0xb4,0xa5,0x22,
    0xe1,0x66,0x77,0xf0,0x44,0xc3,0xd2,0x55,0x55,0xd2,0xc3,0x44,0xf0,0x77,0x66,0xe1,
    0x11,0x96,0x87,0x00,0xb4,0x33,0x22,0xa5,0xa5,0x22,0x33,0xb4,0x00,0x87,0x96,0x11,
    0xd2,0x55,0x44,0xc3,0x77,0xf0,0xe1,0x66,0x66,0xe1,0xf0,0x77,0xc3,0x44,0x55,0xd2,
    0xc3,0x44,0x55,0xd2,0x66,0xe1,0xf0,0x77,0x77,0xf0,0xe1,0x66,0xd2,0x55,0x44,0xc3,
    0x00,0x87,0x96,0x11,0xa5,0x22,0x33,0xb4,0xb4,0x33,0x22,0xa5,0x11,0x96,0x87,0x00,
]


def calc_ecc12(data: bytes) -> bytes:
    out = bytearray(12)
    for b in range(4):
        e0 = e1 = e2 = 0
        chunk = data[b * 128:(b + 1) * 128]
        for i, byte in enumerate(chunk):
            c = ECC_TABLE[byte]
            e0 ^= c
            if c & 0x80:
                e1 ^= (~i) & 0xFF
                e2 ^= i
        out[b * 3 + 0] = (~e0) & 0x77
        out[b * 3 + 1] = (~e1) & 0x7F
        out[b * 3 + 2] = (~e2) & 0x7F
    return bytes(out)


def rle_encode(page: bytes) -> bytes:
    assert len(page) == 512
    out = bytearray()
    i = 0
    while i < 512:
        run = 1
        while i + run < 512 and run < 128 and page[i + run] == page[i]:
            run += 1
        if run >= 3:
            out.append(0x80 | (run - 1))
            out.append(page[i])
            i += run
        else:
            lit_start = i
            lit_len = 0
            while i < 512 and lit_len < 128:
                r = 1
                while i + r < 512 and r < 128 and page[i + r] == page[i]:
                    r += 1
                if r >= 3 and lit_len > 0:
                    break
                i += 1
                lit_len += 1
            out.append(lit_len - 1)
            out.extend(page[lit_start:lit_start + lit_len])
    return bytes(out)


def make_dir_entry(name: str, mode: int, length: int = 0, cluster: int = 0) -> bytes:
    e = bytearray(512)
    struct.pack_into("<HxxII", e, 0, mode, length, cluster)
    raw = name.encode("ascii")[:31]
    e[0x40:0x40 + len(raw)] = raw
    return bytes(e)


def build_synthetic_pages() -> dict:
    pages = {}

    # 1. Superblock (page 0) for standard 8 MB PS2 memory card
    sb = bytearray(512)
    magic = b"Sony PS2 Memory Card Format 1.2.0.0"
    sb[:len(magic)] = magic
    struct.pack_into("<HHI", sb, 0x28, 512, 2, 16)
    struct.pack_into("<I", sb, 0x30, CLUSTERS_PER_CARD)
    struct.pack_into("<IIIII", sb, 0x34, ALLOC_OFFSET, ALLOC_END, 0, 1023, 1022)
    struct.pack_into("<I", sb, 0x50, IFC_CLUSTER)
    sb[0x150] = 0x02  # card_type = PS2
    sb[0x151] = 0x2B  # card_flags (standard)
    pages[0] = bytes(sb)

    # 2. Indirect FAT cluster (ifc_cl = 8 -> pages 16..17)
    ifc = bytearray(1024)
    for i in range(32):
        struct.pack_into("<I", ifc, i * 4, FAT_FIRST_CLUSTER + i)
    pages[IFC_CLUSTER * 2] = bytes(ifc[:512])
    pages[IFC_CLUSTER * 2 + 1] = bytes(ifc[512:])

    # 3. Synthetic 21-cluster root directory chain (the FAT entry of the last one before
    #    stage1 is read back from 0x8FE0 + 4 * 179, i.e. from page 81)
    chain = [0, 1] + [k * 256 for k in range(1, 18)] + [DESC_CLUSTER, STAGE1_CLUSTER]
    fat = {}
    for idx, cl in enumerate(chain):
        fat_cl = FAT_FIRST_CLUSTER + (cl // 256)
        fat_off = cl % 256
        nxt = (0x80000000 | chain[idx + 1]) if idx + 1 < len(chain) else 0xFFFFFFFF
        if fat_cl not in fat:
            buf = bytearray(1024)
            for j in range(256):
                val = 0x80000000 | (fat_cl * 256 + j + 1)
                struct.pack_into("<I", buf, j * 4, val)
            fat[fat_cl] = buf
        struct.pack_into("<I", fat[fat_cl], fat_off * 4, nxt)

    for fat_cl, buf in fat.items():
        pages[fat_cl * 2] = bytes(buf[:512])
        pages[fat_cl * 2 + 1] = bytes(buf[512:])

    # 4. Synthetic rootdir entries (20 clusters * 2 pages = 40 entries)
    for idx, cl in enumerate(chain[:-1]):
        pg0 = (ALLOC_OFFSET + cl) * 2
        if idx == 0:
            pages[pg0] = make_dir_entry(".", 0x8427, length=44, cluster=0)
            pages[pg0 + 1] = make_dir_entry("..", 0xA426, length=0, cluster=0)
        else:
            pages[pg0] = make_dir_entry(f"OG_{idx * 2 - 2:02d}", 0x8427, length=0, cluster=0)
            pages[pg0 + 1] = make_dir_entry(f"OG_{idx * 2 - 1:02d}", 0x8427, length=0, cluster=0)

    # 5. Fake XMCMAN cache descriptor page (page 58) -> redirect to sysclib @ 0x8FE0
    desc = bytearray(512)
    for i in range(32):
        struct.pack_into("<IIII", desc, i * 16, 0x80006E01 + i * 4, TARGET_SYSCLIB, 0, 0)
    pages[FAKE_DESC_PAGE] = bytes(desc)

    return pages


def ecc_flip(good: bytes, byte: int, bit: int) -> tuple:
    """ECC of the last 128 bytes of a page that makes MCMAN flip a bit `byte` bytes past its end."""
    i = 128 + byte
    return good[9] ^ (bit << 4 | bit ^ 7), good[10] ^ i ^ 0x7F, good[11] ^ i


def main():
    pages = build_synthetic_pages()

    irx_size = int(re.search(r"OPENGATE_EMBEDDED_IRX_SIZE (\d+)u", IRX_INC.read_text()).group(1))
    assert IRX_BASE_PAGE + (irx_size + 511) // 512 <= (ALLOC_OFFSET + DESC_CLUSTER) * 2, "boot.irx overlaps the directory"

    s1 = STAGE1.read_bytes()
    assert len(s1) == 1024, f"stage1.bin must be 1024 bytes, got {len(s1)}"
    pages[STAGE1_PAGE] = s1[:512]
    pages[STAGE1_PAGE + 1] = s1[512:1024]

    restore = RESTORE.read_bytes()
    assert len(restore) == 1024, f"sysclib_restore.bin must be 1024 bytes, got {len(restore)}"
    pages[RESTORE_BASE_PAGE] = restore[:512]
    pages[RESTORE_BASE_PAGE + 1] = restore[512:1024]

    s2 = STAGE2.read_bytes()
    assert len(s2) <= 2048, f"stage2_trampoline.bin must fit in 4 pages (2048 B), got {len(s2)}"
    s2 = s2.ljust(2048, b"\x00")
    for k in range(4):
        pages[STAGE2_BASE_PAGE + k] = s2[k * 512:(k + 1) * 512]

    # ECC of the trigger page: bit 15 of the pointer in entry 4 (4 * 16 + 4 + 1 = 0x45)
    ecc53 = calc_ecc12(pages[ECC_TRIGGER_PAGE])
    b9, b10, b11 = ecc_flip(ecc53, 0x45, 7)
    dex = ", ".join("{0x%02x, 0x%02x, 0x%02x}" % ecc_flip(ecc53, *flip) for flip in DEX_FLIPS)
    ECC_HEADER.write_text(
        "#ifndef OPENGATE_ECC_LAYOUT_H\n"
        "#define OPENGATE_ECC_LAYOUT_H\n"
        "/* Generated by ps2_boot/gen_builtin_data.py */\n"
        f"#define OPENGATE_ECC_TRIGGER_PAGE {ECC_TRIGGER_PAGE}u\n"
        f"#define OPENGATE_ECC_B9 0x{b9:02x}u\n"
        f"#define OPENGATE_ECC_B10 0x{b10:02x}u\n"
        f"#define OPENGATE_ECC_B11 0x{b11:02x}u\n"
        "/* Developer consoles: ECC for each of the five reads, the directory pages (DEX_PAGE and + 1)\n"
        "   that are replaced, their FAT page, and the replacements */\n"
        f"#define OPENGATE_DEX_ECC {{{dex}}}\n"
        f"#define OPENGATE_DEX_PAGE {(ALLOC_OFFSET + DEX_CLUSTER) * 2}u\n"
        f"#define OPENGATE_DEX_FAT_PAGE {(FAT_FIRST_CLUSTER + DEX_CLUSTER // 256) * 2}u\n"
        f"#define OPENGATE_DEX_DESC_PAGE {FAKE_DESC_PAGE}u\n"
        f"#define OPENGATE_DEX_SYSCLIB_PAGE {RESTORE_BASE_PAGE + 1}u\n"
        f"#define OPENGATE_DEX_STAGE1_PAGE {STAGE1_PAGE}u\n"
        f"#define OPENGATE_PAYLOAD_FIRST_PAGE {IRX_BASE_PAGE}u\n"
        f"#define OPENGATE_RESTORE_LAST_PAGE {STAGE2_BASE_PAGE + 3}u\n"
        "#endif\n"
    )

    blob = bytearray()
    table = []
    for pg in sorted(pages):
        table.append((pg, len(blob)))
        blob.extend(rle_encode(pages[pg]))

    lines = [
        "/* Generated by ps2_boot/gen_builtin_data.py - do not edit.",
        f" * Synthetic 8 MB card: {len(table)} pages, {len(blob)} compressed bytes (no shadow pages). */",
        "static const struct {uint32_t page, offset;} gb_pages[]={",
    ]
    for pg, boff in table:
        lines.append(f"{{0x{pg:x}u,{boff}u}},")
    lines.append("};")
    lines.append("static const uint8_t gb_blob[]={")
    for i in range(0, len(blob), 16):
        lines.append(",".join(f"0x{b:02x}" for b in blob[i:i + 16]) + ",")
    lines.append("};")
    OUT.write_text("\n".join(lines) + "\n")
    print(f"wrote {OUT}: {len(table)} pages, {len(blob)} bytes blob, {len(table)*8} bytes index")
    print(f"wrote {ECC_HEADER}: trigger={ECC_TRIGGER_PAGE} ecc=({b9:#04x},{b10:#04x},{b11:#04x})")


if __name__ == "__main__":
    main()
