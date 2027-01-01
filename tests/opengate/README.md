# OpenGate boot test
Boots the built-in card in an emulator: card detection, the exploit, `stage1`,
`stage2`, `boot.irx`, SIF DMA, `ee_handoff` and the final `ExecPS2`. Then it
compares the ELF in EE RAM byte by byte.

```sh
pip install -r tests/opengate/requirements.txt
sh tests/opengate/run_tests.sh
sh tests/opengate/run_tests.sh --roms path/to/dumps --elf path/to/BB_MMCE.ELF
```

Required: Python 3, a C compiler, and Docker or Podman for the PS2 toolchain.
The first command needs no BIOS. The dumps for `--roms` must be your own; they
are only read.

## What is real and what is replaced
| Part | In the test |
| --- | --- |
| Card side | The firmware sources: command dispatcher, memory card and MMCE commands, MMCE file access, ECC override, built-in card (`host/`) |
| `stage1`, `stage2`, `boot.irx`, `ee_handoff` | The generated files of the repository, executed as MIPS code |
| `mcman` | Without a BIOS: `mcman` of ps2sdk with the ECC bug of the boot ROM (`mcman/`). With `--roms`: `XMCMAN` and `SYSCLIB` of each dump |
| SIO2 | Register level model; every transaction goes to the firmware code byte by byte |
| IOP kernel, SIF, EE kernel | Stubs that check their arguments |
| MagicGate | Always accepted |
| Timing | Not modelled |

There are free PS2 BIOS projects, but the one we checked (OpenPS2BIOS 0.8) has
no memory card driver, so it has nothing this exploit could run on.

## Variants
| Name | Card | How the ELF is read |
| --- | --- | --- |
| `mmce` | firmware | MMCE |
| `pages` | firmware, no `XSIO2MAN` | raw pages |
| `card` | ordinary 8 MB card, MC image | raw pages |
| `card-mmce` | ordinary 8 MB card, MMCE image | raw pages, after MMCE gets no answer |

`run_tests.sh` also rebuilds `ps2_boot` and compares the result with the
generated files in the repository.

## Dumps
`rom_bases.txt` lists the load address of `MCMAN` by ROMVER. A dump that is not
listed is tested when its modules are identical to those of a listed one;
otherwise it is skipped with a message.

A pass does not replace a run on a console: signal timing, card authentication
and the behaviour of OSDSYS are not covered.
