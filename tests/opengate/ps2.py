"""Emulated PS2 for the OpenGate boot test.

IOP: real MIPS code of mcman (model or boot ROM), stage1, stage2 and boot.irx on
top of stubbed kernel libraries, with a register level SIO2 and its DMA.
EE: 32 MB of RAM filled by SIF DMA, then ee_handoff with traced syscalls.
"""
import ctypes
import struct

from unicorn import (UC_ARCH_MIPS, UC_HOOK_CODE, UC_HOOK_INTR, UC_HOOK_MEM_READ, UC_MODE_LITTLE_ENDIAN,
                     UC_MODE_MIPS32, UC_MODE_MIPS64, UC_PROT_ALL, Uc, UcError)
from unicorn import mips_const

REG = [getattr(mips_const, "UC_MIPS_REG_%d" % i) for i in range(32)]
PC = mips_const.UC_MIPS_REG_PC
V0, V1, A0, SP, RA = 2, 3, 4, 29, 31
JR_RA = struct.pack("<II", 0x03E00008, 0)
PHYS = 0x1FFFFFFF


class Failure(Exception):
    pass


def check(ok, text):
    if not ok:
        raise Failure(text)


def u32(data, offset=0):
    return struct.unpack_from("<I", data, offset)[0]


def relocate(elf, base):
    """Returns the memory image of an IRX loaded at base."""
    phoff, shoff = u32(elf, 28), u32(elf, 32)
    phnum, shentsize, shnum = struct.unpack_from("<H2xHH", elf, 44)[0], *struct.unpack_from("<HH", elf, 46)
    image = None
    for i in range(phnum):
        kind, offset, _, _, filesz, memsz = struct.unpack_from("<6I", elf, phoff + 32 * i)
        if kind == 1:
            image = bytearray(elf[offset:offset + filesz] + bytes(memsz - filesz))

    def put(address, value):
        struct.pack_into("<I", image, address, value & 0xFFFFFFFF)

    def low(word):
        return (word & 0xFFFF) - ((word & 0x8000) << 1)

    for i in range(shnum):
        _, kind, _, _, offset, size = struct.unpack_from("<6I", elf, shoff + shentsize * i)
        if kind != 9:
            continue
        high = []
        for entry in range(offset, offset + size, 8):
            at, info = struct.unpack_from("<II", elf, entry)
            word, kind = u32(image, at), info & 255
            if kind == 2:
                put(at, word + base)
            elif kind == 4:
                put(at, (word & 0xFC000000) | ((word + (base >> 2)) & 0x3FFFFFF))
            elif kind == 5:
                high.append((at, word))
            elif kind == 6:
                for where, lui in high:
                    value = ((lui & 0xFFFF) << 16) + low(word) + base
                    put(where, (lui & 0xFFFF0000) | (((value + 0x8000) >> 16) & 0xFFFF))
                high = []
                put(at, (word & 0xFFFF0000) | ((low(word) + base) & 0xFFFF))
            elif kind:
                raise Failure("unknown relocation %d" % kind)
    return image


class FirmwareCard:
    """The card side: the firmware sources built by host/build.sh."""

    def __init__(self, library, elf):
        self.lib = ctypes.CDLL(library)
        check(self.lib.card_init(elf, len(elf)) == 0, "card_init failed")

    def status(self):
        """What the sd2psx screen shows: (view, percent), opengate_view_t."""
        percent = ctypes.c_int()
        view = self.lib.card_status(ctypes.byref(percent))
        return ("none", "wait", "loading", "done", "failed")[view], percent.value

    def transaction(self, tx, clocks):
        rx = ctypes.create_string_buffer(clocks)
        overrun = self.lib.card_transaction(bytes(tx), len(tx), rx, clocks)
        if tx[:1] == b"\x8b":
            check(not overrun, "the card answered more bytes than the console reads: " + bytes(tx).hex())
        return rx.raw


class PlainCard:
    """An ordinary 8 MB card with an image made by make_pcsx2_mcd.py (data and ECC as stored)."""

    def __init__(self, image):
        check(len(image) == 16384 * 528, "unexpected image size")
        self.image, self.position, self.term = image, 0, 0xFF

    def transaction(self, tx, clocks):
        rx = bytearray(b"\xff" * (clocks + 300))
        if tx[:1] == b"\x81":
            cmd = tx[1]
            if cmd == 0x26:
                spec = struct.pack("<HHI", 512, 16, 16384)
                rx[2] = 0x2B
                rx[3:11] = spec
                rx[11] = 0
                for b in spec:
                    rx[11] ^= b
                rx[12] = self.term
            elif cmd == 0x27:
                self.term = tx[2]
                rx[3:5] = bytes((0x2B, self.term))
            elif cmd == 0x28:
                rx[2:5] = bytes((0x2B, self.term, self.term))
            elif cmd == 0x23:
                self.position = u32(tx, 2) * 528
                rx[7:9] = bytes((0x2B, self.term))
            elif cmd == 0x43:
                size = tx[2]
                data = self.image[self.position:self.position + size].ljust(size, b"\xff")
                self.position += size
                xor = 0
                for b in data:
                    xor ^= b
                rx[3] = 0x2B
                rx[4:4 + size] = data
                rx[4 + size:6 + size] = bytes((xor, self.term))
            else:
                rx[2:4] = bytes((0x2B, self.term))
        return bytes(rx[:clocks])


class Iop:
    SIO2, DMA = 0x1F808200, 0x1F801550
    STOP = 0x1FF000         # return address of call()
    STUBS = 0x1F2000
    HEAP = 0x90000
    SYSCLIB_MEMCPY = 0x8FE0  # overwritten by stage1, same address in all boot ROMs

    def __init__(self, rom, card):
        self.u = Uc(UC_ARCH_MIPS, UC_MODE_MIPS32 + UC_MODE_LITTLE_ENDIAN)
        self.u.mem_map(0, 0x200000)
        self.u.mem_map(0x1FC00000, 0x400000)
        self.u.mem_write(0x1FC00000, bytes(rom))
        self.u.mmio_map(0x1F800000, 0x10000, self._io_read, None, self._io_write, None)
        self.card, self.pages = card, []
        self.regs, self.fifo_in, self.fifo_out = {}, bytearray(), bytearray()
        self.stubs, self.by_name = {}, {}
        self.heap, self.clock = self.HEAP, 0
        self.ee = bytearray(32 << 20)
        self.dma, self.events, self.module = [], [], {}
        self.has_sio2man = True
        self.dex = False
        for base in (0, 0xA0000000):
            self.u.hook_add(UC_HOOK_CODE, self._stub, begin=base + self.STUBS, end=base + self.STUBS + 0xFFF)
        self._libraries()

    # memory and registers
    def read(self, address, size):
        return bytes(self.u.mem_read(address & PHYS, size))

    def write(self, address, data):
        self.u.mem_write(address & PHYS, bytes(data))

    def word(self, address):
        return u32(self.read(address, 4))

    def text(self, address):
        data = self.read(address, 256)
        return data[:data.index(0)]

    def reg(self, n, value=None):
        if value is None:
            return self.u.reg_read(REG[n])
        self.u.reg_write(REG[n], value & 0xFFFFFFFF)

    def arg(self, n):
        return self.reg(A0 + n) if n < 4 else self.word(self.reg(SP) + 4 * n)

    def call(self, address, *args, what):
        for i, value in enumerate(args):
            self.reg(A0 + i, value)
        self.reg(SP, 0x1E8000)
        self.reg(RA, self.STOP)
        try:
            self.u.emu_start(address, self.STOP, count=400000000)
        except UcError as error:
            raise Failure("%s: %s at 0x%x" % (what, error, self.u.reg_read(PC)))
        pc = self.u.reg_read(PC)
        check(pc == self.STOP, "%s hangs at 0x%x" % (what, pc))
        return struct.unpack("<i", struct.pack("<I", self.reg(V0)))[0]

    # kernel libraries
    def stub(self, library, ordinal):
        """Address of the function; functions without an implementation return 0."""
        library = {"xsio2man": "sio2man", "rsio2man": "sio2man"}.get(library, library)
        key = library, ordinal
        if key not in self.by_name:
            address = self.STUBS + 8 * len(self.by_name)
            self.write(address, JR_RA)
            self.by_name[key] = address
            self.stubs[address] = getattr(self, "%s_%d" % key, lambda: 0)
        return self.by_name[key]

    def _stub(self, _uc, address, _size, _data):
        function = self.stubs.get(address & PHYS)
        if function:
            self.reg(V0, function() or 0)

    def link(self, image, base, real=None):
        """Loads a relocated module and connects its imports."""
        at = bytes(image).find(struct.pack("<II", 0x41E00000, 0))
        while at >= 0:
            name = bytes(image[at + 12:at + 20]).rstrip(b"\0").decode()
            at += 20
            while u32(image, at):
                ordinal = u32(image, at + 4) & 0xFFFF
                target = (real or {}).get((name, ordinal)) or self.stub(name, ordinal)
                struct.pack_into("<II", image, at, 0x08000000 | target >> 2, 0)
                at += 8
            at = bytes(image).find(struct.pack("<II", 0x41E00000, 0), at)
        self.write(base, image)

    def _table(self, address, previous, name, version=0x101, **functions):
        exports = [functions.get("f%d" % i) or self.stub(name, i) for i in range(40)]
        self.write(address, struct.pack("<III8s40I", previous, 0, version, name.encode(), *exports))
        return address

    def _libraries(self):
        """Registered export tables: loadcore has replaced their magic with the previous table."""
        last = self._table(0x1000, 0, "sysmem")
        last = self._table(0x1E00, last, "loadcore")
        # sceSifRemoveCmdHandler: stage2 decodes its first instructions to find the handler table
        self.write(0x1400, struct.pack("<6I", 0, 0, 0x3C080000, 0x8D081500, 0x03E00008, 0))
        self.write(0x1500, struct.pack("<I", 0x1600))
        self.write(0x1618, struct.pack("<II", 0xAAAA0, 0xBBBB0))
        last = self._table(0x1800, last, "thbase")
        last = self._table(0x1900, last, "modload")
        last = self._table(0x1A00, last, "sifcmd", f11=0x1400)
        last = self._table(0x1B00, last, "sifman")
        last = self._table(0x1C00, last, "intrman")
        self.list_head = self._table(0x1D00, last, "sio2man", version=0x102)

    def hide_sio2man(self):
        """Variant without XSIO2MAN: boot.irx has to read the ELF as raw pages."""
        self.list_head = self.word(self.list_head)

    def loadcore_3(self):
        self.write(0x1300, struct.pack("<I", self.list_head))
        return 0x1300

    def sysmem_4(self):
        address = self.heap
        self.heap += (self.arg(1) + 0xFF) & ~0xFF
        return address

    def timrman_4(self):
        return 1

    def timrman_10(self):
        self.clock += 100
        return self.clock

    def thsemap_4(self):
        return 1

    def secrman_6(self):
        """SecrAuthCard: accepted. The card sees how it starts; only a retail one selects a key."""
        for tx in (b"\x81\xf3", b"\x81\xf7\x01", b"\x81\xf0\x00"):
            if tx[1] != 0xF7 or not self.dex:
                self.card.transaction(tx, 5)
        return 1

    def thbase_4(self):
        self.module["thread"] = struct.unpack("<5I", self.read(self.arg(0), 20))
        return 9

    def thbase_34(self):
        self.clock += 1000
        self.write(self.arg(0), struct.pack("<II", self.clock & 0xFFFFFFFF, 0))

    def sifman_7(self):
        for i in range(self.arg(1)):
            source, target, size, _ = struct.unpack("<4I", self.read(self.arg(0) + 16 * i, 16))
            check(not (source & 3 or target & 15 or size & 15) and target + size <= len(self.ee),
                  "bad SIF DMA 0x%x -> 0x%x size 0x%x" % (source, target, size))
            self.ee[target:target + size] = self.read(source, size)
            self.dma.append((target, size))
        return 7

    def sifman_8(self):
        return -1

    def sifman_21(self):
        return 0x10000000   # EE_PAYLOAD_BEACON_BIT

    def sifman_24(self):
        self.events.append("SMFLAG %x" % self.arg(0))

    def sifcmd_10(self):
        self.events.append("handler %x %x %x" % (self.arg(0), self.arg(1), self.arg(2)))

    def modload_10(self):
        header = self.read(self.arg(0), 52)
        size = u32(header, 32) + struct.unpack_from("<H", header, 48)[0] * 40
        self.module["irx"] = self.read(self.arg(0), size)
        return 5

    def modload_8(self):
        """StartModule(id, name, arglen, args, result): argv holds copies of the strings."""
        self.module["argv"] = [self.text(self.arg(1))]
        check(self.arg(2) == 0, "StartModule is called with arguments")
        check(self.arg(4) & 3 == 0 and self.arg(4), "StartModule has no place for the result")

    # string functions for the model mcman; memcpy is the one stage1 replaces
    def install_sysclib(self, original):
        self.write(self.SYSCLIB_MEMCPY, original)

        def memcpy(uc, address, _size, _data):
            if self.read(self.SYSCLIB_MEMCPY, 64) == original[:64]:
                self.write(self.arg(0), self.read(self.arg(1), self.arg(2)))
                self.reg(V0, self.arg(0))
                uc.reg_write(PC, self.reg(RA))
        for base in (0, 0xA0000000):
            at = base + self.SYSCLIB_MEMCPY
            self.u.hook_add(UC_HOOK_CODE, memcpy, begin=at, end=at)

    def sysclib_14(self):
        self.write(self.arg(0), bytes([self.arg(1) & 255]) * self.arg(2))
        return self.arg(0)

    def sysclib_20(self):
        self.write(self.arg(0), self.text(self.arg(0)) + self.text(self.arg(1)) + b"\0")
        return self.arg(0)

    def sysclib_22(self):
        a, b = self.text(self.arg(0)), self.text(self.arg(1))
        return (a > b) - (a < b)

    def sysclib_23(self):
        self.write(self.arg(0), self.text(self.arg(1)) + b"\0")
        return self.arg(0)

    def sysclib_27(self):
        return len(self.text(self.arg(0)))

    def sysclib_29(self):
        a, b = (self.text(self.arg(i))[:self.arg(2)] for i in (0, 1))
        return (a > b) - (a < b)

    def sysclib_30(self):
        size = self.arg(2)
        self.write(self.arg(0), self.text(self.arg(1))[:size].ljust(size, b"\0"))
        return self.arg(0)

    # SIO2
    def _transaction(self, control, tx):
        clocks = max(control >> 8 & 0x1FF, control >> 18 & 0x1FF)
        if control & 3 != 2:
            return b"\xff" * (control >> 18 & 0x1FF), False
        if tx[:2] == b"\x81\x23":
            self.pages.append(u32(tx, 2))
        return self.card.transaction(tx, clocks)[:control >> 18 & 0x1FF], True

    def _queue(self, controls, fifo, dma_in):
        """Runs the transactions of one transfer; returns FIFO data, DMA data, status."""
        out, dma_out, present = bytearray(), bytearray(), True
        for control in controls:
            if not control:
                break
            size = control >> 8 & 0x1FF
            if control & 0x10:
                tx, rest = dma_in[:size], dma_in[max(size, self.in_block):]
                dma_in = rest
            else:
                tx, fifo = fifo[:size], fifo[size:]
            rx, ok = self._transaction(control, bytes(tx))
            present &= ok
            if control & 0x20:
                dma_out += rx.ljust(self.out_block, b"\0")
            else:
                out += rx
        return out, dma_out, 0x1100 if present else 0x1D100

    def sio2man_25(self):
        """sio2_transfer(td)"""
        td = self.arg(0)
        w = struct.unpack("<37I", self.read(td, 148))
        controls, in_size, out_size, source, target = w[10:26], w[27], w[28], w[29], w[30]
        in_dma, out_dma = w[31:34], w[34:37]
        self.in_block, self.out_block = in_dma[1] * 4, out_dma[1] * 4
        out, dma, status = self._queue(controls, self.read(source, in_size) if in_size else b"",
                                       self.read(in_dma[0], self.in_block * in_dma[2]) if in_dma[0] else b"")
        if out_size:
            self.write(target, out[:out_size].ljust(out_size, b"\0"))
        if out_dma[0]:
            self.write(out_dma[0], dma[:self.out_block * out_dma[2]])
        self.write(td, struct.pack("<I", status))
        return 1

    def _io_read(self, _uc, offset, size, _data):
        address = 0x1F800000 + offset
        if address == self.SIO2 + 0x64:
            check(self.fifo_out, "read from the empty SIO2 FIFO")
            return self.fifo_out.pop(0)
        return self.regs.get(address, 0)

    def _io_write(self, _uc, offset, _size, value, _data):
        address = 0x1F800000 + offset
        self.regs[address] = value
        if address == self.SIO2 + 0x60:
            self.fifo_in.append(value & 255)
        elif address == self.SIO2 + 0x68:
            if value & 0xC == 0xC:
                self.fifo_in.clear()
                self.fifo_out.clear()
            if value & 1:
                self._start_sio2()

    def _start_sio2(self):
        block = self.regs.get(self.DMA + 4, 0)
        running = self.regs.get(self.DMA + 8, 0) & 0x01000000
        self.in_block, self.out_block = 0, (block & 0xFFFF) * 4
        controls = [self.regs.get(self.SIO2 + 4 * i, 0) for i in range(16)]
        out, dma, status = self._queue(controls, bytes(self.fifo_in), b"")
        self.fifo_out += out
        if dma:
            check(running and len(dma) == self.out_block * (block >> 16), "SIO2 DMA size does not match the transfer")
            self.write(self.regs[self.DMA], dma)
            self.regs[self.DMA + 8] &= ~0x01000000
        self.regs[self.SIO2 + 0x6C] = status

    # the OpenGate module
    def run_boot_irx(self, irx):
        loaded, config = self.module["irx"], irx.index(b"OGCONFIG") + 8
        self.module["config"] = struct.unpack_from("<3I", loaded, config)
        check(irx.startswith(loaded[:config] + bytes(12) + loaded[config + 12:]), "boot.irx is damaged in IOP RAM")
        image = relocate(irx[:config] + loaded[config:config + 12] + irx[config + 12:], 0x100000)
        self.link(image, 0x100000)
        argv = self.module["argv"]
        self.write(0x1F8000, struct.pack("<II", 0x1F8010, 0) + bytes(8) + argv[0] + b"\0")
        result = self.call(0x100000 + u32(irx, 24), len(argv), 0x1F8000, what="boot.irx _start")
        check(result == 0 and "thread" in self.module, "boot.irx did not start its thread")
        self.call(self.module["thread"][2], 0, what="boot.irx thread")


class Ee:
    HOOK = 0x81EF0020

    def __init__(self, ram):
        self.ram = ctypes.create_string_buffer(bytes(ram), 32 << 20)
        self.u = Uc(UC_ARCH_MIPS, UC_MODE_MIPS64 + UC_MODE_LITTLE_ENDIAN)
        for base in (0, 0x20000000):
            self.u.mem_map_ptr(base, 32 << 20, UC_PROT_ALL, ctypes.addressof(self.ram))
        for base, size in ((0x10000000, 0x10000), (0x11000000, 0x10000), (0x70000000, 0x4000)):
            self.u.mem_map(base, size)

    def reg(self, n, value=None):
        if value is None:
            return self.u.reg_read(REG[n]) & 0xFFFFFFFF
        self.u.reg_write(REG[n], value | (0xFFFFFFFF00000000 if value & 0x80000000 else 0))

    def check_hook(self, table, original):
        """The syscall table hook: passes interrupt and kernel callers through, takes over the first user syscall."""
        patched = sorted(n for n in range(0x80) if u32(self.ram, table + 4 * n) == self.HOOK)
        wanted = [n for first in (0x04, 0x14, 0x28, 0x4C, 0x64) for n in range(first, first + 4)]
        check(patched == wanted, "patched syscalls: %s" % patched)
        # The code after the two calls through the table, same in all boot ROMs: 0x304 and 0x360.
        frame, user, interrupt = 0x80000, 0x80070000, 0x80070020
        self.ram[0x70000:0x70004], self.ram[0x70020:0x70024] = bytes.fromhex("0800ba8f"), bytes.fromhex("0400ba8f")

        def enter(number, word4, back):
            self.ram[frame + 4:frame + 12] = struct.pack("<II", word4, 0x00101234)
            self.reg(V1, number * 4)
            self.reg(SP, 0x80000000 | frame)
            self.reg(RA, back)
            stop = {back, u32(original, 4 * number)}
            seen = []

            def code(uc, address, _size, _data):
                if address & 0xFFFFFFFF in stop:
                    seen.append(address & 0xFFFFFFFF)
                    uc.emu_stop()
            hook = self.u.hook_add(UC_HOOK_CODE, code)
            self.u.emu_start(0xFFFFFFFF00000000 | self.HOOK, 0, count=1000)
            self.u.hook_del(hook)
            check(seen, "the syscall hook hangs")
            return seen[0]
        for number in wanted:
            for what, word4, back in (("interrupt", 0x80012345, interrupt), ("user interrupt handler", 0x00258744, interrupt),
                                      ("kernel thread", 0x80012345, user)):
                check(enter(number, word4, back) == u32(original, 4 * number), "%s: syscall 0x%x is not passed through" % (what, number))
        check(enter(0x64, 0x01FFF000, user) == user, "the user syscall is not taken over")
        check(u32(self.ram, frame + 8) == 0x01EF0000, "the syscall does not return to ee_handoff")
        check(self.ram[table:table + 0x200] == original, "the syscall table is not restored")

    def run(self):
        """ee_handoff from its user entry to the final ExecPS2: (entry, argv[0])."""
        state = {"exec": []}

        def smflag(_uc, _access, _address, _size, _value, _data):
            self.u.mem_write(0x1000F230, struct.pack("<I", 0x8000))

        def syscall(_uc, number, _data):
            check_ok = number == 17
            state["pc"] = self.u.reg_read(PC) if check_ok else None
            self.u.emu_stop()
        self.u.hook_add(UC_HOOK_MEM_READ, smflag, begin=0x1000F230, end=0x1000F233)
        self.u.hook_add(UC_HOOK_INTR, syscall)
        pc = 0x01EF0000
        for _ in range(60):
            state["pc"] = None
            self.u.emu_start(pc, 0, count=60000000)
            check(state["pc"] is not None, "ee_handoff hangs or traps at 0x%x" % self.u.reg_read(PC))
            number, pc = self.reg(V1), state["pc"]
            if number == 7:
                pc = self.reg(A0)
                state["exec"].append(pc)
                if len(state["exec"]) == 2:
                    check(self.reg(A0 + 2) == 1, "argc is %d" % self.reg(A0 + 2))
                    name = self.ram[u32(self.ram, self.reg(A0 + 3)):][:64]
                    return pc, name[:name.index(0)].decode()
            self.reg(V0, 0x70004000 if number == 60 else 1)
            self.u.ctl_remove_cache(0, 32 << 20)
        raise Failure("ee_handoff made too many syscalls")
