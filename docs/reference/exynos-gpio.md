# Exynos GPIO: one lock a bank

A driver changes a pin of an Exynos pin controller through `"hakios.exynos_gpio.h"`
(`drivers/soc/exynos/hakios.exynos_gpio.c`), never by writing the register itself.

## Why

An Exynos GPIO bank is four registers for up to eight pins: CON (function, 4 bits a pin), DAT (level, 1 bit), PUD (pull)
and DRV (drive strength). There are no set and clear registers. Changing one pin is a read of the whole register, a change
of the pin's bits and a write of the whole register. Two such changes that overlap lose one of them.

Unrelated drivers share banks, each on a thread of its own. On the Galaxy S9:

| Bank | Pins |
|---|---|
| GPG2 of PERIC0 (`0x104300C0`) | 0 Bluetooth's wake, 3 the iris camera's reset, 4 the flashlight's enable, 5 the front camera's reset, 6 the rear camera's reset |
| GPG0 of PERIC0 (`0x10430080`) | 2 the sensor hub's standby, 5 the Wi-Fi chip's power, 7 the iris camera's enable |
| GPG1 of PERIC0 (`0x104300A0`) | 7 the vibration motor's boost |
| GPC0, GPC1 of PERIC1 | the cameras' buses and clocks |

A lost change of GPG2's DAT can light the flashlight again after its driver wrote it dark (the driver then sleeps,
believing it dark, so its time and temperature limits no longer hold), or put a camera sensor back into reset under a
running stream. Closing the Camera app makes both writes at almost the same moment.

Until 12 December 2026 nine drivers each had a private helper that did the read and the write with no lock
(`docs/CLEANUP-AUDIT-2026-12.md`, Appendix B, B6).

## The helper

```c
#include "hakios.exynos_gpio.h"

hakios_exynos_gpio_out(EXYNOS_GPIO_PERIC0_PA + 0x0C0, 5, true);     /* gpg2-5 an output, high */
```

| Function | Changes |
|---|---|
| `hakios_exynos_gpio_set(bank, pin, high)` | the level |
| `hakios_exynos_gpio_out(bank, pin, high)` | the level, then the function to output, in one hold of the lock |
| `hakios_exynos_gpio_in(bank, pin)` | the function to input |
| `hakios_exynos_gpio_function(bank, pin, function)` | the function |
| `hakios_exynos_gpio_pull(bank, pin, pull)` | the pull |
| `hakios_exynos_gpio_drive(bank, pin, width, strength)` | the drive strength, a field of 2 or 4 bits |
| `hakios_exynos_gpio_field(bank, reg, mask, value)` | several pins' fields of one register (also the bank's two power-down registers, `+0x10` and `+0x14`) |
| `hakios_exynos_gpio_get(bank, pin)` | nothing: the level as DAT reads |

- A bank is named by its **physical address**: the block's (`EXYNOS_GPIO_*_PA` of the SoC header) plus the bank's offset.
  The helper maps the block itself, so the lock is the bank's whatever mapping a driver has. A driver may keep its own
  mapping for reading.
- One spin lock a bank, taken with interrupts off, held for the read and the write only. A register that already holds
  the value is not written.
- The first use of a block maps it and must come from a thread; after that any context may call. No caller runs at
  interrupt level today.
- The lock is asked for a bounded number of times. If it cannot be had, its holder is a core that was stopped (a restart
  or a panic); the change is then made without it and said once, so that a restart cannot hang here.
- The header lives in this repository and is copied to `bsd/dev/` (`drivers/map`, `profiles/ios-27.copy`), so it is the
  same at every kernel tree's pin; include it with quotes.

## What checks it

- `tools/exynos-gpio-test.sh` (CI): the rule (`hakios.exynos_gpio_rmw.h`, plain C) with real threads on simulated banks.
  One writer is stopped between its read and its write while another changes a different pin of the same register; both
  changes must survive. No clock is involved. Eight deliberately wrong rules must each fail; the first is the old private
  helper, word for word.
- `tools/torch-watch-test.sh` (CI): the flashlight's second line of defence (the fork's `bsd/sys/hakios.torch_watch.h`).
  Its driver reads the LED's pins back after every off-write, looks at them at every wake of its thread and never sleeps
  longer than the torch's own limit, so a writer that does not take the lock cannot leave the LED lit past that limit.
  Six deliberately wrong headers must each fail; the first is the driver as it was.
- `tools/gpio-write-check.py` (CI): no source of `drivers/`, `socs/` or the fork writes a GPIO register directly. The
  writes there are now are counted in `tools/gpio-write-check.allow`; a count only goes down and no file is added.

## What is left

`tools/gpio-write-check.allow` lists the files that still write directly. The nine helpers of B6 and the vibration motor's
enable have been moved (the eight drivers here on 12 December 2026; the fork's `starlte_torch.c` and `starlte_haptic.c`
leave the list with the fork's pin). The rest set pins once while a driver starts (a bus's pins to their function, a
pull, a codec's reset): `hakios.exynos_hsi2c.c`, `hakios.exynos_spi.c`, `hakios.exynos_abox.c`, `hakios.cs47l93.c`,
`hakios.max77705.c` and the fork's `starlte_touch.c`. They can lose a change in the same way, far less often, and move
when each driver is next touched and can be tried on a phone.

Two things found on the way, not changed:

- `hakios.exynos_iris.c` calls `+0x10` of a bank its drive strength (2 bits a pin). By the layout above that is the
  power-down state register and the drive strength is `+0xC`. The driver's write is now a field write under the lock;
  what it writes is as it was.
- `hakios.exynos_camera_rear.c` and `hakios.exynos_iris.c` used to put a whole register back as they had found it some
  time before. They now put back their own pin's field only.
