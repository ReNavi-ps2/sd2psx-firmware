#!/usr/bin/env python3
"""Turns the ps2sdk mcman into a model of the boot ROM XMCMAN for the OpenGate test.

ps2sdk mcman is a reimplementation with the same FAT, directory, cache and ECC
logic. Changed here: its out-of-bounds check in mcman_correctdata is removed
(the boot ROM has none, that is the exploited bug), and the functions listed in
sony_layout.S move to assembly. usage: patch.py MCMAN_DIR
"""
import re
import sys


def sub(text, old, new, count=1):
    if text.count(old) != count:
        sys.exit("patch.py: %d matches instead of %d: %s" % (text.count(old), count, old.strip()[:60]))
    return text.replace(old, new)


root = sys.argv[1]
path = root + "/src/main.c"
s = open(path).read()
s, n = re.subn(r"\t+// Unofficial: return error if out of bounds\n\t+if \(xor2 >= 0x80\)\n\t+return -3;\n", "", s)
if n != 1:
    sys.exit("patch.py: ECC bounds check not found")
# The boot ROM corrects the data; this source flips the bit in the ECC bytes instead.
s = sub(s, "p[xor2] ^= 1 << (xor0 >> 4);", "((u8 *)buf)[xor2] ^= 1 << (xor0 >> 4);")
s = sub(s, "static u8 mcman_cachebuf[MAX_CACHEENTRY * MCMAN_CLUSTERSIZE];", "extern u8 mcman_cachebuf[];")
s = sub(s, "static McCacheEntry mcman_entrycache[MAX_CACHEENTRY];",
        "extern McCacheEntry mcman_entrycache[];\n"
        "extern int og_read_pages(int port, int slot, int page, McCacheEntry *mce, int count);")
s = sub(s, "void mcman_initcache(void)\n{", "void og_initcache(void)\n{")
start = s.index("int McReadPage(int port, int slot, int page, void *buf)")
end = s.index("\n}\n", start) + 3
s = s[:start] + """/* One attempt of McReadPage: 1 = the page is accepted, 0 = read it again. */
int og_check_page(int port, int slot, void *buf, u8 *ecc, int retry)
{
	static int ecres;
	MCDevInfo *mcdi = &mcman_devinfos[port][slot];
	int i, r;

	if (retry == 0)
		ecres = sceMcResSucceed;
	if (!(mcdi->cardflags & CF_USE_ECC))
		return 1;
	if (ecc[mcman_sparesize(port, slot) - 1] == ((mcdi->cardflags & CF_ERASE_ZEROES) ? 0x0 : 0xFF))
		return 1;
	for (i = 0; i < 4; i++) {
		r = mcman_correctdata((u8 *)buf + i * 128, ecc + i * 3);
		if (r < ecres)
			ecres = r;
	}
	return ecres == sceMcResSucceed || (retry == 4 && ecres >= sceMcResNoFormat);
}
""" + s[end:]
start = s.index("\t\tfor (i = 0; i < mcdi->pages_per_cluster; i++) {\n\t\t\tr = McReadPage(port, slot, (cluster * mcdi->pages_per_cluster) + i,")
end = s.index("\n\t\t}\n", start) + 5
s = s[:start] + """		if (og_read_pages(port, slot, cluster * mcdi->pages_per_cluster, mce, mcdi->pages_per_cluster))
			return -21;
""" + s[end:]
open(path, "w").write(s)

path = root + "/src/mcsio2.c"
s = open(path).read()
s = sub(s, "int mcman_readpage(int port, int slot, int page, void *buf, void *eccbuf)\n{",
        "int og_readpage(int port, int slot, int page, void *buf, void *eccbuf)\n{", s.count(
        "int mcman_readpage(int port, int slot, int page, void *buf, void *eccbuf)\n{"))
s = sub(s, "memcpy(pecc, &p[0x94 + ((count + (count << 3)) << 4)] , mcman_sparesize(port, slot));",
        "for (i = 0; i < mcman_sparesize(port, slot); i++)\n"
        "\t\t\tpecc[i] = p[0x94 + ((count + (count << 3)) << 4) + i];")
open(path, "w").write(s)

path = root + "/Makefile"
s = open(path).read()
open(path, "w").write(sub(s, "    mcsio2.o \\\n", "    mcsio2.o \\\n    sony_layout.o \\\n"))
