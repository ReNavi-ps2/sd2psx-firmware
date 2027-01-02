# OpenGate — Built-in PS2 Bootloader for sd2psx-firmware

OpenGate is a built-in virtual **8 MB** memory card (`16,384` pages) inside RP2040 firmware (`sd2psXtd` / `ReNavi`) that starts an ELF on PlayStation 2 without installing `FreeMcBoot` on a card. On `sd2psx` the ELF is `PSBBN/BB_MMCE.ELF` from the microSD card; on a regular memory card it is stored in the card image. This document calls it `BOOT.ELF` in both cases.

Installation and first steps are in [README.md](README.md). Confirmed on a real SCPH-70008 (BootROM 2.00, sd2psx, MMCE), see section 6.

This branch (`opengate-renavi`) is synchronized with **ReNavi** (`sd2psx-firmware`) and reworked relative to `amxcs/OpenGate`: hardcoded `ROMVER` offset tables have been removed, all IOP/EE addresses are resolved dynamically by signature, donor `base_card_pages.bin` and `0x80000000` shadow pages have been removed in favor of a pure synthetic 8 MB generator, noisy SD debug logs are disabled by default, and flash usage is sharply reduced.

---

## 1. Key Differences from `amxcs/OpenGate`

| Area | `amxcs/OpenGate` | This Branch |
| --- | --- | --- |
| `ROMVER` dependence | Version-specific offset tables, profiles, and probes | **ROMVER-free**: dynamic signature lookup across BootROMs |
| Card image size & source | 64 MB donor `base_card_pages.bin` | **Synthetic 8 MB** (`16,384` pages) from `gen_builtin_data.py` |
| `opengate_builtin_data.inc` | 1,468 pages (~483 KB blob) | **89 pages (~23 KB blob)** — ~460 KB Flash saved, zero shadow pages |
| `boot.irx` size | 16,821 bytes | **10,297 B** (21 pages, MMCE) / **6,185 B** (13 pages, `OPENGATE_NO_MMCE`) |
| SD debug logging | `OGLOG.TXT` / `GATEB/OB2*.BIN` enabled | Off by default (`OPENGATE_DEBUG_LOGS=OFF` → `OPENGATE_QUIET=1`) |
| Cross-core flags | Plain booleans | `__atomic_load_n` / `__atomic_store_n` for `opengate_active` and `opengate_pending` |
| Upstream base | Older `sd2psXtd` 1.5.0 | Merged with `renavi/main` (`06af472`) |

---

## 2. Boot Architecture

```mermaid
flowchart TD
    A["PS2 BootROM (OSDSYS / XMCMAN / MCMAN)"] -->|"Reads virtual 8 MB card"| B["RP2040: opengate_builtin.c"]
    B -->|"Root directory walk (51 = ECC trigger, 80 = fake descriptors, 16316..16317 = stage1)"| C["stage1.S @ 0x00008FE0 (sysclib)"]
    C -->|"Finds sysmem (first registered library) -> AllocSysMemory"| D["stage2_trampoline.S (pages 16340..16343)"]
    D -->|"Restores 0x8FE0 from pages 16330..16331"| D
    D -->|"Finds mcman_initcache (0x2409ffff, 0x24080023) -> DESCRIPTORS/BUFFERS"| D
    D -->|"Walks the LOADCORE library list"| D
    D -->|"Scans ROMDIR -> KERNEL -> SyscallTable"| E["ee_handoff.S @ 0x01EF0000 / 0x81EF0020"]
    D -->|"Loads boot.irx (pages 16288..)"| F["boot.irx (IOP)"]
    E -->|"Hooks first user-space syscall (passes calls from the kernel and interrupts)"| G["mini_loader @ 0x00084000"]
    F -->|"Raw pages 86..16287 (7.89 MB) or optional MMCE on sd2psx"| H["Loads BOOT.ELF"]
    F -->|"Reads page 16351 (OPENGATE_HANDOVER_PAGE)"| I["RP2040 switches back to normal card"]
    G --> H
```

---

## 3. Virtual Memory Card Page Map (8 MB)

Generated synthetically by `ps2_boot/gen_builtin_data.py` — no donor `base_card_pages.bin` and no `0x80000000` shadow pages.

| Pages | Purpose |
| --- | --- |
| `0` | Standard 8 MB Sony PS2 superblock (`8,192` clusters, `16,384` pages) |
| `16..17` | Indirect FAT cluster (`ifc_cl = 8`) |
| `18..81` | FAT clusters of the synthetic 21-cluster root directory |
| `51` | ECC correction trigger (syndrome `0x70, 0xBA, 0xC5`, bytes generated in `opengate_ecc_layout.h`) |
| `80` | Fake `MCMAN` cache descriptor table redirecting to `0x00008FE0` (`sysclib`) |
| `81` | FAT entries of clusters `8064..8191`; the entry of cluster `8115` points to stage1 |
| `86..16287` | `BOOT.ELF` payload (**16,162 usable pages = 7.89 MB** via O(1) mapping skipping the 20 two-page rootdir clusters `594..595` .. `10322..10323`; up to 29 MB via optional MMCE on `sd2psx`) |
| `16288..` | `boot.irx` (10,297 B / 21 pages for `sd2psx` MMCE; **6,185 B / 13 pages** for regular 8 MB card `OPENGATE_NO_MMCE`) |
| `16312..16313` | Directory cluster `8115`, the last one before stage1 |
| `16316..16317` | `stage1.bin` (1,024 bytes, cluster `8117`) |
| `16330..16331` | Backup of original 1,024 bytes of `sysclib` (`IOP 0x8FE0..0x93DF`) |
| `16340..16343` | `stage2_trampoline.bin` (1,856 bytes) |
| `16351` | `OPENGATE_HANDOVER_PAGE` — signals RP2040 to return to the normal card |
| `16352..16383` | Standard 8 MB backup blocks `1022..1023` (untouched) |

### Why the pages are where they are

`XMCMAN` keeps 36 one-kilobyte cluster buffers followed directly by their 16-byte descriptors. With a cold cache, cluster load `N` (counted from 0) goes to buffer `N`. The exploit depends on the exact order of loads during the root directory walk:

1. The trigger page has to be the **second page of load 35**. The ECC correction then writes `0x45` bytes past the end of the last buffer and flips bit 15 of the data pointer in descriptor 4. The pointer now points at the descriptor table itself. (The page is retried five times; an odd number of flips leaves the bit changed.)
2. The page with the fake descriptors has to be the first page of **load 39**, the one that reuses descriptor 4. It overwrites the table, and all buffers now point to `0x8FE0`.
3. The second page of the same FAT cluster is therefore written to `0x91E0`, and the FAT entry is read from there. The directory cluster that uses it needs a **FAT offset of 128 or more**; it links to the stage1 cluster, which is loaded to `0x8FE0`.

A directory cluster and its FAT cluster are normally loaded in pairs, which would put FAT clusters on even loads only. Directory clusters `0` and `1` share one FAT cluster to shift this by one. Any change of the chain in `gen_builtin_data.py` must keep these numbers.

### Developer consoles (DTL-H)
OpenGate on sd2psx supports both kinds of developer consoles described here, old and usual, with the same firmware file. An ordinary memory card can boot only the usual kind. Checked in the boot test, not yet on a console.

#### How they differ from retail consoles
The BootROM of a developer console (`D` as the sixth character of ROMVER, DEX below) is almost the retail one of the same version. `KERNEL`, `MCMAN` and `XMCMAN` are identical. `SECRMAN`, the module that authenticates memory cards, is always different; the rest is logos, boot lists and version strings, in some versions also the PS1 driver, and `OSDSYS` in 2.20.

| | Retail | DEX, usual | DEX, old |
| --- | --- | --- | --- |
| `SECRMAN` | `secrman_for_cex` | `secrman_for_dex` | `secrman_for_tool` |
| Found in | all retail BootROMs | `0120ED` and `0150AD`/`0150ED` with a build date in 2003, all from 1.70 on | `0110AD` (DTL-H30001), `0120ED` of 2000-09-02 (DTL-H30002), `0150JD` of 2001-01-18 |
| Selects the card key (command `0xF7`) | yes | no, the card stays on the developer key | no |
| Starts KELF files (FreeMcBoot and the like) | yes | yes, with developer keys | no: there is no decryption code |
| Size in IOP memory | `0x3400` | `0x3400` | `0x1C00` |
| `XMCMAN` in memory | usual address | usual address | `0x1800` lower |

ROMVER does not tell the two DEX kinds apart: both `0120ED` BootROMs report `0120ED20000902`. The date in `EXTINFO` does (PS2Ident shows it as *Boot EXTINFO*): `20000902` is the old kind, `20030110` the usual one. BootROMs 1.00 and 1.01 are not supported on any console.

**FreeMcBoot on old DEX.** It is a KELF. `secrman_for_tool` has no functions to decrypt one and does not register them in `MODLOAD`, so the loader of the BootROM returns an error (`-201`) for every KELF. Another card or a new installation does not help. OpenGate does not use KELF files.

#### Why old DEX need their own variant of the exploit
Cache buffer 4 is where the chain above begins. These are the addresses for BootROM 1.20:

| | Retail and usual DEX | Old DEX |
| --- | --- | --- |
| `XMCMAN` | `0x4EF30` | `0x4D730` |
| Descriptor table | `0x68F30` | `0x67730` |
| Buffer 0 | `0x5FF30` | `0x5E730` |
| Buffer 4 | `0x60F30`, bit 15 clear | `0x5F730`, bit 15 set |
| Buffer 4 with bit 15 flipped | `0x68F30`: the table | `0x57730`: code of `XMCMAN`, the retail variant does not work |
| Buffer 0 with `0x39000` flipped | `0x66F30`: buffer 28, not used any more | `0x67730`: the table |

The addresses for old DEX are calculated from the module sizes. The same calculation gives the known addresses of the retail BootROMs.

#### How OpenGate works on DEX
1. **Recognition.** The firmware sees an authentication without `0xF7` and treats the console as DEX (`ps2_mc_auth_is_dex()`). This needs the card type **Retail** in the settings. Old and usual DEX send the same commands, so the firmware serves both at once.
2. **Trigger.** `MCMAN` reads page `51` five times, because it retries after every correction. One ECC flips one bit, and each read gets its own ECC (`DEX_FLIPS` in `gen_builtin_data.py`): four flips in descriptor 0 (`0x39000`) and one in descriptor 4 (`0x8000`).
3. **Table.** Load 36 (pages `8786..8787`) goes to buffer 0. Its first page is replaced with the fake descriptors (page `80`), the second with the original bytes of `sysclib`, because on old DEX it is written over them.
4. **Fork.** The next page shows what happened (`opengate_map_page()` in `ps2_mc_commands.c`):
   - page `52`, the FAT page of this cluster: the table was not hit. This is a usual DEX, and the chain goes on through descriptor 4 as on a retail console;
   - any other page: the table was hit. This is an old DEX. All buffers now point to `0x8FE0`, so the cluster asked for is replaced with `stage1` (pages `16316..16317`).
5. From `stage1` on, everything is the same as on a retail console.

On BootROMs from 1.70 on, descriptor 0 points into the code of `XMCMAN` after the flips instead of buffer 28, and one cluster is written there. The boot test passes with it.

Retail consoles get exactly the same bytes as before. An ordinary memory card has a fixed ECC, the same for all five reads, so it does not boot old DEX.

---

## 4. Components

### 4.1. `ps2_boot/stage1.S`
- Placed at `0x00008FE0` (`sysclib`).
- Accepts caller return address `$t1` anywhere in `0x00040000..0x0007FFFF`; the stack frame check matches `MCMAN 2.03` (BootROM `1.10–2.50`, retail, DEX and arcade), not `MCMAN 1.01`.
- Contains absolute addresses, so it must be **linked** at `0x8FE0`, not just assembled.
- Reads the raw page-reader target directly from the caller's `jal` instruction instead of a `ROMVER` table.
- Finds the `sysmem` export table by its name and a zero first word, and calls `AllocSysMemory` (ordinal 4). `LOADCORE` replaces the magic `0x41c00000` of every registered table with a pointer to the previous one, so the magic cannot be searched for in a running system.

### 4.2. `ps2_boot/stage2_trampoline.S`
- Reads `boot.irx` from pages `16288..` and the `0x8FE0` backup from pages `16330..16331`.
- Restores the original 1,024 bytes of `sysclib` at `0x8FE0`.
- Scans for `mcman_initcache` (`0x2409ffff, 0x24080023`) and decodes `DESCRIPTORS` and `BUFFERS` (36 cache entries).
- Walks the `LOADCORE` library list (`GetLoadcoreInternalData()`) to locate active `intrman`, `sifman`, `sifcmd`, and `modload`.
- Finds `LOADCORE` by its name and its pointer to `sysmem`.
- Saves the `0x80000003` handler from `sifcmd` (ordinal 11).
- Writes the page reader and this handler into `og_config` inside the `boot.irx` image, then calls `StartModule(id, "", 0, "", &result)`. `StartModule` can only pass strings.
- The IOP has no load interlock: the instruction after a load must not use the loaded register. Emulators do not show this fault, so the Makefile checks `stage1` and `stage2` for it (`gen_inc.py hazards`).
- Scans `ROMDIR -> KERNEL -> SyscallTable` and DMAs `ee_handoff` plus 5 `SyscallTable` slices (`+0x010, +0x050, +0x0A0, +0x130, +0x190`) to EE RAM.

### 4.3. `ps2_boot/boot_irx/src/ee_handoff.S`
- Linked at `0x01EF0000`: `_start` at `0x01EF0000`, `kernel_syscall_hook` at `0x81EF0020`.
- Passes through calls from the kernel and from interrupt handlers. Handlers of `OSDSYS` are in user memory, so their return address looks like a user one; the hook tells them by the code at `$ra`: `lw $k0,8($sp)` after `syscall n`, `lw $k0,4($sp)` after `syscall -n` (same in all dumps).
- On the first user-space syscall, restores `SyscallTable` and executes `eret` to `0x01EF0000`.
- Includes a pure-assembly `mini_loader` at `0x00084000` (no external `sdk_loader.bin` blob).

### 4.4. `ps2_boot/boot_irx/src/main.c`
Two variants are built from the same source:
- **`OPENGATE_NO_MMCE` (regular 8 MB memory card, `6,601` B / 13 pages)**: strips `mmce_reader.h` and `mmce_transport.h`, skips MMCE probing/timeout and the `OPENGATE_HANDOVER_PAGE` read, and reads `BOOT.ELF` directly via `READ_RAW_PAGE` with the O(1) `elf_logical_to_phys()` mapping across pages `86..16287` (**7.89 MB**).
- **MMCE (`sd2psx`, `12,217` B / 24 pages, the most that fits)**: opens `/PSBBN/BB_MMCE.ELF` through MMCE (`XSIO2MAN >= 0x102`, files up to 29 MB). Without `XSIO2MAN` or an MMCE answer it reads the same file as raw card pages. It passes `mmce0:`/`mmce1:/PSBBN/BB_MMCE.ELF` as `argv[0]` and reads `OPENGATE_HANDOVER_PAGE` (`16351`) once complete.
  `mmce_stream()` reads each segment with commands of 256 KB into two 16 KB buffers. While a 4 KB packet comes from the card, the previous buffer goes to the EE by SIF DMA and the CPU sums the previous packet. The raw page path stays simple: one page at a time.

### 4.5. RP2040 Firmware (`src/ps2/`, `sd2psx` only)
- Only needed when running OpenGate from `sd2psx` (not used on a regular physical 8 MB card).
- `opengate_builtin.{c,h}`: streams the synthetic 8 MB virtual card pages, `boot.irx`, and `BOOT.ELF` (using the inverse `elf_phys_to_logical()` mapping) without buffering 8 MB in RAM.
- `ps2_cardman.c`: atomic `opengate_active` and `opengate_pending` flags; mounts `PS2_CARD_SIZE_8M`.
- If the boot stops half way, the normal card comes back by itself: 2 s after the trigger page when `boot.irx` was not requested, 10 s after the last access when the loader hangs, 15 s when the trigger page was never read.
- `card_emu/ps2_mc_commands.c`: dynamically injects the ECC bytes of page `51` from `opengate_ecc_layout.h`.
- `card_emu/ps2_mc_data_interface.c`: spin wait increased from `500000U` to `5000000U`.
- CMake options:
  - `OPENGATE_BIOS220_AUTH_RESET=ON` — two-phase reset detection.
  - `OPENGATE_DEBUG_LOGS=OFF` — disables SD writes to `BOOT/OGLOG.TXT` / `GATEB/OB2*.BIN`. The `-debug.uf2` builds do not contain these logs.
  - `OPENGATE_USB_LOG=OFF` — with `ON`, the same text is also printed to the USB serial port (USB mode *Serial*, open the terminal before switching the console on).

---

## 5. MMCE (`sd2psx`) vs Regular 8 MB Memory Card

| Behavior | `sd2psx` (MMCE) | Regular 8 MB Memory Card |
| --- | --- | --- |
| `BOOT.ELF` transport | **MMCE** (`XSIO2MAN >= 0x102`, large chunk reads from `sd:/PSBBN/BB_MMCE.ELF`); falls back to raw `86..16287` without `XSIO2MAN` or an MMCE answer | Always **raw `MCMAN` page reads** from pages `86..16287` |
| `argv[0]` | `mmce0:/PSBBN/BB_MMCE.ELF` (`mmce1:` in slot 2) | `mc0:/BOOT/BOOT.ELF`. ReNavi loaders choose the root device by file name, so with this name they look for the hard disk |
| Max `BOOT.ELF` size | Up to **29 MB** (via MMCE), **7.89 MB** as raw pages | Up to **7.89 MB** (`16,162` pages) |
| Handover (`page 16351`) | RP2040 switches Slot 1 back to your normal virtual card automatically after loading `BOOT.ELF`, or when the boot stalls | No-op; card stays mounted as the boot card |
| Saves & PS2 Browser | Full normal card in Slot 1 after boot; OpenGate re-arms on every cold boot / reset | Keep saves on **Slot 2** (or unplug after boot); browsing Slot 1 triggers the ECC page again |
| ECC trigger (`page 51`) | Injected dynamically by RP2040 firmware (`ps2_mc_commands.c`) | Stored statically in flash; must be written using MCA raw 528-byte/page restore |
| Updating `BOOT.ELF` | Replace `PSBBN/BB_MMCE.ELF` on the microSD card (`BOOT/BOOT.ELF` is not used by this branch) | Rebuild the 8 MB image with `make_pcsx2_mcd.py` and re-flash via MCA |

---

## 6. BootROM Compatibility (102 Dumps)

The chain was executed in an emulator with the real `MCMAN`, `SYSCLIB` and `KERNEL` data of each BootROM: card detection, `stage1`, `stage2`, `boot.irx`, SIF DMA and `ee_handoff` up to the final `ExecPS2`, with the ELF compared byte by byte in EE memory. The card side was the firmware code itself, and the ELF was read over MMCE and as raw pages. The kernels and the other IOP modules were stubs, and timing and card authentication were not modelled, so this does not replace a test on a console: the first run on one found four more faults (library search, `StartModule` arguments, the syscall hook, load delays). The model now covers the first three, the build checks the last. The test is in [tests/opengate](tests/opengate/README.md).

Runs with the real Sony modules:

| System | Result |
| --- | --- |
| SCPH-70008, sd2psx, MMCE, `BB_MMCE.ELF` (4.9 MB) | ReNavi Linux boots; 3.7 s from the first card read to the loaded ELF (7 s before `mmce_stream()`), the normal card returns |
| The same, self-extracting `BB_MMCE.ELF` (LZ4, 1.9 MB) | 1.9 s, and 0.09 s to unpack |
| PCSX2, 57 retail BootROMs 1.10–2.50, 8 MB card image | the test ELF starts on all |
| PCSX2, 9 developer BootROMs, **ordinary 8 MB card image** (not sd2psx) | 6 start. `0110AD` and `0120ED` of 2000-09-02 cannot start from an ordinary card, only from sd2psx (section 3). `0220AD` of 2005-06-20 does not start, reason unknown |
| PCSX2, `0100J`, `0101J`, DESR `0180J` and `0210J` | do not start, as expected |

| Dumps | Result |
| --- | --- |
| 80 with `XMCMAN` (`1.10`–`2.50`, retail and DEX) | Pass on sd2psx: MMCE and raw pages. Both images for a regular card pass too, except on `0110AD`, `0120ED` of 2000-09-02 and `0150JD` |
| 7 arcade (`0100TZ`, `MCMAN 2.03`) | One dump tried: passes for every likely `MCMAN` load address; the real address is unknown |
| 10 with `MCMAN 1.01` (`0100`/`0101`, DESR `0180`/`0210`, PS3 `0220JD20121227`) | **Not supported**: the page reader has a different stack frame, `stage1` does not hook it |
| 5 damaged dumps (`0170EC` x2, `0200EC`, `0220EC`, `0230EC`) | Not testable; the same versions pass from intact dumps |

---

## 7. Building

### Generate OpenGate Data (`ps2_boot/`)
Rebuilds `stage1`, `stage2`, `ee_handoff`, both `boot.irx` variants and all generated `.inc` files:

```sh
podman run --rm -v "$PWD":/src -w /src/ps2_boot ghcr.io/ps2homebrew/ps2homebrew:main make
```

### Build RP2040 Firmware (`sd2psx.uf2`)
```sh
podman run --rm -v "$PWD":/src -w /src ghcr.io/sd2psxtd/sd2psxtd-dev:latest sh -c \
  'cmake -B /tmp/fw-build -DCMAKE_BUILD_TYPE=Release -DVARIANT=SD2PSX -G "Unix Makefiles" && cmake --build /tmp/fw-build -j4'
```

For a build with the boot log see section 10.

### Host Unit Tests
```sh
sh tests/ps1/run_tests.sh && sh tests/mca/run_tests.sh && sh tests/extent_map/run_tests.sh && sh tests/saves/run_tests.sh
```

### OpenGate Boot Test
Boots the built-in card in an emulator, from card detection to the start of the ELF. No BIOS is needed, and GitHub Actions runs the same test on every push. With your own BootROM dumps it also checks the real `XMCMAN` of each console. Run it after every change in `ps2_boot/`; see [tests/opengate/README.md](tests/opengate/README.md).

```sh
pip install -r tests/opengate/requirements.txt
sh tests/opengate/run_tests.sh                       # without a BIOS
sh tests/opengate/run_tests.sh --roms path/to/dumps
```

---

## 8. Testing in PCSX2

The fixed 8 MB layout has not been run in PCSX2 yet; the earlier runs only showed that the root directory is read. A run counts as successful when the ELF starts, not when the card is mounted.

No physical memory card or `sd2psx` hardware is required. Generate an **8 MB** raw `.ps2` image (`8,650,752` bytes, 528 bytes/page: 512 data + 16 ECC/spare):

```sh
python3 ps2_boot/make_pcsx2_mcd.py path/to/BOOT.ELF "$HOME/Library/Application Support/PCSX2/memcards/opengate_test.ps2"
```

### DEX / Arcade KeyStore Note
Upstream `PCSX2-magicgate-arm64.app` originally hardcoded `readAndDecryptKeyStore(1)` (CEX retail keys) in `CDVD.cpp:1270` and ignored `data == 0` in `MemoryCardProtocol::AuthKeySelect()`. The local fork now selects `KeyStore` by `BiosConsoleType` (`romver[5]`: `'D'` → `0` DEX, `'Z'` → `3` Arcade, else `1` CEX) and handles `data == 0` → `dex_key`.

---

## 9. Installing on a Regular 8 MB PS2 Memory Card (Non-sd2psx)

> **Card size requirement:** OpenGate uses a synthetic **8 MB** layout (`16,384` pages), so it fits directly on standard **official 8 MB Sony PS2 memory cards**.

### Step 1 — Download or build the 8 MB image
- Download `opengate-8mb-card.zip` from **GitHub Actions** artifacts / **Releases** (contains `opengate-8mb-mc-base.bin`, the `OPENGATE_NO_MMCE` image, `opengate-8mb-mmce-base.bin` and `make_pcsx2_mcd.py`). Both base images contain no ELF and are only useful for tests; images made before 2027-01-01 do not boot (wrong page layout before `24ebeb6`, then spare bytes that made MCMAN skip the ECC check), **or**
- Build directly with your `BOOT.ELF` (max **7.89 MB** on a physical 8 MB card; pass `--mmce` only if you want the MMCE build instead):

```sh
python3 ps2_boot/make_pcsx2_mcd.py path/to/BOOT.ELF opengate-8mb.bin
```

To generate a base image without an embedded ELF:

```sh
python3 ps2_boot/make_pcsx2_mcd.py opengate-8mb-base.bin
```

### Step 2 — Flash with Memory Card Annihilator (MCA)
1. Copy `opengate-8mb.bin` to a USB drive.
2. Launch **Memory Card Annihilator (MCA)** on a PS2 with existing homebrew access (e.g. `wLaunchELF`, `FreeDVDBoot`, `FreeMcBoot`).
3. Select the target **8 MB** memory card slot → **Restore MC image** → choose `opengate-8mb.bin`.
4. **Important:** You must use raw image restore (528 bytes/page) so MCA writes the custom ECC bytes on page `51`. Copying files via the PS2 Browser or `wLaunchELF` will **not** work.

### Recovery
The card is not damaged physically. To return it to normal use at any time, format it with **Memory Card Annihilator (MCA)**.

---

## 10. Boot Log

The screen of the sd2psx shows the state in every build:

| Text | Meaning |
| --- | --- |
| `Waiting for the PS2` | the built-in card waits for the console. The screen stays during the exploit, because a redraw takes time on the core that serves the card |
| `Loading 40%` | `BB_MMCE.ELF` is being read |
| `Started in 6.9 s` | the ELF was sent to the console; time from the first card read. Shown for 15 s |
| `Not started` | the reason is one of the lines below |
| `Copy BB_MMCE.ELF to PSBBN/ on SD` | `PSBBN/BB_MMCE.ELF` was not found or is larger than 29 MB |
| `Not read fully` | the console did not walk the root directory to the end |
| `Exploit failed` | the cache was in a different state, or this `MCMAN` is not supported |
| `Bad BB_MMCE.ELF`, `ELF read error` | the ELF is not valid, or could not be read |
| `Err: ...`, `Loader stopped` | the loader stopped; the log shows the exact checkpoint |

The normal and `-debug` builds contain no OpenGate log. GitHub Actions also makes `sd2psx-opengate-usblog.uf2` (SD2PSX only), which has the log on the SD card and on USB. To build it yourself (section 7), add one of these options to the `cmake` command:

| Option | Where the log goes |
| --- | --- |
| `-DOPENGATE_DEBUG_LOGS=ON` | `BOOT/OGLOG.TXT` on the SD card. The `BOOT` folder must exist, otherwise the file is `OGLOG.TXT` in the root |
| `-DOPENGATE_USB_LOG=ON` | the same file and the USB serial port |

For the USB port, turn MCA mode off in the sd2psx settings, connect the sd2psx to the computer and open the terminal before switching the console on. The text is written only while the card is idle, so it arrives in portions. Lines printed before the terminal was opened are only in the file. Card reads are logged for 90 s from the first one, so the sd2psx can wait for the console on USB power.

A successful boot looks like this (`OG` lines are reads from the built-in card):

| Pages | Stage |
| --- | --- |
| root directory, then `51` five times | the card is read, the ECC error is delivered |
| `80..81`, `16316..16317` | the exploit works, `stage1` is loaded |
| `16340..16343` | `stage1` runs and loads `stage2` |
| `16288..16311`, `16330..16331` | `stage2` loads `boot.irx` and the `sysclib` backup |
| `16360..16364` | `stage2` checkpoints: libraries found, DMA started, DMA done, `boot.irx` loaded, `boot.irx` started |
| `16365..16368` | `boot.irx` checkpoints: thread runs, EE hook called from an interrupt, EE hook called by the program, EE ready |
| `16370` | the ELF is open over MMCE (`16371`: no MMCE answer, raw pages follow) |
| `86..` | only when the ELF is read as raw pages; an MMCE load is not listed page by page |
| `16351` | the ELF was read, or could not be loaded |
| `ELF over MMCE: N bytes, T ms, SD card S ms` | size of the ELF, time from its first to its last SD read, and how much of it the SD reads took |
| `switching back to the normal card` | the normal card returns to the slot |

When something is wrong, the log contains one of these lines:

| Line | Meaning |
| --- | --- |
| `BOOT.ELF: MISSING` | `PSBBN/BB_MMCE.ELF` was not found on the SD card or is larger than 29 MB |
| `STALL: trigger page was never read` | the console did not walk the root directory to the end |
| `STALL: trigger page was read, but the exploit did not start` | the cache was in a different state, or this `MCMAN` is not supported |
| `STALL: boot.irx was read, but BOOT.ELF was not finished` | the loader hung; the last checkpoint shows where |
| `EE-NO-ANSWER` (`16369`) | the EE did not reach the loader in 8 s |
| `ELF-BAD`, `ELF-DMA-ERR`, `ELF-READ-ERR`, `ELF-NO-PAGE0` (`16373..16376`) | the ELF is not valid, or could not be sent or read |
