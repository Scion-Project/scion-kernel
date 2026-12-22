/*
 * The Pixel 10's GPU service inside Trusty, spoken to: asked whether it is there, and handed the GPU's firmware. The
 * core itself is hakios.lga_gpu.c's; the link is hakios.trusty.c's (trusty=2 has to be on the command line); what is
 * said is plain C beside this file and runs on a computer: the service's messages (hakios.lga_gpu_ta.h) and the
 * firmware's check, placement and hand-over (hakios.lga_gpu_fw.h, tools/lga-gpu-fw-test.sh).
 *
 *   lga_gpu=3   the service asked whether it is there. Changes nothing
 *   lga_gpu=4   ... and the firmware handed over: the phone's own file, /fw/rgx.fw.71.2.2448.1212 on the root
 *               (userland/build.sh puts ../fw-gpu there; the file is the vendor's and never in the repository),
 *               checked to be the one all this was worked out for, written into the GPU's private memory, and the
 *               service told where it is. The service checks its signature
 *   lga_gpu=5   ... and the firmware started, which is hakios.lga_gpu_boot.c's
 *
 * The hand-over happens once in a boot: the service refuses a second. It waits for the root to be mounted (up to two
 * minutes), so it runs on a thread of its own. The private memory (2 MiB at 0xb9f00000, the device tree's gpu_fw
 * range, which the boot loader keeps out of the kernel's memory) is written and never read.
 *
 * Sources: the plain C files name theirs. The Pixel 10 Pro port's hand-over was accepted by this service on that
 * phone; this code has not run on a phone.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/thread.h>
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
#include "hakios.lga_gpu.h"
#include "hakios.lga_gpu_fw.h"
#include "hakios.lga_gpu_ta.h"
#include "hakios.trusty.h"

#define ROOT_WAIT_S             120
#define FW_PATH                 "/fw/" LGA_GPU_FW_NAME

static uint32_t asked;

/* One request and its answer: NULL if the service answered that command, with its result. */
static const char *
ask(struct trusty_chan *chan, uint32_t command, const uint8_t *req, uint32_t len, uint32_t ms, uint32_t *result)
{
	uint8_t rsp[LGA_GPU_TA_RSP_LEN];
	uint32_t got = 0;
	const char *why = hakios_trusty_send(chan, req, len);
	if (why == NULL) {
		why = hakios_trusty_recv(chan, rsp, sizeof(rsp), &got, ms);
	}
	return why != NULL ? why : lga_gpu_ta_answer(command, rsp, got, result);
}

/* The firmware file, whole, in memory of ours; NULL (and said) if it is not there or cannot be it. */
static uint8_t *
firmware_file(uint32_t *size)
{
	vfs_context_t context = vfs_context_kernel();
	vnode_t vnode = NULLVP;
	struct vnode_attr attributes;
	uint8_t *data;
	int left = 0, error;
	for (unsigned waited = 0; waited < ROOT_WAIT_S * 2 && rootvnode == NULLVP; waited++) {
		IOSleep(500);
	}
	if (rootvnode == NULLVP || vnode_lookup(FW_PATH, 0, &vnode, context) != 0) {
		say("lga_gpu: no %s on the root (the phone's own firmware goes in fw-gpu/ when the root is built)\n", FW_PATH);
		return NULL;
	}
	VATTR_INIT(&attributes);
	VATTR_WANTED(&attributes, va_data_size);
	if (vnode_getattr(vnode, &attributes, context) != 0 || attributes.va_data_size == 0 ||
	    attributes.va_data_size > LGA_GPU_FW_MAX || (data = kalloc_data(attributes.va_data_size, Z_WAITOK)) == NULL) {
		say("lga_gpu: %s: no size, a size no firmware has, or no memory for it\n", FW_PATH);
		vnode_put(vnode);
		return NULL;
	}
	error = vn_rdwr(UIO_READ, vnode, (caddr_t)data, (int)attributes.va_data_size, 0, UIO_SYSSPACE, 0,
	    vfs_context_ucred(context), &left, vfs_context_proc(context));
	vnode_put(vnode);
	if (error != 0 || left != 0) {
		say("lga_gpu: %s: read error %d, %d bytes left\n", FW_PATH, error, left);
		kfree_data(data, attributes.va_data_size);
		return NULL;
	}
	*size = (uint32_t)attributes.va_data_size;
	return data;
}

static void
private_wr32(void *ctx, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)((vm_offset_t)ctx + off) = v;
}

/* true once the service has the firmware */
static bool
hand_over(struct trusty_chan *chan)
{
	static uint8_t req[LGA_GPU_TA_SEND_LEN];
	struct lga_gpu_fw fw = { 0 };
	uint32_t size = 0, result = 0;
	uint8_t *file = firmware_file(&size);
	vm_offset_t private;
	const char *why;
	if (file == NULL) {
		return false;
	}
	why = lga_gpu_fw_check(file, size, &fw);
	private = why == NULL ? ml_io_map((vm_offset_t)LGA_GPU_FW_PA, LGA_GPU_FW_PRIVATE) : 0;
	if (why == NULL && private == 0) {
		why = "no mapping of the GPU's private memory";
	}
	if (why != NULL) {
		say("lga_gpu: %s (%u bytes): %s: nothing handed over\n", FW_PATH, size, why);
		kfree_data(file, size);
		return false;
	}
	lga_gpu_fw_place(&fw, private_wr32, (void *)private);
	__sync_synchronize();
	lga_gpu_fw_request(req, &fw);
	kfree_data(file, size);
	say("lga_gpu: firmware placed: %u bytes of body at +%x, its header at +%x\n", fw.body_size, LGA_GPU_FW_OFF_BODY,
	    LGA_GPU_FW_OFF_HDR);
	why = ask(chan, LGA_GPU_TA_SEND, req, sizeof(req), LGA_GPU_TA_SEND_MS, &result);
	if (why != NULL) {
		say("lga_gpu: the firmware's hand-over: %s\n", why);
	} else if (result != 0) {
		say("lga_gpu: the GPU's service refused the firmware: result %u\n", result);
	} else {
		say("lga_gpu: the GPU's service has the firmware\n");
		return true;
	}
	return false;
}

static void
service(void *arg __unused, wait_result_t wr __unused)
{
	struct trusty_chan *chan = NULL;
	uint8_t req[LGA_GPU_TA_REQ_LEN];
	uint32_t result = 0;
	const char *why = hakios_trusty_open(LGA_GPU_TA_PORT, &chan);
	lga_gpu_ta_ping(req);
	if (why == NULL) {
		why = ask(chan, LGA_GPU_TA_PING, req, sizeof(req), LGA_GPU_TA_ANSWER_MS, &result);
	}
	if (why != NULL) {
		say("lga_gpu: the GPU's service in Trusty: %s\n", why);
	} else if (result != 0) {
		say("lga_gpu: the GPU's service in Trusty is there and refused the question: result %u\n", result);
	} else {
		say("lga_gpu: the GPU's service in Trusty is there and answers\n");
		if (asked >= 4 && hand_over(chan) && asked >= 5) {
			hakios_lga_gpu_boot(asked);
		}
	}
	thread_terminate(current_thread());
}

void
hakios_lga_gpu_service(uint32_t mode)
{
	thread_t thread;
	if (asked != 0) {
		return;                                 /* once in a boot */
	}
	asked = mode;
	if (kernel_thread_start(service, NULL, &thread) != KERN_SUCCESS) {
		say("lga_gpu: no thread to speak to the GPU's service from\n");
		return;
	}
	thread_deallocate(thread);
}
