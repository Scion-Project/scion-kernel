#!/usr/bin/env python3
# SPDX-License-Identifier: MIT-0
"""tools/gpio-write-check.py: what it calls a direct write of an Exynos GPIO register, and the list that only shrinks.
The first fixtures are the private helpers the drivers had before "hakios.exynos_gpio.h" (each must be found); the last
are the same drivers' lines after the change (nothing found). Synthetic sources; no network."""
import importlib.util
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("gpio_write_check", os.path.join(HERE, "gpio-write-check.py"))
gc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gc)

failed = []


def expect(what, got, want):
    if got != want:
        failed.append(f"{what}: got {got!r}, expected {want!r}")


ACCESSORS = """
static inline uint32_t
rd(vm_offset_t base, uint32_t off)
{
	return *(volatile uint32_t *)(base + off);
}

static inline void
wr(vm_offset_t base, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(base + off) = v;
}
"""

# ---- the old helpers: the lines that write, by their text ----------------------------------------------------------
OLD = {
    "the cameras' pin_out() and pin_function() (hakios.exynos_camera.c, _star2.c, hakios.exynos_iris.c)": ("""
static vm_offset_t peric0, peric1;
static void
pin_out(vm_offset_t bank, uint32_t number, bool high)
{
	uint32_t data = rd(bank, 4);

	wr(bank, 4, high ? data | (1u << number) : data & ~(1u << number));
	wr(bank, 0, (rd(bank, 0) & ~(0xfu << (4 * number))) | (1u << (4 * number)));
}

static void
pin_function(vm_offset_t bank, uint32_t number, uint32_t function)
{
	wr(bank, 0, (rd(bank, 0) & ~(0xfu << (4 * number))) | (function << (4 * number)));
}

static void
power_down(void)
{
	pin_out(peric0 + GPG2, RESET_PIN, false);       /* a call, not a write */
	say("reset %u\\n", (rd(peric0 + GPG2, 4) >> RESET_PIN) & 1);
}

void
start(void)
{
	peric0 = ml_io_map(GPIO_PERIC0_PA, 0x1000);
	peric1 = ml_io_map(GPIO_PERIC1_PA, 0x1000);
}
""", ["wr(bank, 4,", "wr(bank, 0, (rd(bank, 0) & ~(0xfu << (4 * number))) | (1u", "wr(bank, 0, (rd(bank, 0) & ~(0xfu << (4 * number))) | (function"]),
    "the rear camera's, its mappings handed over by another file (hakios.exynos_camera_rear.c)": ("""
static vm_offset_t peric0, peric1, cmgp_gpio;
static void
pin_pull(vm_offset_t bank, uint32_t number, uint32_t pull)
{
	wr(bank, PIN_PUD, (rd(bank, PIN_PUD) & ~(0xfu << (4 * number))) | (pull << (4 * number)));
}

bool
hakios_s9rear_map(vm_offset_t peric0_va, vm_offset_t peric1_va)
{
	peric0 = peric0_va;
	peric1 = peric1_va;
	cmgp_gpio = ml_io_map(CMGP_GPIO_PA, 0x1000);
	wr(cmgp_gpio, 0x000, (rd(cmgp_gpio, 0x000) & ~0xfu) | 2u);
	return true;
}
""", ["wr(bank, PIN_PUD,", "wr(cmgp_gpio, 0x000,"]),
    "written out where it is used (hakios.exynos_camera_star2.c, hakios.exynos_iris.c's drive strength)": ("""
static vm_offset_t peric1;
static void
rear_pins(void)
{
	wr(peric1 + GPC0, 8, (rd(peric1 + GPC0, 8) & ~0xffu) | 0x33u);
	wr(peric1 + GPC1, PIN_DRV, drv_found);
	wr(cmu_top, CIS1_GATE, 1);                      /* not a GPIO block */
}
void
start(void)
{
	peric1 = ml_io_map(EXYNOS_GPIO_PERIC1_PA, 0x1000);
	cmu_top = ml_io_map(CMU_TOP_PA, 0x4000);
}
""", ["wr(peric1 + GPC0, 8,", "wr(peric1 + GPC1, PIN_DRV,"]),
    "the sensor hub's pin_set(), pin_output(), pin_input() (hakios.ssp.c)": ("""
static vm_offset_t gpio_chub, alive, peric0;
static void
pin_set(vm_offset_t gpio, uint32_t bank, unsigned pin, bool high)
{
	uint32_t dat = rd(gpio, bank + 4);

	wr(gpio, bank + 4, high ? dat | 1u << pin : dat & ~(1u << pin));
}

static void
pin_output(vm_offset_t gpio, uint32_t bank, unsigned pin, bool high)
{
	pin_set(gpio, bank, pin, high);
	wr(gpio, bank, (rd(gpio, bank) & ~(0xfu << (4 * pin))) | 1u << (4 * pin));
}

static void
pin_input(vm_offset_t gpio, uint32_t bank, unsigned pin)
{
	wr(gpio, bank, rd(gpio, bank) & ~(0xfu << (4 * pin)));
}
void
start(void)
{
	alive = ml_io_map(GPIO_ALIVE_PA, 0x1000);
}
""", ["wr(gpio, bank + 4,", "wr(gpio, bank, (rd(gpio, bank) & ~(0xfu << (4 * pin))) | 1u", "wr(gpio, bank, rd(gpio, bank) & ~"]),
    "Bluetooth's pin_output() and the UART's pins (hakios.bcm4361_bt.c)": ("""
static vm_offset_t alive;
static void
pin_output(vm_offset_t gpio, uint32_t bank, unsigned pin, bool high)
{
	uint32_t dat = rd(gpio, bank + 4), con = rd(gpio, bank);

	wr(gpio, bank + 4, high ? dat | 1u << pin : dat & ~(1u << pin));
	wr(gpio, bank, (con & ~(0xfu << (4 * pin))) | 1u << (4 * pin));
}
static void
uart_pins(void)
{
	wr(alive, BANK_GPQ0 + 8, (rd(alive, BANK_GPQ0 + 8) & ~UART_PINS_MASK) | UART_PINS_PUD);
}
void
start(void)
{
	alive = ml_io_map(GPIO_ALIVE_PA, 0x1000);
}
""", ["wr(gpio, bank + 4,", "wr(gpio, bank, (con", "wr(alive, BANK_GPQ0 + 8,"]),
    "Wi-Fi's pin_out() over set_bits() (hakios.exynos_pcie.c)": ("""
static vm_offset_t peric0, fsys1;
static void
set_bits(vm_offset_t base, uint32_t off, uint32_t mask, uint32_t v)
{
	wr(base, off, (rd(base, off) & ~mask) | (v & mask));
}

static void
pin_out(vm_offset_t g, uint32_t bank, unsigned pin, unsigned level)
{
	set_bits(g, bank + 4, 1u << pin, (uint32_t)level << pin);
	set_bits(g, bank, 0xfu << (4 * pin), 1u << (4 * pin));
}
void
start(void)
{
	fsys1 = ml_io_map(GPIO_FSYS1_PA, 0x1000);
	set_bits(fsys1, BANK_GPF2 + 8, 0xfu << (4 * PIN_CLKREQ), 0x3u << (4 * PIN_CLKREQ));
}
""", ["set_bits(g, bank + 4,", "set_bits(g, bank, 0xfu", "set_bits(fsys1, BANK_GPF2 + 8,", "wr(base, off, (rd(base, off) & ~mask)"]),
    "the fork's torch: pin() through two pointers (starlte_torch.c)": ("""
static vm_offset_t peric0;
static void
pin(vm_offset_t bank, uint32_t number, bool high)
{
	volatile uint32_t *con = (volatile uint32_t *)(bank + 0), *dat = (volatile uint32_t *)(bank + 4);
	uint32_t d = *dat, want = high ? d | (1u << number) : d & ~(1u << number);

	if (want != d) {
		*dat = want;
	}
	if (((*con >> (4 * number)) & 0xfu) != 1u) {
		*con = (*con & ~(0xfu << (4 * number))) | (1u << (4 * number));
	}
}
""", ["*dat = want;", "*con = (*con & ~"]),
    "the vibration motor's enable, |= and &= on DAT (the fork's starlte_haptic.c)": ("""
static vm_offset_t peric0_gpio;
static void
boost(bool on)
{
	if (on) {
		*(volatile uint32_t *)(peric0_gpio + GPG1 + 4) |= 1u << 7;
	} else {
		*(volatile uint32_t *)(peric0_gpio + GPG1 + 4) &= ~(1u << 7);
	}
	if ((*(volatile uint32_t *)(peric0_gpio + GPG1 + 4) & 0x80) == 0) {     /* a read and a comparison */
		return;
	}
}
void
start(void)
{
	peric0_gpio = ml_io_map(EXYNOS_GPIO_PERIC0_PA, 0x1000);
}
""", ["(peric0_gpio + GPG1 + 4) |=", "(peric0_gpio + GPG1 + 4) &="]),
    "a bus's pins through a structure's field (hakios.exynos_hsi2c.c)": ("""
bool
hakios_hsi2c_map(struct hakios_hsi2c *bus)
{
	bus->regs = ml_io_map(bus->regs_pa, 0x1000);
	bus->pins = bus->pins_pa ? map_word(bus->pins_pa) : 0;
	return true;
}
void
hakios_hsi2c_power(struct hakios_hsi2c *bus)
{
	uint32_t con = *(volatile uint32_t *)bus->pins;

	wr(bus->regs, CTL, 0);                          /* the controller, not its pins */
	*(volatile uint32_t *)bus->pins = (con & ~bus->pins_mask) | bus->pins_want;
	*(volatile uint32_t *)(bus->pins + 8) &= ~bus->pins_mask;
}
""", ["*(volatile uint32_t *)bus->pins =", "*(volatile uint32_t *)(bus->pins + 8) &="]),
    "a block in a table (hakios.exynos_abox.c)": ("""
static struct block gpio = { "GPIO_AUD", ABOX_GPIO_PA, 0x1000, 0 };
static struct block cmu = { "CMU_AUD", ABOX_CMU_PA, 0x1000, 0 };
static void
pins(void)
{
	wr(&gpio, GPIO_GPB1 + GPIO_CON, 2);
	wr(&cmu, 0x100, 1);
}
""", ["wr(&gpio, GPIO_GPB1 + GPIO_CON, 2);"]),
}
for what, (body, want) in OLD.items():
    got = [text for _, text in gc.direct_writes(ACCESSORS + body)]
    # (the file's own wr() counts once when it is handed a GPIO mapping: its line is the accessor's)
    got = [t for t in got if t != "*(volatile uint32_t *)(base + off) = v;"]
    expect(what + ": how many", len(got), len(want))
    for w in want:
        expect(what + ": " + w, any(t.startswith(w) or w in t for t in got), True)

# the accessor itself is counted in a file that hands it a GPIO mapping, and not in one that does not
expect("wr() of a file that writes a GPIO block with it",
       len(gc.direct_writes(ACCESSORS + "static vm_offset_t g;\nvoid\nf(void)\n{\n\tg = ml_io_map(GPIO_ALIVE_PA, 0x1000);\n\twr(g, 4, 1);\n}\n")), 2)
expect("wr() of a file with no GPIO block",
       gc.direct_writes(ACCESSORS + "static vm_offset_t c;\nvoid\nf(void)\n{\n\tc = ml_io_map(CMU_TOP_PA, 0x1000);\n\twr(c, 4, 1);\n}\n"), [])

# ---- after the change: reads through the driver's own mapping, writes through the helper ---------------------------
NEW = ACCESSORS + """
#include "hakios.exynos_gpio.h"
static vm_offset_t peric0, alive;
static void
power_down(void)
{
	hakios_exynos_gpio_out(GPIO_PERIC0_PA + GPG2, RESET_PIN, false);
	hakios_exynos_gpio_function(EXYNOS_GPIO_PERIC1_PA + GPP5, 2, 0);
	hakios_exynos_gpio_field(GPIO_ALIVE_PA + BANK_GPQ0, EXYNOS_GPIO_PUD, UART_PINS_MASK, UART_PINS_PUD);
	say("reset %u, wake %u\\n", (rd(peric0 + GPG2, 4) >> RESET_PIN) & 1, (rd(alive, 0x64) >> 3) & 1);
	/* wr(peric0 + GPG2, 4, 0): a comment is not code */
	say("wr(peric0 + GPG2, 4, 0) in a string is not code\\n");
	if (rd(peric0 + GPG2, 4) == 0x10) {
		return;
	}
}
void
start(void)
{
	peric0 = ml_io_map(GPIO_PERIC0_PA, 0x1000);
	alive = ml_io_map(GPIO_ALIVE_PA, 0x1000);
}
"""
expect("a converted driver", gc.direct_writes(NEW), [])

# ---- the list ------------------------------------------------------------------------------------------------------
found = {"a.c": [(1, "x"), (2, "y")], "b.c": [(3, "z")]}
expect("within the list", gc.check(found, {"a.c": (2, 5), "b.c": (1, 6)}), [])
expect("a file not listed", len(gc.check(found, {"a.c": (2, 5)})), 2)                  # the problem and its one line
expect("more than listed", len(gc.check(found, {"a.c": (1, 5), "b.c": (1, 6)})), 3)
expect("fewer than listed (the list only shrinks)", len(gc.check(found, {"a.c": (2, 5), "b.c": (4, 6)})), 1)
expect("a listed file with none left", len(gc.check({"a.c": found["a.c"]}, {"a.c": (2, 5), "b.c": (1, 6)})), 1)
lines = ["# note", "a.c 5  # why", "b.c 1", "c.c 2"]
allow = {"a.c": (5, 2), "b.c": (1, 3), "c.c": (2, 4)}
expect("shrink", gc.shrink(lines, allow, found), (["# note", "a.c 2  # why", "b.c 1"], 2))

if failed:
    print("\n".join(failed))
    print(f"gpio-write-check-test: {len(failed)} failed")
    sys.exit(1)
print(f"gpio-write-check-test: ok ({len(OLD)} old helpers found, a converted driver clean, the list's rules)")
