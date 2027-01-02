# sd2psx firmware with OpenGate for ReNavi

Firmware for the **sd2psx** memory card emulator, based on
[sd2psXtd](https://github.com/sd2psXtd/firmware) and
[amxcs/OpenGate](https://github.com/amxcs/OpenGate). It adds a **built-in boot
card**: the PS2 starts `PSBBN/BB_MMCE.ELF` (the ReNavi loader) straight from the
microSD card. No exploit has to be installed on a memory card.

> **Status:** boots ReNavi on a real SCPH-70008 (BootROM 2.00). Other models
> have only been checked in emulators: every retail BootROM 1.10–2.50 we have
> starts the test ELF in PCSX2.

The built-in card appears on every power-on and reset, before the PS2 logo.

The sd2psx screen shows the progress: `Waiting for the PS2`, `Loading 40%` with a
bar, `Started in 6.9 s`, or the reason of a failure, see
[OPENGATE.md, section 10](OPENGATE.md#10-boot-log).

To start without OpenGate:
- once: hold **both** sd2psx buttons while you turn on the console. Your normal
  card is in the slot from the start, so FMCB on it works. (One button starts the
  bootloader.)
- when the sd2psx is already running on USB power and shows `Waiting for the PS2`,
  hold any button for half a second and then turn on the console.
- always: menu, PS2 settings, **OpenGate: No**, or `OpenGate=OFF` in the `[PS2]`
  section of `.sd2psx/settings.ini`.
After the loader has been read, or if the boot fails, your normal card comes
back to the slot by itself.

## Differences from amxcs/OpenGate

| | amxcs/OpenGate | This branch |
| --- | --- | --- |
| File to boot | `BOOT/BOOT.ELF`, any launcher | `PSBBN/BB_MMCE.ELF` only |
| `argv[0]` | `mc0:/BOOT/BOOT.ELF` | `mmce0:/PSBBN/BB_MMCE.ELF` |
| BootROM support | table of known versions | addresses are found at run time |
| Built-in card | 64 MB | 8 MB |

If you want to start OPL, wLaunchELF or PS2BBL, use the original OpenGate.

## Installation

1. Put the files on the microSD card:

   ```
   SD card
   ├── BOOT/              (optional, for the boot log)
   └── PSBBN/
       ├── BB_MMCE.ELF
       └── psbbn.img
   ```

2. Download the file for your board from
   [Releases](https://github.com/ReNavi-ps2/sd2psx-firmware/releases/latest)
   (`sd2psx.uf2` for the sd2psx). Hold the sd2psx button while connecting it to
   the computer over USB and copy the file to the `RPI-RP2` drive that appears.
3. In the sd2psx settings, set the PS2 card type to **Retail**, also for
   developer consoles (DTL-H).
4. Insert the sd2psx in memory card slot 1 and turn on the console.

`BB_MMCE.ELF` takes about 2 seconds to load. Older uncompressed builds of it
(almost 5 MB) keep the screen black for longer.

## Supported consoles

| BootROM | Support |
| --- | --- |
| 2.00, SCPH-70008 | Works, checked on the console |
| Other 1.10–2.50, retail and developer (DTL-H) | Expected to work |
| DTL-H30001, DTL-H30002 (BootROM of 2000) | Expected to work with sd2psx, not yet checked on a console. An ordinary memory card does not boot them, and FreeMcBoot cannot run on them: [why](OPENGATE.md#developer-consoles-dtl-h) |
| Arcade (`0100TZ`) | Probably, not fully checked |
| 1.00, 1.01, PSX DESR, PS3 | Not supported |

How this was checked: [OPENGATE.md, section 6](OPENGATE.md#6-bootrom-compatibility-102-dumps).

## If it does not boot

| Symptom | What to check |
| --- | --- |
| Black screen | `PSBBN/BB_MMCE.ELF` is on the SD card. `BOOT/BOOT.ELF` is not used |
| The display says BOOT, but the card looks empty | The built-in card is still in the slot. Wait 15 seconds, or switch to another card and back |
| Anything else | Use the build with the boot log, `sd2psx-opengate-usblog.uf2` from GitHub Actions: [OPENGATE.md, section 10](OPENGATE.md#10-boot-log) |

Normal `.mcd` files contain no ECC data. That is fine: the firmware calculates it.

## Building

See [OPENGATE.md, section 7](OPENGATE.md#7-building). General sd2psXtd features
are described in [README.sd2psXtd.md](README.sd2psXtd.md).

## Credits

- [amxcs/OpenGate](https://github.com/amxcs/OpenGate): the exploit and the original boot card ([support the author](https://ko-fi.com/amxcs))
- [sd2psXtd](https://github.com/sd2psXtd/firmware): the base firmware
- [sd2psx](https://github.com/sd2psx) by xyzz: the original hardware and firmware

## License

GPL-3.0, the same as sd2psXtd. See [LICENSE](LICENSE.txt).
