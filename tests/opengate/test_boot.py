#!/usr/bin/env python3
"""Runs the OpenGate boot chain from McOpen to ExecPS2. See README.md."""
import argparse
import concurrent.futures
import ctypes
import glob
import os
import random
import re
import signal
import struct
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
sys.dont_write_bytecode = True
from ps2 import Ee, Failure, FirmwareCard, Iop, PlainCard, check, relocate, u32  # noqa: E402

BOOT_FILE = b"/BREXEC-SYSTEM/osdmain.elf\0"
VARIANTS = {
    "mmce": "firmware card, ELF over MMCE",
    "pages": "firmware card, no XSIO2MAN: ELF as raw pages",
    "card": "ordinary memory card with the MC image",
    "card-mmce": "ordinary memory card with the MMCE image, no MMCE answer",
}
FIRMWARE_VARIANTS = ("mmce", "pages")


def blob(path):
    """Bytes of a generated C array."""
    text = open(os.path.join(ROOT, path)).read()
    body = text[text.index("{") + 1:text.index("}", text.index("{"))]
    return bytes(int(x, 0) for x in re.findall(r"0x[0-9a-fA-F]+|\d+", re.sub(r"/\*.*?\*/|//[^\n]*", "", body, flags=re.S)))


def make_elf(segments):
    """A test ELF from (address, file size, memory size)."""
    rng = random.Random(1)
    offset, headers, body = 52 + 32 * len(segments), b"", b""
    for address, filesz, memsz in segments:
        pad = (address - offset) % 16 if len(segments) == 1 else 3    # also test unaligned file offsets
        body += bytes(pad)
        offset += pad
        headers += struct.pack("<8I", 1, offset, address, address, filesz, memsz, 7, 16)
        body += rng.randbytes(filesz)
        offset += filesz
    header = b"\x7fELF\x01\x01\x01".ljust(16, b"\0") + struct.pack(
        "<HHIIIIIHHHHHH", 2, 8, 1, segments[0][0] + 8, 52, 0, 0x20924001, 52, 32, len(segments), 0, 0, 0)
    return header + headers + body


ELFS = {
    "one segment": [(0x00100000, 700000, 900000)],
    "small, unaligned": [(0x00100004, 1237, 5001), (0x00200008, 33, 4099), (0x00300000, 70001, 70001)],
    "high address": [(0x01000000, 300000, 300016)],
}


# ---- boot ROM ----
def romdir(rom):
    at, offset, files = rom.index(b"RESET\0\0\0\0\0"), 0, {}
    while rom[at]:
        size = u32(rom, at + 12)
        files.setdefault(rom[at:at + 10].split(b"\0")[0].decode(), (offset, size))
        offset += (size + 15) & ~15
        at += 16
    return files


def rom_file(rom, name):
    offset, size = romdir(rom)[name]
    return rom[offset:offset + size]


def model_rom():
    """ROMDIR and a KERNEL with the syscall dispatcher and table stage2 looks for; no Sony code."""
    table = 0x15140
    kernel = bytearray(0x15400)
    struct.pack_into("<5I", kernel, 0x2F4, 0x00031880, 0x3C1A8001, 0x0343D021, 0x8F5A5140, 0x0340F809)
    for i in range(0x80):
        struct.pack_into("<I", kernel, table + 4 * i, 0x80001000 + 16 * i)
    logo = bytes(0x12345)      # more than 64 KB in front of KERNEL
    names = [("RESET", 0x2700), ("ROMDIR", 0x60), ("LOGO", len(logo)), ("KERNEL", len(kernel))]
    directory = b"".join(struct.pack("<10sHI", n.encode(), 0, s) for n, s in names) + bytes(32)
    rom = bytes(0x2700) + directory
    for data in (logo, kernel):
        rom = rom.ljust((len(rom) + 15) & ~15, b"\0") + data
    return rom


def syscall_table(kernel):
    for at in range(0x280, 0x360, 4):
        w = struct.unpack_from("<4I", kernel, at)
        if w[0] == 0x00031880 and w[2] == 0x0343D021 and w[3] >> 16 == 0x8F5A:
            low = (w[3] & 0xFFFF) - ((w[3] & 0x8000) << 1)
            return ((w[1] & 0xFFFF) << 16) + low & 0x1FFFFFFF
    raise Failure("no syscall table in KERNEL")


def export(image, number):
    return u32(image, bytes(image).index(struct.pack("<II", 0x41C00000, 0)) + 20 + 4 * number)


def cache_layout(image):
    """Offsets of the descriptor table and of the cache buffers, found as stage2 does."""
    at = bytes(image).index(struct.pack("<II", 0x2409FFFF, 0x24080023))
    w = struct.unpack_from("<4I", image, at + 8)

    def address(lui, addiu):
        return ((lui & 0xFFFF) << 16) + (addiu & 0xFFFF) - ((addiu & 0x8000) << 1)
    return address(w[0], w[1]), address(w[2], w[3])


def rom_modules(rom):
    files = romdir(rom)
    names = ["XMCMAN" if "XMCMAN" in files else "MCMAN", "SYSCLIB", "LOADCORE", "SYSMEM", "XSIO2MAN"]
    return names[0], tuple(rom_file(rom, n) for n in names if n in files)


def known_bases():
    with open(os.path.join(HERE, "rom_bases.txt")) as f:
        return {a: int(b, 16) for a, b in (line.split() for line in f if line.strip() and line[0] != "#")}


def module_block(elf):
    """Memory that LOADCORE takes for a module: a header of 0x30 bytes, rounded up to 0x100."""
    segments = (struct.unpack_from("<8I", elf, u32(elf, 28) + 32 * i) for i in range(struct.unpack_from("<H", elf, 44)[0]))
    return (max(s[2] + s[5] for s in segments if s[0] == 1) + 0x30 + 0xFF) & ~0xFF


def romver(rom):
    return rom_file(rom, "ROMVER")[:14].decode("latin1")


# ---- one run ----
def boot(options):
    variant = options.variant
    elf = open(options.elf, "rb").read()
    original = open(os.path.join(ROOT, "ps2_boot/sysclib_restore.bin"), "rb").read()
    irx = blob("ps2_boot/opengate_mc_boot_irx.inc" if variant == "card" else "src/ps2/opengate_boot_irx.inc")
    if variant.startswith("card"):
        with tempfile.TemporaryDirectory() as tmp:
            image = os.path.join(tmp, "card.bin")
            subprocess.run([sys.executable, os.path.join(ROOT, "ps2_boot/make_pcsx2_mcd.py")]
                           + ["--mmce"] * (variant == "card-mmce") + [options.elf, image],
                           check=True, stdout=subprocess.DEVNULL)
            card = PlainCard(open(image, "rb").read())
    else:
        card = FirmwareCard(options.card, elf)

    rom = open(options.rom, "rb").read() if options.rom else model_rom()
    iop = Iop(rom, card)
    if variant == "pages":
        iop.hide_sio2man()
    if options.rom:
        mcman = rom_file(rom, rom_modules(rom)[0])
        sysclib = relocate(rom_file(rom, "SYSCLIB"), 0x8530)
        iop.link(sysclib, 0x8530)
        check(iop.read(0x8FE0, 1024) == original, "sysclib_restore.bin differs from SYSCLIB of this ROM")
        real = {("sysclib", i): export(sysclib, i) for i in range(4, 40)}
        base = options.base
    else:
        mcman = open(options.mcman, "rb").read()
        iop.install_sysclib(original)
        real = {("sysclib", 12): iop.SYSCLIB_MEMCPY}
        # As on all known consoles, bit 15 of the address of cache buffer 4 is clear.
        # Consoles with the short SECRMAN: it is set, see DEX_FLIPS in gen_builtin_data.py.
        bits = (0x39000, 0x18000) if options.short_secrman else (0x8000, 0)
        base = next(b for b in range(0x40000, 0x60000, 0x100)
                    if cache_layout(relocate(mcman, b))[1] + (0 if options.short_secrman else 0x1000) & bits[0] == bits[1])
    image = relocate(mcman, base)
    if not options.rom:
        # ld turns "jal" into "bal"; the boot ROM has "jal", and stage1 compares it.
        for at in range(0, len(image) - 3, 4):
            word = u32(image, at)
            if word >> 16 == 0x0411:
                offset = (word & 0xFFFF) - ((word & 0x8000) << 1)
                struct.pack_into("<I", image, at, 0x0C000000 | (base + at + 4 + 4 * offset) >> 2)
    descriptors, buffers = cache_layout(image)
    iop.link(image, base, real)
    iop.dex = options.dex
    iop.call(base + u32(mcman, 24), 0, 0, what="mcman _start")
    iop.write(0x1F7000, BOOT_FILE)

    # McDetectCard2, then McOpen: the card is detected before the console looks for the file.
    if not variant.startswith("card"):
        check(card.status() == ("wait", 0), "the screen shows %s" % (card.status(),))
    result = iop.call(export(image, 21), 0, 0, what="McDetectCard2")
    check(result in (0, -1), "McDetectCard2 returned %d" % result)
    iop.call(export(image, 6), 0, 0, 0x1F7000, 1, what="McOpen")
    check("argv" in iop.module, "the exploit did not start; last pages read: %s" % iop.pages[-12:])
    check(iop.read(0x8FE0, 1024) == original, "SYSCLIB is not restored")
    table = [iop.word(descriptors + 16 * i + 4) for i in range(36)]
    check(table == [buffers + 1024 * i for i in range(36)], "the cache descriptors are not restored")

    # The EE runs its kernel from the same addresses as in ROM.
    kernel = rom_file(rom, "KERNEL")
    sct = syscall_table(kernel)
    first_dma, iop.dma = iop.dma, []
    for address in range(0, len(kernel), 16):
        if not any(target <= address < target + size for target, size in first_dma):
            iop.ee[address:address + 16] = kernel[address:address + 16].ljust(16, b"\0")

    before = len(iop.pages)
    iop.run_boot_irx(irx)
    check(iop.module["config"][0] == export(image, 18), "wrong McReadPage address for boot.irx")
    check(iop.events[-1:] == ["SMFLAG 8000"], "boot.irx did not release the EE: %s" % iop.events)
    check("handler 80000003 aaaa0 bbbb0" in iop.events, "the reboot handler is not restored")
    pages = [page for page in iop.pages[before:] if page < 16360]   # without the boot log checkpoints
    if variant == "mmce":
        check(pages == [16351], "pages read besides the handover page: %s" % pages[:12])
    if not variant.startswith("card"):
        check(not card.lib.card_armed(), "the bad ECC is still armed")
        check(card.status() == ("loading", 100), "the screen shows %s" % (card.status(),))
        check(card.lib.card_finished(), "the firmware does not put the normal card back")
        check(card.status() == ("done", 0), "the screen shows %s" % (card.status(),))
        check(card.lib.card_open_files() == 1, "the ELF was left open over MMCE")

    ee = Ee(iop.ee)
    ee.check_hook(sct, kernel[sct:sct + 0x200])
    entry, argv0 = ee.run()
    check(entry == u32(elf, 24), "ExecPS2 entry 0x%x" % entry)
    check(argv0 == ("mc0:/BOOT/BOOT.ELF" if variant == "card" else "mmce0:/PSBBN/BB_MMCE.ELF"), "argv[0] is " + argv0)
    for i in range(struct.unpack_from("<H", elf, 44)[0]):
        kind, offset, address, _, filesz, memsz = struct.unpack_from("<6I", elf, u32(elf, 28) + 32 * i)
        if kind == 1:
            check(ee.ram[address:address + filesz] == elf[offset:offset + filesz], "segment 0x%x is damaged" % address)
            check(not any(ee.ram[address + filesz:address + memsz]), "bss of segment 0x%x is not clear" % address)


def worker(options):
    # Unicorn may crash in its JIT; exit quietly and let the parent repeat the run.
    libc = ctypes.CDLL(None)
    libc.signal.argtypes = [ctypes.c_int, ctypes.c_void_p]
    for number in (signal.SIGBUS, signal.SIGSEGV, signal.SIGABRT):
        libc.signal(number, ctypes.cast(libc._exit, ctypes.c_void_p))
    try:
        boot(options)
    except Failure as error:
        print(error)
        return 1
    return 0


def run(job):
    name, arguments = job
    for _ in range(6):
        result = subprocess.run([sys.executable, os.path.abspath(__file__), "--worker"] + arguments,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        if result.returncode in (0, 1):
            break
    output = result.stdout.strip().split("\n")[-1]
    return name, result.returncode == 0, output or "exit code %d" % result.returncode


def rom_jobs(folder, elf, options):
    """Boot ROM dumps with a known mcman base: from the table, or the same modules as such a dump."""
    bases, roms, families, jobs = known_bases(), [], {}, []
    for path in sorted(glob.glob(os.path.join(glob.escape(folder), "**", "*"), recursive=True)):
        if not os.path.isfile(path) or os.path.getsize(path) < 0x200000:
            continue
        rom = open(path, "rb").read()
        try:
            name, modules = rom_modules(rom)
            image = relocate(modules[0], 0)
            cache_layout(image)
            version = romver(rom)
        except (ValueError, KeyError, struct.error, Failure):
            print("SKIP %s: not a PS2 boot ROM, damaged, or an unsupported MCMAN" % os.path.basename(path))
            continue
        # Developer consoles up to 1.50 can have a short SECRMAN; what follows it is loaded lower.
        shift = 0x3400 - module_block(rom_file(rom, "SECRMAN"))
        roms.append((path, version, modules, shift))
        if version in bases:
            families.setdefault(modules, set()).add(bases[version] - export(image, 18))
    for path, version, modules, shift in roms:
        found = families.get(modules)
        if version in bases:
            found = {bases[version] - export(relocate(modules[0], 0), 18)}
        if not found:
            print("SKIP %s (%s): mcman base unknown" % (os.path.basename(path), version))
            continue
        dex = version[5] == "D"
        for base in sorted(b - shift for b in found):
            # The ECC of an ordinary card is fixed: it cannot boot with the short SECRMAN.
            for variant in FIRMWARE_VARIANTS if shift else VARIANTS:
                jobs.append(("%s %s, %s" % (os.path.basename(path), version, variant),
                             ["--variant", variant, "--elf", elf, "--card", options.card,
                              "--rom", path, "--base", hex(base)] + ["--dex"] * dex))
    return jobs


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--card", required=True, help="library made by host/build.sh")
    parser.add_argument("--mcman", help="module made by mcman/build.sh")
    parser.add_argument("--roms", help="folder with your own boot ROM dumps")
    parser.add_argument("--elf", help="boot this ELF instead of the generated ones")
    parser.add_argument("--jobs", type=int, default=os.cpu_count())
    parser.add_argument("--worker", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--variant", choices=VARIANTS, help=argparse.SUPPRESS)
    parser.add_argument("--rom", help=argparse.SUPPRESS)
    parser.add_argument("--dex", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--short-secrman", action="store_true", help=argparse.SUPPRESS)
    parser.add_argument("--base", type=lambda x: int(x, 0), help=argparse.SUPPRESS)
    options = parser.parse_args()
    if options.worker:
        sys.exit(worker(options))

    with tempfile.TemporaryDirectory() as tmp:
        elfs = {"given ELF": options.elf} if options.elf else {}
        for name, segments in ELFS.items() if not options.elf else ():
            elfs[name] = os.path.join(tmp, name.replace(" ", "_") + ".elf")
            with open(elfs[name], "wb") as f:
                f.write(make_elf(segments))
        jobs = []
        if options.mcman:
            jobs += [("model, %s, %s" % (variant, name),
                      ["--variant", variant, "--elf", path, "--card", options.card, "--mcman", options.mcman])
                     for name, path in elfs.items() for variant in VARIANTS]
            jobs += [("model, %s, developer console%s" % (variant, ", short SECRMAN" if short else ""),
                      ["--variant", variant, "--elf", next(iter(elfs.values())), "--card", options.card,
                       "--mcman", options.mcman, "--dex"] + short)
                     for variant in FIRMWARE_VARIANTS for short in ([], ["--short-secrman"])]
        if options.roms:
            jobs += rom_jobs(options.roms, next(iter(elfs.values())), options)
        if not jobs:
            sys.exit("nothing to run: give --mcman or --roms")
        failed = 0
        with concurrent.futures.ThreadPoolExecutor(options.jobs) as pool:
            for name, ok, text in pool.map(run, jobs):
                failed += not ok
                print("%s %s%s" % ("PASS" if ok else "FAIL", name, "" if ok else ": " + text), flush=True)
    print("%d passed, %d failed" % (len(jobs) - failed, failed))
    sys.exit(failed != 0)


if __name__ == "__main__":
    main()
