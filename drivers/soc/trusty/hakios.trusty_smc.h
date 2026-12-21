/*
 * Calls into Trusty, the secure side's operating system on Google's phones, in plain C with no kernel headers, so
 * that tools/trusty_test.c runs them against a model of Trusty on a computer (tools/trusty-test.sh). The SMC
 * instruction itself and the sleep are the caller's, in struct trusty_cpu.
 *
 *   trusty_smc()      one SMC, if its function is on the list below or on the caller's own short list. A function
 *                     on neither stops the link: nothing reaches the secure side that was not written down first
 *   trusty_call32()   a call of three 32-bit arguments and its 32-bit answer
 *   trusty_std()      a standard call followed to its end: Trusty hands the CPU back in the middle of one (an
 *                     interrupt, nothing to do, busy with another) and has to be called again, the way its answer
 *                     says. Bounded
 *   trusty_nop()      the call that gives Trusty the CPU and nothing else. Trusty only runs when it is called
 *   trusty_build()    the build Trusty says it is, a character a call
 *   trusty_stop()     a stop is final: no SMC leaves after it in this boot, and the first reason is kept
 *
 * A standard call that was interrupted has to be restarted from the CPU it was made on, so the caller keeps to one
 * CPU, and keeps interrupts masked across the instruction (a pending one makes Trusty return at once).
 *
 * Sources: Trusty's smcall.h and sm_err.h (MIT), and the polled client of the Pixel 10 Pro port (Anders Madsen,
 * blazer_aoc.c, MIT; see NOTICE), which sent these calls to a Pixel 10 Pro's Trusty. Not yet run by this kernel on
 * a phone.
 */
#ifndef _HAKIOS_TRUSTY_SMC_H_
#define _HAKIOS_TRUSTY_SMC_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* smcall.h */
#define TRUSTY_SC_RESTART_LAST  0x3c000000u
#define TRUSTY_SC_RESTART_FIQ   0x3c000002u
#define TRUSTY_SC_NOP           0x3c000003u
#define TRUSTY_FC_GET_VERSION   0xbc00000au     /* argument: a character's index, or all ones for the length */
#define TRUSTY_FC_API_VERSION   0xbc00000bu
#define TRUSTY_SC_VIRTIO_DESCR  0x32000014u
#define TRUSTY_SC_VIRTIO_START  0x32000015u
#define TRUSTY_SC_VDEV_RESET    0x32000017u
#define TRUSTY_NC_VDEV_KICK_VQ  0x32000019u     /* a NOP's first argument, never a function of its own */
#define TRUSTY_API              5               /* the API this client speaks */

/* sm_err.h */
#define TRUSTY_ERR_INTERRUPTED  (-3)
#define TRUSTY_ERR_BUSY         (-5)
#define TRUSTY_ERR_PANIC        (-11)
#define TRUSTY_ERR_FIQ          (-12)
#define TRUSTY_ERR_CPU_IDLE     (-13)
#define TRUSTY_ERR_NOP_INTR     (-14)
#define TRUSTY_ERR_NOP_DONE     (-15)

/* arm_ffa.h: the functions of Arm's FF-A this client uses */
#define TRUSTY_FFA_ERROR        0x84000060u
#define TRUSTY_FFA_SUCCESS      0x84000061u
#define TRUSTY_FFA_VERSION      0x84000063u
#define TRUSTY_FFA_FEATURES     0x84000064u
#define TRUSTY_FFA_RXTX_MAP64   0xc4000066u
#define TRUSTY_FFA_RXTX_UNMAP   0x84000067u
#define TRUSTY_FFA_ID_GET       0x84000069u
#define TRUSTY_FFA_MEM_SHARE    0x84000073u

#define TRUSTY_STD_TRIES        200000u         /* returns of one standard call before it is given up on */
#define TRUSTY_NOP_TRIES        10000u
#define TRUSTY_BUILD_MAX        160u

struct trusty_cpu {
	void (*smc)(void *ctx, uint64_t r[8]);          /* x0 to x7 in and out, interrupts masked across it */
	void (*sleep_ms)(void *ctx, uint32_t ms);
	void *ctx;
	const uint32_t *also;                           /* the caller's own functions, each written down */
	unsigned n_also;
	const char *stopped;                            /* why, once stopped */
	uint32_t smcs, nops;
};

static inline bool
trusty_stop(struct trusty_cpu *c, const char *why)
{
	if (!c->stopped) {
		c->stopped = why;
	}
	return false;
}

static inline bool
trusty_smc_listed(const struct trusty_cpu *c, uint32_t fn)
{
	switch (fn) {
	case TRUSTY_SC_RESTART_LAST: case TRUSTY_SC_RESTART_FIQ: case TRUSTY_SC_NOP:
	case TRUSTY_FC_GET_VERSION: case TRUSTY_FC_API_VERSION:
	case TRUSTY_SC_VIRTIO_DESCR: case TRUSTY_SC_VIRTIO_START: case TRUSTY_SC_VDEV_RESET:
	case TRUSTY_FFA_VERSION: case TRUSTY_FFA_FEATURES: case TRUSTY_FFA_RXTX_MAP64: case TRUSTY_FFA_RXTX_UNMAP:
	case TRUSTY_FFA_ID_GET: case TRUSTY_FFA_MEM_SHARE:
		return true;
	default:
		break;
	}
	for (unsigned i = 0; i < c->n_also; i++) {
		if (c->also[i] == fn) {
			return true;
		}
	}
	return false;
}

static inline bool
trusty_smc(struct trusty_cpu *c, uint64_t r[8])
{
	if (c->stopped) {
		return false;
	}
	if (!trusty_smc_listed(c, (uint32_t)r[0])) {
		return trusty_stop(c, "an SMC function that is not on the list");
	}
	c->smcs++;
	c->smc(c->ctx, r);
	return true;
}

static inline int32_t
trusty_call32(struct trusty_cpu *c, uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2)
{
	uint64_t r[8] = { fn, a0, a1, a2, 0, 0, 0, 0 };

	if (!trusty_smc(c, r)) {
		return TRUSTY_ERR_PANIC;
	}
	return (int32_t)(uint32_t)r[0];
}

static inline int32_t
trusty_std(struct trusty_cpu *c, uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2)
{
	int32_t ret = trusty_call32(c, fn, a0, a1, a2);

	for (unsigned tries = 0;; tries++) {
		if (c->stopped) {
			return TRUSTY_ERR_PANIC;
		}
		if (ret == TRUSTY_ERR_PANIC) {
			trusty_stop(c, "Trusty says it has crashed");
			return ret;
		}
		if (tries >= TRUSTY_STD_TRIES) {
			trusty_stop(c, "a standard call never finished");
			return TRUSTY_ERR_PANIC;
		}
		if (ret == TRUSTY_ERR_FIQ) {
			ret = trusty_call32(c, TRUSTY_SC_RESTART_FIQ, 0, 0, 0);
		} else if (ret == TRUSTY_ERR_INTERRUPTED) {
			ret = trusty_call32(c, TRUSTY_SC_RESTART_LAST, 0, 0, 0);
		} else if (ret == TRUSTY_ERR_CPU_IDLE) {
			c->sleep_ms(c->ctx, 1);
			ret = trusty_call32(c, TRUSTY_SC_RESTART_LAST, 0, 0, 0);
		} else if (ret == TRUSTY_ERR_BUSY) {
			c->sleep_ms(c->ctx, 1);
			ret = trusty_call32(c, fn, a0, a1, a2);
		} else {
			return ret;
		}
	}
}

static inline int32_t
trusty_nop(struct trusty_cpu *c, uint32_t a0, uint32_t a1, uint32_t a2)
{
	int32_t ret;
	unsigned n = 0;

	c->nops++;
	do {
		ret = trusty_std(c, TRUSTY_SC_NOP, a0, a1, a2);
	} while (ret == TRUSTY_ERR_NOP_INTR && ++n < TRUSTY_NOP_TRIES);
	return ret;
}

/* The build's name into out (cap of at least 2), printable characters only. False, and a stop, if Trusty gives none. */
static inline bool
trusty_build(struct trusty_cpu *c, char *out, size_t cap)
{
	const int32_t len = trusty_call32(c, TRUSTY_FC_GET_VERSION, 0xffffffffu, 0, 0);
	size_t n = 0;

	for (int32_t i = 0; i < len && (uint32_t)i < TRUSTY_BUILD_MAX && n + 1 < cap; i++) {
		const int32_t ch = trusty_call32(c, TRUSTY_FC_GET_VERSION, (uint32_t)i, 0, 0);

		if (ch < 0) {
			break;
		}
		if (ch == 0 || ch == '\n') {
			continue;
		}
		out[n++] = (ch >= 32 && ch < 127) ? (char)ch : '?';
	}
	out[n] = 0;
	if (len <= 0) {
		return trusty_stop(c, "Trusty gives no build: it is not there, or not reachable from here");
	}
	return true;
}

#endif
