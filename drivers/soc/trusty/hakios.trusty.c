/*
 * This kernel's link to Trusty, the operating system of the secure side on Google's Tensor phones. Parts of the
 * Pixel 10 can only be reached through a service inside it: the GPU's firmware is checked and started by one, the
 * always-on processor behind audio and haptics is loaded by another. This file is the link's kernel side only: the
 * SMC instruction, memory, time, and one CPU to call from. Everything that is protocol is plain C beside it and
 * runs on a computer against a model of Trusty (tools/trusty-test.sh): the calls (hakios.trusty_smc.h), FF-A's
 * shared memory (hakios.trusty_ffa.h), the queues (hakios.trusty_vring.h), the messages (hakios.trusty_tipc.h) and
 * the link that puts them together (hakios.trusty_link.h).
 *
 *   trusty=1   a look: Trusty's build, its API and FF-A's version said. Fast calls only: nothing is shared with
 *              the secure side and nothing started
 *   trusty=2   ... and the link brought up: message pages and queues shared, Trusty's message device started.
 *              Other drivers can then open channels (hakios.trusty.h)
 *   trusty_port=<name>   with trusty=2: that port asked for once, and what the service answered said
 * Nothing is sent to the secure side without trusty=.
 *
 * A call into Trusty that was interrupted has to be taken up again from the CPU it was made on, so every call is
 * made from the boot CPU: a thread that enters here is bound to it until it leaves. Interrupts are masked across the
 * SMC instruction itself. Only the functions written down in hakios.trusty_smc.h ever leave; a function that is not
 * there, a crash Trusty reports or an answer that cannot be, stops the link for the boot.
 *
 * Sources: the plain C files name theirs. The method (polled, one CPU, shared pages never taken back) is the
 * Pixel 10 Pro port's (Anders Madsen, blazer_aoc.c, MIT; see NOTICE), which brought this link up on that phone at
 * cpus=1. Binding to the boot CPU instead is this file's own. This code has not run on a phone.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#if __has_include(<vm/vm_kern_xnu.h>)    /* xnu-12377 (ios-27): kmem_alloc_contig and its flags are declared here */
#include <vm/vm_kern_xnu.h>
#define ONE_CPU                 1               /* ... and hakios.xnu.h has what keeps a thread on one CPU */
#else
#include <vm/vm_kern.h>
#endif
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.trusty.h"
#include "hakios.trusty_link.h"

#define PORT_MAX                128
#define START_WAIT_MS           500             /* after the kernel's own start */

LCK_GRP_DECLARE(trusty_grp, "hakios.trusty");
LCK_MTX_DECLARE(trusty_mtx, &trusty_grp);

static struct trusty_link link;
static uint32_t mode;
static bool identified;
static char build[TRUSTY_BUILD_MAX + 1];
static char port[PORT_MAX];
static thread_call_t start_call;

static void
smc(void *ctx __unused, uint64_t r[8])
{
	register uint64_t x0 __asm__("x0") = r[0];
	register uint64_t x1 __asm__("x1") = r[1];
	register uint64_t x2 __asm__("x2") = r[2];
	register uint64_t x3 __asm__("x3") = r[3];
	register uint64_t x4 __asm__("x4") = r[4];
	register uint64_t x5 __asm__("x5") = r[5];
	register uint64_t x6 __asm__("x6") = r[6];
	register uint64_t x7 __asm__("x7") = r[7];
	/* a pending interrupt would make Trusty return at once: it is taken after the call */
	const boolean_t were = ml_set_interrupts_enabled(FALSE);
	__asm__ volatile ("dsb sy\n\tsmc #0"
	    : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3), "+r" (x4), "+r" (x5), "+r" (x6), "+r" (x7)
	    :
	    : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory", "cc");
	ml_set_interrupts_enabled(were);
	r[0] = x0; r[1] = x1; r[2] = x2; r[3] = x3; r[4] = x4; r[5] = x5; r[6] = x6; r[7] = x7;
}

static void
sleep_ms(void *ctx __unused, uint32_t ms)
{
	IOSleep(ms);
}

static uint8_t *
pages(void *ctx __unused, uint32_t bytes)
{
	vm_offset_t va = 0;
	if (kmem_alloc_contig(kernel_map, &va, round_page(bytes), PAGE_MASK, 0, 0, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		return NULL;
	}
	return (uint8_t *)va;
}

static uint64_t
pa(void *ctx __unused, const uint8_t *va)
{
	return kvtophys((vm_offset_t)va);
}

static uint64_t
now_ms(void *ctx __unused)
{
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_MSEC;
}

/* One caller at a time, on the boot CPU. */
static processor_t
enter(void)
{
	processor_t was = PROCESSOR_NULL;
	lck_mtx_lock(&trusty_mtx);
#ifdef ONE_CPU
	was = thread_bind(cpu_to_processor(0));
	thread_block(THREAD_CONTINUE_NULL);
#endif
	return was;
}

static void
leave(processor_t was __unused)
{
#ifdef ONE_CPU
	thread_bind(was);
	thread_block(THREAD_CONTINUE_NULL);
#endif
	lck_mtx_unlock(&trusty_mtx);
}

/* Entered. NULL once the link is up. */
static const char *
bring_up(void)
{
	if (mode < 2) {
		return "Trusty's link was not asked for (trusty=2)";
	}
	if (link.cpu.stopped != NULL) {
		return link.cpu.stopped;
	}
	if (!identified) {
		if (!trusty_link_identify(&link, build, sizeof(build))) {
			return link.cpu.stopped;
		}
		identified = true;
	}
	if (!link.up) {
		if (!trusty_link_up(&link)) {
			return link.cpu.stopped;
		}
		say("trusty: the link is up: messages of %u bytes, queues of %u and %u, %u SMCs so far\n", link.msg_max,
		    link.vq[0].num, link.vq[1].num, link.cpu.smcs);
	}
	return NULL;
}

const char *
hakios_trusty_open(const char *name, struct trusty_chan **chan)
{
	const processor_t was = enter();
	const char *why = bring_up();
	if (why == NULL) {
		*chan = trusty_link_open(&link, name);
		if (*chan == NULL) {
			why = link.cpu.stopped != NULL ? link.cpu.stopped :
			    link.chans > 0 && link.chan[link.chans - 1].answered ? "the service refused the channel" :
			    "the service did not answer, or there is no channel left";
		}
	}
	leave(was);
	return why;
}

const char *
hakios_trusty_send(struct trusty_chan *chan, const void *data, uint32_t len)
{
	const processor_t was = enter();
	const char *why = NULL;
	if (!trusty_link_send(&link, chan, data, len)) {
		why = link.cpu.stopped != NULL ? link.cpu.stopped : "the channel is closed, or the message too long for it";
	}
	leave(was);
	return why;
}

const char *
hakios_trusty_recv(struct trusty_chan *chan, void *out, uint32_t cap, uint32_t *len, uint32_t ms)
{
	const processor_t was = enter();
	const char *why = NULL;
	if (!trusty_link_recv(&link, chan, out, cap, len, ms)) {
		why = link.cpu.stopped != NULL ? link.cpu.stopped : "no answer in time, or one that does not fit";
	}
	leave(was);
	return why;
}

static void
look(void *arg __unused, wait_result_t wr __unused)
{
	struct trusty_chan *chan = NULL;
	const char *why = NULL;
	processor_t was = enter();
	if (!trusty_link_identify(&link, build, sizeof(build))) {
		why = link.cpu.stopped;
	} else {
		identified = true;
		say("trusty: build '%s', API %d, FF-A %u.%u, this side is %u\n", build, link.api, link.ffa.version >> 16,
		    link.ffa.version & 0xffff, link.ffa.id);
		if (mode >= 2) {
			why = bring_up();
		}
	}
	leave(was);
	if (why != NULL) {
		say("trusty: %s: nothing more is sent to the secure side in this boot\n", why);
	} else if (mode >= 2 && port[0] != 0) {
		why = hakios_trusty_open(port, &chan);
		if (why != NULL) {
			say("trusty: port '%s': %s\n", port, why);
		} else {
			say("trusty: port '%s' answered: the service is at %u and takes messages of %u bytes\n", port, chan->remote,
			    chan->max_msg);
		}
	}
	thread_terminate(current_thread());
}

static void
start(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	thread_t thread;
	if (kernel_thread_start(look, NULL, &thread) != KERN_SUCCESS) {
		say("trusty: no thread to call from: nothing sent\n");
		return;
	}
	thread_deallocate(thread);
}

__startup_func
static void
trusty_init(void)
{
	uint64_t deadline;
	if (!PE_parse_boot_argn("trusty", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
#ifndef ONE_CPU
	/* the older base (the Galaxy S9's and S8's) has no Trusty to call and no binding declared: never from there */
	say("trusty: this kernel's base cannot keep a thread on one CPU: nothing is sent\n");
	mode = 0;
	return;
#endif
	(void)PE_parse_boot_argn("trusty_port", port, sizeof(port));
	link.cpu.smc = smc;
	link.cpu.sleep_ms = sleep_ms;
	link.mem.pages = pages;
	link.mem.pa = pa;
	link.mem.now_ms = now_ms;
	link.mem.page = PAGE_SIZE;
	start_call = thread_call_allocate(start, NULL);
	if (start_call == NULL) {
		say("trusty: no call to start from: nothing sent\n");
		mode = 0;
		return;
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, trusty_init);
