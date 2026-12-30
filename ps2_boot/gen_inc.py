#!/usr/bin/env python3
"""Small conversions for the Makefile: words, defs, array."""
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
    print(f"--defsym IRX_PAGES={(len(irx) + 511) // 512} --defsym SHIM_OFFSET={off} --defsym SHIM_BYTES={size}")
elif cmd == "array":        # binary file -> C array
    b, sym = args[0].read_bytes(), sys.argv[4]
    rows = ["    " + ",".join(f"0x{x:02x}" for x in b[i:i + 16]) + "," for i in range(0, len(b), 16)]
    args[1].write_text(f"/* Generated from {args[0].name} ({len(b)} bytes). */\n"
                       f"static const uint8_t {sym}[{len(b)}] = {{\n" + "\n".join(rows) + "\n};\n")
else:
    sys.exit(__doc__)
