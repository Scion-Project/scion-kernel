// SPDX-License-Identifier: MIT-0
/*
 * hakios.shannon_ctl.c: the AP's side of the CP: its registers (PMU, mailbox, AP2CP_CFG), the secure monitor's calls, the
 * looks at the PMU, the mailbox and the CP's memory, the power domain's first start and the CP put back in reset.
 * The only part that writes the registers hakios.shannon_hw.h names.
 * Part of the Galaxy S9's modem driver; hakios.shannon.c's head comment says what it does and why.
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/hakios.input.h>
#include <sys/hakios.log.h>
#include <sys/hakios.physmap.h>
#include <sys/kauth.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/hakios.xnu.h>
#include <net/kpi_interface.h>
#include "hakios.shannon_internal.h"

/* ---- small things ---- */


void
set_state(uint32_t s)
{
	cp.state = s;
	cp_state_out = (int)s;
}

uint64_t
now_ms(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_MSEC;
}

uint64_t
smc(uint64_t fid, uint64_t a1, uint64_t a2, uint64_t a3)
{
	register uint64_t x0 __asm__("x0") = fid;
	register uint64_t x1 __asm__("x1") = a1;
	register uint64_t x2 __asm__("x2") = a2;
	register uint64_t x3 __asm__("x3") = a3;

	__asm__ volatile ("smc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3) : :
	    "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
	return x0;
}

const char *
smc_error(uint32_t e)
{
	static const char *const names[] = {
		"no error", "not aligned to 64 KB", "memory too big", "flag out of range", "wrong TZASC region number",
		"wrong boot loader size", "memory out of range", "not aligned to 16 bytes", "memory in secure DRAM",
		"ASP enable failed", "ASP disable failed", "CP not working", "CP already working", "CP already in dump mode",
		"not a valid magic", "CP should be disabled", "CP memory already enabled", "window already set",
		"failed to set the window", "invalid CP base", "corrupted CP memory information",
	};

	return e < sizeof(names) / sizeof(names[0]) ? names[e] : "not one of the listed errors";
}

/* one of the two secure words: false if the secure world would not say */
static bool
secure_read(uint32_t which, uint32_t *value)
{
	uint32_t lo = (uint32_t)smc(SMC_CP, SMC_CP_READ, 0, which);
	uint32_t hi;

	if (lo & 0xffff) {
		say("cp: the secure world would not read CP_CTRL_%s (low half): %#x\n", which == SMC_CP_REG_S ? "S" : "NS", lo);
		return false;
	}
	hi = (uint32_t)smc(SMC_CP, SMC_CP_READ, 1, which);
	if (hi & 0xffff) {
		say("cp: the secure world would not read CP_CTRL_%s (high half): %#x\n", which == SMC_CP_REG_S ? "S" : "NS", hi);
		return false;
	}
	*value = (hi & 0xffff0000u) | (lo >> 16);
	return true;
}

/* bits set or cleared in one of the two secure words, as Samsung's PMU sequences do it: read, change, write, read */
static bool
secure_update(uint32_t which, uint32_t clear, uint32_t set, const char *why)
{
	uint32_t before, after = 0;
	uint32_t answer;

	if (!secure_read(which, &before)) {
		return false;
	}
	answer = (uint32_t)smc(SMC_CP, SMC_CP_WRITE, (before & ~clear) | set, which);
	(void)secure_read(which, &after);
	say("cp: CP_CTRL_%s %#x -> %#x (%s), the secure world answered %#x\n", which == SMC_CP_REG_S ? "S" : "NS", before,
	    after, why, answer);
	return answer == 0;
}

static bool
pmu_wait(uint32_t off, uint32_t mask, uint32_t want, uint32_t ms, const char *name)
{
	uint64_t until = now_ms() + ms;
	uint32_t v;

	do {
		v = rd(cp.pmu, off);
		if ((v & mask) == want) {
			return true;
		}
		delay(100);
	} while (now_ms() < until);
	say("cp: %s stayed %#x (wanted %#x under %#x) for %u ms\n", name, v, want, mask, ms);
	return false;
}

/* the CP's own interrupt to the AP's interrupt controller, as Samsung's sequences wait for it: only looked at */
static bool
cp_irq_pending(void)
{
	return cp.gicd != 0 && (rd(cp.gicd, 0x238) & (1u << 28)) != 0;       /* GICD_ISPENDR14 (0x1238), bit 28 */
}

static void
mbox_raise(uint32_t n)
{
	wr(cp.mbox, MBOX_INTGR1, 1u << n);
}

void
send_msg(uint16_t value)
{
	/* one word carries every message: the last one must have been taken (its interrupt no longer pending at the CP)
	 * before the next is written over it. Seen: a "data" message written 1 ms after INIT_END replaced it, and the CP
	 * never knew the link was up. 50 ms at most. */
	for (uint32_t i = 0; i < 200 && (rd(cp.mbox, MBOX_INTSR1) & (1u << INT_AP_MSG)) != 0; i++) {
		delay(250);
	}
	wr(cp.mbox, MBOX_ISSR(WORD_AP_MSG), value);
	mbox_raise(INT_AP_MSG);
}

/* the CP's memory must be nobody's: not XNU's pages, not where the kernel itself was loaded */
extern boolean_t pmap_valid_page(ppnum_t pn);

bool
memory_is_free(void)
{
	uint64_t here[2] = { kvtophys((vm_offset_t)&cp), kvtophys((vm_offset_t)&memory_is_free) };

	for (uint32_t i = 0; i < 2; i++) {
		if (here[i] >= CP_MEM_PA && here[i] < CP_MEM_PA + CP_MEM_BYTES) {
			say("cp: this kernel itself is loaded in the CP's memory (%#llx): the modem cannot be used on this boot path\n",
			    here[i]);
			return false;
		}
	}
	for (uint64_t pa = CP_MEM_PA; pa < CP_MEM_PA + CP_MEM_BYTES; pa += PAGE_SIZE) {
		if (pmap_valid_page((ppnum_t)(pa >> PAGE_SHIFT))) {
			say("cp: %#llx of the CP's memory is one of XNU's pages: the modem cannot be used with this memory layout\n", pa);
			return false;
		}
	}
	return true;
}

/* ---- stage 1: the look ---- */

void
look_pmu(const char *when)
{
	uint32_t ns = 0, s = 0;
	bool have_ns = secure_read(SMC_CP_REG_NS, &ns), have_s = secure_read(SMC_CP_REG_S, &s);

	say("cp: PMU %s: CP_STAT %#x, CENTRAL_SEQ_CP config %#x status %#x, RESET_SEQUENCER_STATUS %#x, CLEANY_BUS_CP "
	    "config %#x status %#x\n", when, rd(cp.pmu, PMU_CP_STAT), rd(cp.pmu, PMU_CENTRAL_SEQ_CP_CFG),
	    rd(cp.pmu, PMU_CENTRAL_SEQ_CP_STAT), rd(cp.pmu, PMU_RESET_SEQ_STAT), rd(cp.pmu, PMU_CLEANY_BUS_CP_CFG),
	    rd(cp.pmu, PMU_CLEANY_BUS_CP_STAT));
	say("cp: PMU %s: the CP's power-down words 0x1320-0x1338: %#x %#x %#x %#x %#x %#x %#x\n", when,
	    rd(cp.pmu, 0x1320), rd(cp.pmu, 0x1324), rd(cp.pmu, 0x1328), rd(cp.pmu, 0x132c), rd(cp.pmu, 0x1330),
	    rd(cp.pmu, 0x1334), rd(cp.pmu, 0x1338));
	if (have_ns && have_s) {
		say("cp: PMU %s: the secure words: CP_CTRL_NS %#x, CP_CTRL_S %#x; the CP's interrupt %s\n", when, ns, s,
		    cp_irq_pending() ? "pending" : "not pending");
	}
	/* AP2CP_CFG is NOT read here: it is in the CP's own power domain, and reading it before that domain was ever
	 * started, while the CP is held in reset, or while the running CP has put itself to sleep is a bus error (seen
	 * three times: an SError panic). It is touched once, at the start, as Samsung's driver does. */
}

void
look_mbox(const char *when)
{
	say("cp: mailbox %s: MCUCTLR %#x, to the AP: mask %#x status %#x, to the CP: mask %#x status %#x\n", when,
	    rd(cp.mbox, MBOX_MCUCTLR), rd(cp.mbox, MBOX_INTMR0), rd(cp.mbox, MBOX_INTSR0), rd(cp.mbox, MBOX_INTMR1),
	    rd(cp.mbox, MBOX_INTSR1));
	say("cp: mailbox %s: words 0-9: %#x %#x %#x %#x %#x %#x %#x %#x %#x %#x (CP's state %u, active %u)\n", when,
	    rd(cp.mbox, MBOX_ISSR(0)), rd(cp.mbox, MBOX_ISSR(1)), rd(cp.mbox, MBOX_ISSR(2)), rd(cp.mbox, MBOX_ISSR(3)),
	    rd(cp.mbox, MBOX_ISSR(4)), rd(cp.mbox, MBOX_ISSR(5)), rd(cp.mbox, MBOX_ISSR(6)), rd(cp.mbox, MBOX_ISSR(7)),
	    rd(cp.mbox, MBOX_ISSR(8)), rd(cp.mbox, MBOX_ISSR(9)), CP_STATE_STATUS(rd(cp.mbox, MBOX_ISSR(WORD_CP_STATE))),
	    CP_STATE_ACTIVE(rd(cp.mbox, MBOX_ISSR(WORD_CP_STATE))));
}

/* how much of a stretch of the CP's memory is not zero: a count, never the bytes */
static uint32_t
not_zero(uint32_t off, uint32_t bytes)
{
	const volatile uint32_t *p = (const volatile uint32_t *)(void *)((uint8_t *)cp.mem + off);
	uint32_t n = 0;

	for (uint32_t i = 0; i < bytes / 4; i++) {
		n += p[i] != 0;
	}
	return n * 4;
}

void
look_mem(void)
{
	const volatile uint32_t *m = (const volatile uint32_t *)cp.mem;

	say("cp: the CP's memory as found: first words %#x %#x %#x %#x; at 0xA0 %#x, at 0x2A0 %#x (\"MEM\" would be an image "
	    "left there by the boot loader)\n", m[0], m[1], m[2], m[3], m[0xa0 / 4], m[0x2a0 / 4]);
	say("cp: the CP's memory as found: bytes not zero in the first 64 KB %u, in MAIN's first MB %u, in the NV place %u "
	    "of 1048576, in the IPC memory's first 64 KB %u; IPC magic %#x access %#x\n", not_zero(0, 0x10000),
	    not_zero(0x10000, 0x100000), not_zero(0x4900000, 0x100000), not_zero(CP_IPC_OFFSET, 0x10000),
	    ipc_rd32(SIPC_MEM_MAGIC), ipc_rd32(SIPC_MEM_ACCESS));
}

bool
cp_power_first(void)
{
	uint32_t seq = rd(cp.pmu, PMU_RESET_SEQ_STAT) & 7;

	if (seq != 0) {
		say("cp: the CP's power domain was started before us (RESET_SEQUENCER_STATUS %u): left as it is\n", seq);
		return true;
	}
	say("cp: the CP's power domain has never been started in this boot: starting it (Samsung's \"cp_init\")\n");
	if (!secure_update(SMC_CP_REG_NS, 0, NS_PWRON, "power on") || !secure_update(SMC_CP_REG_S, 0, S_START, "start")) {
		return false;
	}
	delay(1024);
	if (!pmu_wait(PMU_RESET_SEQ_STAT, 7, 5, 500, "RESET_SEQUENCER_STATUS")) {
		return false;
	}
	for (uint32_t i = 0; i < 500 && !cp_irq_pending(); i++) {
		IOSleep(1);
	}
	say("cp: the CP's power domain is up (RESET_SEQUENCER_STATUS %u), its interrupt %s\n",
	    rd(cp.pmu, PMU_RESET_SEQ_STAT) & 7, cp_irq_pending() ? "pending" : "not pending after 500 ms (gone on anyway)");
	return true;
}

/* ---- the CP back in reset (Samsung's "reset_assert") ---- */

void
cp_stop(const char *why)
{
	if (!cp.started) {
		return;
	}
	say("cp: stopping the CP (%s)\n", why);
	mbox_raise(INT_AP_WAKEUP);
	IOSleep(5);
	(void)secure_update(SMC_CP_REG_NS, 0, NS_DUMP_PC_NO_PG, "keep its program counter readable");
	wr(cp.pmu, 0x1320, rd(cp.pmu, 0x1320) & ~3u);
	wr(cp.pmu, 0x1324, rd(cp.pmu, 0x1324) & ~1u);
	wr(cp.pmu, 0x1328, rd(cp.pmu, 0x1328) & ~3u);
	wr(cp.pmu, 0x132c, rd(cp.pmu, 0x132c) & ~1u);
	wr(cp.pmu, 0x1330, rd(cp.pmu, 0x1330) | 1u);
	wr(cp.pmu, 0x1334, rd(cp.pmu, 0x1334) & ~1u);
	wr(cp.pmu, 0x1338, rd(cp.pmu, 0x1338) & ~1u);
	(void)secure_update(SMC_CP_REG_NS, 0, NS_RESET_SET, "reset");
	wr(cp.pmu, PMU_CENTRAL_SEQ_CP_CFG, rd(cp.pmu, PMU_CENTRAL_SEQ_CP_CFG) & ~(1u << 16));
	delay(1024);
	if (pmu_wait(PMU_CENTRAL_SEQ_CP_STAT, 0xffu << 16, 0x80u << 16, 200, "CENTRAL_SEQ_CP_STATUS")) {
		say("cp: THE CP IS IN RESET (CENTRAL_SEQ_CP_STATUS %#x)\n", rd(cp.pmu, PMU_CENTRAL_SEQ_CP_STAT));
	}
	/* the mailbox's interrupts to the AP masked and cleared, nothing pending for whoever boots next */
	wr(cp.mbox, MBOX_INTMR0, 0xffff0000u);
	wr(cp.mbox, MBOX_INTCR0, 0xffff0000u);
	cp.started = cp.up = cp.link = cp.link_acked = false;
	look_pmu("after the stop");
	look_mbox("after the stop");
}
