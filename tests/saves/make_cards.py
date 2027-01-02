"""Makes small test cards: make_cards.py OUTDIR. PS1 and PS2 (without ECC, as on the SD card)."""
import struct, sys
from pathlib import Path

out = Path(sys.argv[1])
wide = lambda s: s.translate({c: c - 0x20 + 0xFF00 for c in range(0x21, 0x7F)} | {0x20: 0x3000}).encode('shift_jis')

def frame(data):
    data = data.ljust(127, b'\0')
    x = 0
    for b in data: x ^= b
    return data + bytes([x])

def ps1(saves):
    card = bytearray(128 * 1024)
    card[:128] = frame(b'MC')
    for i in range(1, 16): card[i * 128:i * 128 + 128] = frame(struct.pack('<IIH', 0xA0, 0, 0xFFFF))
    block = 1
    for name, title, blocks, frames in saves:
        for n in range(blocks):
            state = 0x51 if n == 0 else 0x53 if n == blocks - 1 else 0x52
            following = block + n if n < blocks - 1 else 0xFFFF   # blocks are counted from 0 here
            card[(block + n) * 128:(block + n) * 128 + 128] = frame(
                struct.pack('<IIH', state, blocks * 8192 if n == 0 else 0, following) + (name if n == 0 else b''))
        head = bytearray(128)
        head[:4] = b'SC' + bytes([0x10 + frames, blocks])
        head[4:4 + len(title)] = title
        for c in range(16): struct.pack_into('<H', head, 0x60 + c * 2, c * 2 | c * 2 << 5 | c * 2 << 10)
        card[block * 8192:block * 8192 + 128] = head
        for f in range(frames):                                   # a bright disc on a gradient
            px = [15 if (x - 7.5) ** 2 + (y - 7.5) ** 2 < (5 + f) ** 2 else (x + y) // 4 for y in range(16) for x in range(16)]
            card[block * 8192 + 128 * (f + 1):block * 8192 + 128 * (f + 2)] = bytes(
                px[i] | px[i + 1] << 4 for i in range(0, 256, 2))
        block += blocks
    return bytes(card)

def ps2(saves, size=8 << 20):
    """saves: (folder, title lines or None, [file sizes]). The FAT of an 8 MB card: one indirect cluster."""
    clusters = size // 1024
    offset, usable = 41, clusters - 41 - 16
    card = bytearray(b'\xff' * size)
    sb = bytearray(512)
    sb[:28] = b'Sony PS2 Memory Card Format '
    sb[28:35] = b'1.2.0.0'
    struct.pack_into('<HHHHIIII', sb, 0x28, 512, 2, 16, 0xFF00, clusters, offset, usable, 0)
    struct.pack_into('<32I', sb, 0x50, 8, *[0] * 31)
    card[:512] = sb
    card[8 * 1024:9 * 1024] = struct.pack('<256I', *[9 + i if i < 32 else 0xFFFFFFFF for i in range(256)])
    fat = [0x7FFFFFFF] * (32 * 256)
    used = [0]
    def chain(n):
        """Clusters with a gap between them, so that only the FAT leads to the next one."""
        c = [used[0] + i * 2 for i in range(n)]
        used[0] += n * 2
        for a, b in zip(c, c[1:] + [None]): fat[a] = 0xFFFFFFFF if b is None else 0x80000000 | b
        return c
    def put(c, data):
        for i, cluster in enumerate(c):
            at = (offset + cluster) * 1024
            card[at:at + 1024] = data[i * 1024:i * 1024 + 1024].ljust(1024, b'\0')
    def entry(mode, length, cluster, name):
        return struct.pack('<HHI8sII8sI', mode, 0, length, bytes(8), cluster, 0, bytes(8), 0).ljust(64, b'\0') + name.encode().ljust(448, b'\0')
    root = chain((len(saves) + 3) // 2)
    listing = entry(0x8427, len(saves) + 2, 0, '.') + entry(0xA426, 0, 0, '..')
    for folder, title, sizes in saves:
        files = [(f'FILE{i}', bytes(n)) for i, n in enumerate(sizes)]
        if title:
            icon = bytearray(964)
            icon[:4] = b'PS2D'
            struct.pack_into('<H', icon, 6, len(title[0]))
            text = b''.join(title)
            icon[0xC0:0xC0 + len(text)] = text
            files.append(('icon.sys', bytes(icon)))
        folder_at = chain((len(files) + 3) // 2)
        data = entry(0x8427, 0, 0, '.') + entry(0x8427, 0, 0, '..')
        for name, content in files:
            at = chain(max(1, (len(content) + 1023) // 1024))
            put(at, content)
            data += entry(0x8497, len(content), at[0], name)
        put(folder_at, data)
        mode = 0x0427 if folder == 'DELETED' else 0x8427
        listing += entry(mode, len(files) + 2, folder_at[0], folder)
    put(root, listing)
    card[9 * 1024:9 * 1024 + len(fat) * 4] = struct.pack('<%dI' % len(fat), *fat)
    return bytes(card)

(out / 'ps1.mcd').write_bytes(ps1([
    (b'BESCES-00867FF7-S01', wide('FF7/SAVE01/01:47'), 1, 1),
    (b'BESLES-01370METAL', b'METAL GEAR SOLID', 2, 3),
    (b'BISLPS-00001KANA', 'セーブデータ'.encode('shift_jis'), 1, 2)]))
(out / 'ps2.mcd').write_bytes(ps2([
    ('BADATA-SYSTEM', [b'Your System', b'Configuration'], [1000, 3000]),
    ('DELETED', [b'Old', b''], [10]),
    ('BESCES-51719GT4', [wide('Gran Turismo 4'), wide(' Game data')], [300000]),
    ('BOOT', None, [5000])]))
(out / 'empty.mcd').write_bytes(ps1([]))
(out / 'blank.mcd').write_bytes(b'\xff' * (1 << 20))
