# Airoha PON optical frontends

| Provider | Devices | Calibration source |
| --- | --- | --- |
| `airoha-en7572` | EN7572 | 512-byte BOB NVMEM cell, then `/etc/lddla/en7572_bob.conf` |
| `airoha-paged-bosa` | GN28L95, UX3363 | `APONCAL` NVMEM cell or board firmware |

The EN7572 BOB page holds both optical paths: A0 calibrates the 1G/2.5G path
and A2 the 10G one. A board may carry only one calibrated page in flash and
leave the other empty; a mode whose page is empty then runs from the page the
board did calibrate, because the values match its own BOSA. The vendor file is
the last resort for a board whose NVMEM carries no calibrated page at all: the
package installs it as `/etc/lddla/en7572_bob.conf` and the driver fills
whichever page the flash left empty from it. Flash still wins on a board with
its own page, `/etc/lddla/bob.conf` and `/etc/en7572_bob.conf` are accepted as
well, and `bob_a0_hex` overrides all of them.
