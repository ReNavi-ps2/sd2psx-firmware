# TODO: feature ideas
Ideas for this fork, partly inspired by the features announced for
[MemCard PRO2 firmware 3.0](https://memcard.pro/). Nothing here is started unless
it is ticked.

Effort: **S** local change, **M** new module, **L** research, may not work out.

## Look at sd2psXtd 2.0 first
The upstream `develop` branch (2.0.0-rc3) already has parts of this list: PS1 disc images and a
file protocol for PS1 software, MX4SIO mode, and fixes for PS2 MMCE reads and writes.

- [ ] **M** Merge `develop`. It changes the card emulation and USB, so it needs the OpenGate tests and a real console. The GUI part is merged.

## Ground rules
- **Written from scratch.** The MemCard PRO2 firmware is closed and this project is
  GPL-3.0. We only look at public descriptions of what a feature does, never at
  their code.
- **Different hardware.** sd2psx is an RP2040 without a radio; MemCard PRO2 has Wi-Fi
  and Bluetooth LE.
- **Limits:** 2 MB flash (about 1.2 MB used), 256 KB RAM (most of it used), 8 MB
  PSRAM (holds the PS2 card image), USB 1.1, 128×64 OLED, two buttons. Boards
  without PSRAM or a display need a fallback.

## Already in the firmware
Game ID switching, channels and channel names, 1–128 MB cards, template cards, several
discs on one card (`Game2Folder.ini`), custom splash and game images, PS3 Memory Card
Adaptor, USB mass storage, USB serial commands, MMCE, Net Yaroze, DTL-H/DTL-T/arcade
variants, PS1 controller combos, fast FreePSXBoot, OpenGate. See [doc/](doc/).

## USB and WebUI
A page in Chrome or Edge that talks to the card over WebSerial, instead of Wi-Fi.

- [ ] **M** File transfer over USB serial: read, write, delete, rename, folders, checksum, resume. Today there are only `ls` and `stat`. Files in use by the emulation must be protected.
- [ ] **S** Machine-readable `status` (JSON): mode, card, channel, game ID, version, free space.
- [ ] **S** Read and change `settings.ini` and `CardX.ini` over serial.
- [ ] **M** WebUI, static and usable offline: current card, switching, card list, settings.
- [ ] **M** Save manager: names and icons, copy between cards, delete, import and export (`.psu`, `.max`, `.mcs`, `.psv`). The browser parses the card image.
- [ ] **S** Image conversion in the browser: `.ps2` with ECC to and from `.mcd`, `.gme` and `.vmp` to `.mcd`.
- [ ] **M** One-click backup of all cards to the computer, changed files only.
- [ ] **S** Editors for `Game2Folder.ini`, channel names and templates; the splash generator inside the WebUI.
- [ ] **M** OLED mirror and virtual buttons in the browser.
- [ ] **M** Firmware update from the browser.
- [ ] **S** OpenGate page: show the boot log, check that the boot files are present and not fragmented.
- [ ] **M** Python command-line tool using the same protocol, for automated tests.

## Display and menu
- [x] **M** New main screen: console, game ID, large title, one segment per channel. Based on the redesigned GUI of sd2psXtd 2.0.
- [x] **S** Separate screen for the OpenGate boot: waiting, loading, started, or the reason of a failure and what to do.
- [ ] **M** Icons and names of the saves on the current card. PS1 icons are 16×16; for PS2, show the title from `icon.sys` first.
- [ ] **S** Number of saves and free space on the current card.
- [ ] **M** Scrollable card list with names, instead of stepping one by one.
- [ ] **S** Favourite and recent cards.
- [ ] **S** Read/write indicator and "do not power off" until the data is on the SD card.
- [ ] **S** Quick menu on a long press: mode, USB, OpenGate, display.
- [x] **S** "Release" hint while a button is held: the card changes on release.
- [ ] **S** Screensaver against OLED burn-in.
- [ ] **M** Game image packs by game ID, prepared on a computer.
- [ ] **M** Translated menus, if the fonts fit in flash.

## Cards and saves
- [ ] **S** Choose the card at power-on: last used, BootCard or a fixed one.
- [ ] **M** Snapshots: copy the card before the first write of a session, keep the last N, roll back from the menu.
- [ ] **S** Create from template, duplicate, erase and write-protect a card from the menu; several named templates.
- [ ] **M** Memory card file system check with a warning on the display.
- [ ] **S** One shared card for all games, with a list of games that get their own.

## microSD and diagnostics
- [ ] **M** microSD test: read and write speed and real capacity, using free space only.
- [ ] **S** Card report: file system, size, access time, fragmentation of the boot image.
- [ ] **M** Faster MMCE writes. Flushing once per request instead of after every block was tried on a console and gave no gain (about 0.8 MB/s both ways), so the limit is elsewhere.
- [ ] **L** USB drive instead of microSD. Needs USB host mode; powering the port is an open question.

## PS1
- [ ] **M** Multitap: four memory cards at once (addresses `0x81`–`0x84`), each with its own channel. 4×128 KB fits in PSRAM. Check timing and electrical safety first.
- [ ] **L** USB controller as a PS1 pad. Needs USB host mode, 5 V on the port and no real pad in the same port.
- [ ] **S** Configurable button combos.
- [ ] **L** Game launcher, games on the microSD card:
  1. Measure the highest reliable speed of the memory card port on a real PS1. The standard 250 kHz gives at most about 31 KB/s; a disc drive gives 150 KB/s (1x) or 300 KB/s (2x). Stop here if it is far too slow.
  2. Start our code through FreePSXBoot.
  3. Load `.exe` homebrew from the SD card. Useful on its own.
  4. Menu with a list, covers and disc selection.
  5. Redirect CD reads to an image. CD audio and XA will probably not work.
  6. Share the port between saves and game data.

## PS2 and ReNavi
- [ ] **S** ReNavi sends the game ID when it starts a game, PS1 games included.
- [ ] **M** ReNavi screen for cards, channels, settings and free space. The MMCE commands for cards and channels exist.
- [ ] **M** New MMCE command to show text on the OLED: game title, music track, disc copy progress, boot stage or error. Announce it in the capability reply.
- [ ] **M** Several ReNavi images on one SD card, chosen with the buttons before power-on.
- [ ] **S** Choose the ELF that OpenGate boots. Today it is fixed to `PSBBN/BB_MMCE.ELF`.
- [ ] **M** Firmware update started from ReNavi, safe against power loss.

## Not possible on this board
Wi-Fi, cloud backup, cover downloads by the card itself and Bluetooth controllers: there
is no radio. Backups and covers can go through a computer instead.

## Suggested order
1. Measure free RAM and flash.
2. `status`, file transfer and the command-line tool.
3. WebUI: state, settings, backup, then the save manager.
4. Save icons, free space and the microSD test on the display.
5. Game ID and the card screen in ReNavi.
6. PS1 multitap, then the port speed measurement that decides on the launcher.
