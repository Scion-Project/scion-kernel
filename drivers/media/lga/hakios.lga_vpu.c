// SPDX-License-Identifier: MIT-0
/*
 * drivers/media/lga/hakios.lga_vpu.c: the Pixel 10's video codec, the first steps: its subsystem's power, its status
 * registers, and the user's copy of its firmware looked at. It decodes and encodes NOTHING yet and publishes no device,
 * so nothing in iOS can take it for a codec: the firmware is not started (docs/ios27/VIDEO-LGA.md says what that takes).
 * The protocol a started codec speaks is written and tested on a computer: drivers/media/wave6.
 *
 *   lga_vpu=1   a look: the state of the codec's subsystem as the CPM gives it. Nothing switched, nothing touched
 *   lga_vpu=2   ... the subsystem powered, the codec's status registers read and said, the subsystem off again
 *   lga_vpu=3   ... and /fw/seurat.bin on the root read, and said whether it can be the codec's firmware. The file is
 *               the phone's own, put there by the user, and never in the repository; it is not handed to anything
 * Nothing happens without lga_vpu=. The power is asked of hakios.lga_cpm.c, so lga_cpm=3 has to be there too.
 *
 * The order of the steps is plain C beside this file (hakios.lga_vpu_seq.h) and runs on a computer against a model
 * (tools/lga-vpu-test.sh); the addresses and their sources are in hakios.lga_vpu_hw.h. This code has not run on a phone.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/kauth.h>
#include <sys/systm.h>
#include <sys/vnode.h>
#include <sys/vnode_internal.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.cpm_msg.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_vpu_hw.h"
#include "hakios.lga_vpu_seq.h"
#include "hakios.wave6_mem.h"

#define START_WAIT_MS           900             /* after the CPM's own start, and the GPU's look */
#define ROOT_WAIT_S             120
#define FW_PATH                 "/fw/" LGA_VPU_FW_NAME

static vm_offset_t registers;
static thread_call_t start_call;
static uint32_t mode;

static uint32_t
vpu_rd(void *ctx __unused, uint32_t off)
{
	return *(volatile uint32_t *)(registers + off);
}

static const char *
vpu_power(void *ctx __unused, bool on)
{
	return hakios_lga_cpm_power_set(CPM_SS_CODEC_3P, on);
}

static void
vpu_wait(void *ctx __unused, uint32_t us)
{
	delay((int)us);
}

static const struct lga_vpu_hw hw = { vpu_rd, vpu_power, vpu_wait, NULL };

static void
look(void)
{
	static struct lga_vpu_state s;
	const char *why = lga_vpu_look(&hw, &s);

	if (s.read) {
		for (size_t i = 0; i < LGA_VPU_REGS; i++) {
			say("lga_vpu: %s +%x: %x\n", lga_vpu_regs[i].name, lga_vpu_regs[i].off, s.value[i]);
		}
		say("lga_vpu: %s\n", lga_vpu_verdict(&s));
	}
	if (why != NULL) {
		say("lga_vpu: %s%s\n", why, s.left_on ? " (the subsystem is still on)" : "");
	} else {
		say("lga_vpu: powered off again\n");
	}
}

/* The user's firmware file read and judged; it stays in this function. */
static void
firmware(void)
{
	vfs_context_t context = vfs_context_kernel();
	vnode_t vnode = NULLVP;
	struct vnode_attr attributes;
	uint8_t *data;
	const char *why;
	uint32_t size;
	int left = 0, error;

	for (unsigned waited = 0; waited < ROOT_WAIT_S * 2 && rootvnode == NULLVP; waited++) {
		IOSleep(500);
	}
	if (rootvnode == NULLVP || vnode_lookup(FW_PATH, 0, &vnode, context) != 0) {
		say("lga_vpu: no %s on the root (the phone's own firmware goes there)\n", FW_PATH);
		return;
	}
	VATTR_INIT(&attributes);
	VATTR_WANTED(&attributes, va_data_size);
	error = vnode_getattr(vnode, &attributes, context);
	if (error != 0 || attributes.va_data_size == 0 || attributes.va_data_size > LGA_VPU_FW_MAX) {
		say("lga_vpu: %s: no size, or one no firmware of this codec has\n", FW_PATH);
		vnode_put(vnode);
		return;
	}
	size = (uint32_t)attributes.va_data_size;
	data = kalloc_data(size, Z_WAITOK);
	if (data == NULL) {
		say("lga_vpu: no memory for %s\n", FW_PATH);
		vnode_put(vnode);
		return;
	}
	error = vn_rdwr(UIO_READ, vnode, (caddr_t)data, (int)size, 0, UIO_SYSSPACE, 0, vfs_context_ucred(context), &left,
	    vfs_context_proc(context));
	vnode_put(vnode);
	if (error != 0 || left != 0) {
		say("lga_vpu: %s: read error %d, %d bytes left\n", FW_PATH, error, left);
	} else {
		why = wave6_firmware_wrong(data, size, LGA_VPU_FW_MAX);
		say("lga_vpu: %s, %u bytes: %s\n", FW_PATH, size, why != NULL ? why : "can be the codec's firmware. It is not started");
	}
	kfree_data(data, size);
}

static void
firmware_thread(void *arg __unused, wait_result_t wr __unused)
{
	firmware();
	thread_terminate(current_thread());
}

static void
start(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	thread_t thread;
	uint32_t state = 0;
	const char *why = hakios_lga_cpm_power_get(CPM_SS_CODEC_3P, &state);

	if (why != NULL) {
		say("lga_vpu: the CPM: %s: nothing switched\n", why);
	} else {
		say("lga_vpu: the codec's subsystem (%u) is in state %u\n", CPM_SS_CODEC_3P, state);
		if (mode >= 2) {
			look();
		}
	}
	/* the root is mounted later than this runs: a thread waits for it */
	if (mode >= 3) {
		if (kernel_thread_start(firmware_thread, NULL, &thread) != KERN_SUCCESS) {
			say("lga_vpu: no thread to read the firmware from\n");
			return;
		}
		thread_deallocate(thread);
	}
}

__startup_func
static void
lga_vpu_init(void)
{
	uint64_t deadline;

	if (!PE_parse_boot_argn("lga_vpu", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	start_call = thread_call_allocate(start, NULL);
	registers = ml_io_map((vm_offset_t)LGA_VPU_PA, LGA_VPU_SIZE);           /* mapped, not touched */
	if (registers == 0 || start_call == NULL) {
		say("lga_vpu: no mapping of the codec's registers, or no call to start from: nothing started\n");
		mode = 0;
		return;
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_vpu_init);
