#!/usr/bin/env python3
"""Small conversions and checks for the Makefile: words, defs, array, hazards."""
import pathlib, struct, sys

cmd, args = sys.argv[1], [pathlib.Path(a) for a in sys.argv[2:]]

if cmd == "words":          # ee_handoff.bin -> .word strings for inline asm, plus its size
    b = args[0].read_bytes()
    b += b"\0" * (-len(b) & 15)
    w = struct.unpack(f"<{len(b) // 4}I", b)
    args[1].write_text("".join(
        '".word ' + ",".join(f"0x{x:08x}" for x in w[i:i + 8]) + '\\n"\n' for i in range(0, len(w), 8)))
    args[2].write_text(f"#define EE_SHIM_BYTES {len(b)}u\n")
elif cmd == "defs":         # assembler options for stage2, taken from the built boot.irx
    irx, shim = args[0].read_bytes(), args[1].read_bytes()
    size = (len(shim) + 15) & ~15
    assert irx.count(shim) == 1, "ee_handoff not found in boot.irx"
    off = irx.index(shim)
    assert off % 4 == 0
    assert irx.count(b"OGCONFIG") == 1, "og_config not found in boot.irx"
    config = irx.index(b"OGCONFIG")
    assert config % 4 == 0
    print(f"--defsym CONFIG_OFFSET={config} --defsym IRX_PAGES={(len(irx) + 511) // 512} --defsym SHIM_OFFSET={off} --defsym SHIM_BYTES={size}")
elif cmd == "array":        # binary file -> C array
    b, sym = args[0].read_bytes(), sys.argv[4]
    rows = ["    " + ",".join(f"0x{x:02x}" for x in b[i:i + 16]) + "," for i in range(0, len(b), 16)]
    args[1].write_text(f"/* Generated from {args[0].name} ({len(b)} bytes). */\n"
                       f"static const uint8_t {sym}[{len(b)}] = {{\n" + "\n".join(rows) + "\n};\n")
elif cmd == "hazards":      # the IOP has no interlock: a loaded register is valid one instruction later
    def reads(w):
        op, rs, rt = w >> 26, w >> 21 & 31, w >> 16 & 31
        if op == 0:
            return {rt} if (w & 63) < 4 else {rs, rt}
        if op in (2, 3, 15):
            return set()
        return {rs, rt} if op in (4, 5) or op >= 40 else {rs}
    bad = []
    for path in args:
        w = struct.unpack(f"<{path.stat().st_size // 4}I", path.read_bytes())
        for i, x in enumerate(w[:-1]):
            if not 32 <= x >> 26 <= 38 or not x >> 16 & 31:
                continue
            after, before = [i + 1], w[i - 1] if i else 0
            if before >> 26 in (1, 4, 5, 6, 7):     # a load in the delay slot of a branch
                after.append(i + ((before & 0xFFFF) ^ 0x8000) - 0x8000)
            bad += [f"{path.name}+0x{i * 4:x}: $%d is used at +0x{j * 4:x} right after its load" % (x >> 16 & 31)
                    for j in after if 0 <= j < len(w) and x >> 16 & 31 in reads(w[j])]
    if bad:
        sys.exit("\n".join(bad))
else:
    sys.exit(__doc__)
