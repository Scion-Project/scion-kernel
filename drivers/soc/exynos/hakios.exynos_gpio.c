// SPDX-License-Identifier: MIT-0
/*
 * The Exynos GPIO banks' registers, written under a lock a bank (hakios.exynos_gpio.h says why and what a caller gets).
 *
 * A pin-controller block is one page of banks, 0x20 apart. A page is mapped here once, the first time a bank of it is
 * named, and never unmapped; its banks' spin locks are made then. The table of pages only grows: a page's entry is
 * written whole before the count that admits it, so a reader needs no lock.
 *
 * The lock: interrupts off, then the bank's spin lock, for the few register accesses of hakios.exynos_gpio_rmw.h. It
 * is asked for a bounded number of times. Nothing holds it for longer than those accesses, so a lock that cannot be had
 * is held by a core that was stopped (a reboot or a panic stops the others where they are); the change is then made
 * without it and said once, where waiting would hang the restart.
 *
 * Sources: the register layout is Samsung's pinctrl (pinctrl-samsung.h, pinctrl-exynos.c of the GPL kernel, read for
 * the facts) and what the drivers here already wrote.
 */
#include <kern/locks.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <sys/hakios.xnu.h>
#include "hakios.exynos_gpio.h"

#define GPIO_PAGES              16                              /* the pin-controller blocks a kernel can name */
#define GPIO_PAGE_SIZE          0x1000u
#define GPIO_BANKS              (GPIO_PAGE_SIZE / EXYNOS_GPIO_BANK_SIZE)
#define GPIO_LOCK_TRIES         4000000u                        /* far past any hold: only a stopped holder gets here */

struct gpio_page {
	uint64_t pa;
	vm_offset_t va;
	lck_spin_t lock[GPIO_BANKS];
};

struct gpio_bank {
	vm_offset_t regs;
	lck_spin_t *lock;
	boolean_t interrupts;
	bool held;
};

static LCK_GRP_DECLARE(gpio_group, "hakios_exynos_gpio");
static LCK_MTX_DECLARE(gpio_map_lock, &gpio_group);
static struct gpio_page gpio_pages[GPIO_PAGES];
static uint32_t gpio_npages;            /* pages [0, gpio_npages) are whole and never change */
static uint32_t gpio_unlocked;          /* changes made without the lock (a stopped holder) */

static void
bank_lock(struct gpio_bank *bank)
{
	bank->interrupts = ml_set_interrupts_enabled(FALSE);
	bank->held = false;
	for (uint32_t i = 0; i < GPIO_LOCK_TRIES; i++) {
		if (lck_spin_try_lock(bank->lock)) {
			bank->held = true;
			return;
		}
	}
}

static void
bank_unlock(struct gpio_bank *bank)
{
	bool first = false;

	if (bank->held) {
		lck_spin_unlock(bank->lock);
	} else {
		first = __atomic_fetch_add(&gpio_unlocked, 1, __ATOMIC_RELAXED) == 0;
	}
	(void)ml_set_interrupts_enabled(bank->interrupts);
	if (first) {
		printf("exynos_gpio: a bank's lock could not be had (its holder is stopped): the pin changed without it\n");
	}
}

#define EXYNOS_GPIO_BANK                struct gpio_bank
#define EXYNOS_GPIO_LOCK(bank)          bank_lock(bank)
#define EXYNOS_GPIO_UNLOCK(bank)        bank_unlock(bank)
#define EXYNOS_GPIO_RD(bank, reg)       (*(volatile uint32_t *)((bank)->regs + (reg)))
#define EXYNOS_GPIO_WR(bank, reg, v)    (*(volatile uint32_t *)((bank)->regs + (reg)) = (v))
#include "hakios.exynos_gpio_rmw.h"

static struct gpio_page *
page_known(uint64_t page_pa, uint32_t from, uint32_t to)
{
	for (uint32_t i = from; i < to; i++) {
		if (gpio_pages[i].pa == page_pa) {
			return &gpio_pages[i];
		}
	}
	return NULL;
}

/* the page of a bank, mapped at its first use (from a thread, interrupts on) */
static struct gpio_page *
page_of(uint64_t pa)
{
	uint64_t page_pa = pa & ~(uint64_t)(GPIO_PAGE_SIZE - 1);
	uint32_t n = __atomic_load_n(&gpio_npages, __ATOMIC_ACQUIRE);
	struct gpio_page *page = page_known(page_pa, 0, n);

	if (page != NULL || !ml_get_interrupts_enabled()) {
		return page;
	}
	lck_mtx_lock(&gpio_map_lock);
	page = page_known(page_pa, n, gpio_npages);     /* mapped by another thread meanwhile */
	if (page == NULL && gpio_npages < GPIO_PAGES) {
		vm_offset_t va = ml_io_map(page_pa, GPIO_PAGE_SIZE);

		if (va != 0) {
			page = &gpio_pages[gpio_npages];
			for (uint32_t i = 0; i < GPIO_BANKS; i++) {
				lck_spin_init(&page->lock[i], &gpio_group, LCK_ATTR_NULL);
			}
			page->pa = page_pa;
			page->va = va;
			__atomic_store_n(&gpio_npages, gpio_npages + 1, __ATOMIC_RELEASE);
		}
	}
	lck_mtx_unlock(&gpio_map_lock);
	if (page == NULL) {
		printf("exynos_gpio: the GPIO block at %#llx could not be mapped: its pins are not changed\n", page_pa);
	}
	return page;
}

static bool
bank_of(uint64_t bank_pa, struct gpio_bank *bank)
{
	struct gpio_page *page;
	uint32_t off = (uint32_t)(bank_pa & (GPIO_PAGE_SIZE - 1));

	if (bank_pa == 0 || (off % EXYNOS_GPIO_BANK_SIZE) != 0 || (page = page_of(bank_pa)) == NULL) {
		return false;
	}
	bank->regs = page->va + off;
	bank->lock = &page->lock[off / EXYNOS_GPIO_BANK_SIZE];
	return true;
}

bool
hakios_exynos_gpio_set(uint64_t bank_pa, unsigned pin, bool high)
{
	struct gpio_bank bank;

	if (!exynos_gpio_rmw_pin_ok(pin) || !bank_of(bank_pa, &bank)) {
		return false;
	}
	exynos_gpio_rmw_set(&bank, pin, high);
	return true;
}

bool
hakios_exynos_gpio_out(uint64_t bank_pa, unsigned pin, bool high)
{
	struct gpio_bank bank;

	if (!exynos_gpio_rmw_pin_ok(pin) || !bank_of(bank_pa, &bank)) {
		return false;
	}
	exynos_gpio_rmw_out(&bank, pin, high);
	return true;
}

bool
hakios_exynos_gpio_in(uint64_t bank_pa, unsigned pin)
{
	return hakios_exynos_gpio_function(bank_pa, pin, 0);
}

bool
hakios_exynos_gpio_function(uint64_t bank_pa, unsigned pin, uint32_t function)
{
	struct gpio_bank bank;

	if (!exynos_gpio_rmw_pin_ok(pin) || function > 0xf || !bank_of(bank_pa, &bank)) {
		return false;
	}
	exynos_gpio_rmw_function(&bank, pin, function);
	return true;
}

bool
hakios_exynos_gpio_pull(uint64_t bank_pa, unsigned pin, uint32_t pull)
{
	struct gpio_bank bank;

	if (!exynos_gpio_rmw_pin_ok(pin) || pull > 0xf || !bank_of(bank_pa, &bank)) {
		return false;
	}
	exynos_gpio_rmw_pull(&bank, pin, pull);
	return true;
}

bool
hakios_exynos_gpio_drive(uint64_t bank_pa, unsigned pin, unsigned width, uint32_t strength)
{
	struct gpio_bank bank;

	if (!exynos_gpio_rmw_drive_ok(pin, width) || strength >= (1u << width) || !bank_of(bank_pa, &bank)) {
		return false;
	}
	exynos_gpio_rmw_drive(&bank, pin, width, strength);
	return true;
}

bool
hakios_exynos_gpio_field(uint64_t bank_pa, uint32_t reg, uint32_t mask, uint32_t value)
{
	struct gpio_bank bank;

	if (!exynos_gpio_rmw_reg_ok(reg) || !bank_of(bank_pa, &bank)) {
		return false;
	}
	exynos_gpio_rmw_field(&bank, reg, mask, value);
	return true;
}

int
hakios_exynos_gpio_get(uint64_t bank_pa, unsigned pin)
{
	struct gpio_bank bank;

	if (!exynos_gpio_rmw_pin_ok(pin) || !bank_of(bank_pa, &bank)) {
		return -1;
	}
	return exynos_gpio_rmw_get(&bank, pin);
}
