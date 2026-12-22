// SPDX-License-Identifier: MIT-0
/*
 * drivers/media/lga/hakios.lga_vpu_service.c: the Pixel 10's video codec, its firmware: the user's own copy read from the
 * root and judged (lga_vpu=3), and, only if asked for (lga_vpu=4), handed to the codec's service inside Trusty and taken
 * back. The codec is not started by either.
 *
 *   lga_vpu=4 does what the stock kernel does with the same file: the service takes the 2 MB of the phone's memory that
 *   are set aside for it, checks the firmware's signature, and answers. It is the phone's own unmodified seurat.bin; a
 *   refusal is the end of it. It needs trusty=2 and lga_cpm=3 on the command line. A run on a phone is the owner's to
 *   allow, each time (docs/ios27/VIDEO-LGA.md).
 *
 * This file is the kernel's side alone: a file, a mapping, a channel. What is sent and the only order it may be sent in
 * are plain C (hakios.lga_vpu_ta.h, hakios.lga_vpu_fw.h) and run on a computer (tools/lga-vpu-fw-test.sh). The memory's
 * address is a constant that the phone's device tree has to confirm, and no argument changes it. After a refusal, no answer,
 * or an unknown one, nothing is sent and that memory is not touched until the phone restarts; the codec has no power then.
 *
 * This code has not run on a phone.
 */

#include <stdint.h>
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
#include <vm/memory_types.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.kern.h"
#include "hakios.lga_vpu_fw.h"
#include "hakios.lga_vpu_service.h"
#include "hakios.trusty.h"

#define ROOT_WAIT_S             120
#define FW_PATH                 "/fw/" LGA_VPU_FW_NAME

static struct trusty_chan *channel;
static vm_offset_t memory;                      /* the firmware's, while it is mapped */
static struct lga_vpu_fw fw;                    /* who has that memory, for the whole boot */
static struct lga_vpu_fw_hw hw;
static uint32_t asked;

/* ---- the callbacks of hakios.lga_vpu_fw.h ---- */

static bool
fw_kernels(void *ctx __unused, uint64_t pa)
{
	return pmap_valid_address(pa);
}

static const char *
fw_open(void *ctx __unused)
{
	return hakios_trusty_open(LGA_VPU_TA_PORT, &channel);
}

/* mapped as a device's: nothing of it is read ahead (the mapping has to be one of the kind that can be taken away) */
static const char *
fw_map(void *ctx __unused)
{
	memory = ml_io_map_unmappable((vm_offset_t)LGA_VPU_FW_PA, LGA_VPU_FW_RESERVED, VM_WIMG_IO);
	return memory != 0 ? NULL : "no mapping of the firmware's memory";
}

static void
fw_wr32(void *ctx __unused, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(memory + off) = v;
}

static void
fw_clean(void *ctx __unused)
{
	__sync_synchronize();
	FlushPoC_DcacheRegion(memory, LGA_VPU_FW_RESERVED);
	__sync_synchronize();
}

static void
fw_unmap(void *ctx __unused)
{
	ml_io_unmap(memory, LGA_VPU_FW_RESERVED);
	memory = 0;
}

static const char *
fw_send(void *ctx __unused, const uint8_t *req, uint32_t len)
{
	return hakios_trusty_send(channel, req, len);
}

static const char *
fw_recv(void *ctx __unused, uint8_t *rsp, uint32_t cap, uint32_t *len, uint32_t ms)
{
	return hakios_trusty_recv(channel, rsp, cap, len, ms);
}

/* ---- the file and the tree ---- */

/* The file, whole, in memory of ours; NULL (and said) if it is not there or no firmware has its size. */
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
		say("lga_vpu: no %s on the root (the phone's own firmware goes there)\n", FW_PATH);
		return NULL;
	}
	VATTR_INIT(&attributes);
	VATTR_WANTED(&attributes, va_data_size);
	error = vnode_getattr(vnode, &attributes, context);
	if (error != 0 || attributes.va_data_size == 0 || attributes.va_data_size > LGA_VPU_FW_MAX) {
		say("lga_vpu: %s: no size, or one no firmware of this codec has\n", FW_PATH);
		vnode_put(vnode);
		return NULL;
	}
	*size = (uint32_t)attributes.va_data_size;
	data = kalloc_data(*size, Z_WAITOK);
	if (data == NULL) {
		say("lga_vpu: no memory for %s\n", FW_PATH);
		vnode_put(vnode);
		return NULL;
	}
	error = vn_rdwr(UIO_READ, vnode, (caddr_t)data, (int)*size, 0, UIO_SYSSPACE, 0, vfs_context_ucred(context), &left,
	    vfs_context_proc(context));
	vnode_put(vnode);
	if (error != 0 || left != 0) {
		say("lga_vpu: %s: read error %d, %d bytes left\n", FW_PATH, error, left);
		kfree_data(data, *size);
		return NULL;
	}
	return data;
}

/* `size` bytes of the phone's memory, copied; not from the firmware's memory, nor from a page beside it */
static uint8_t *
copy_of(uint64_t pa, uint32_t size)
{
	uint8_t *copy = lga_vpu_tree_apart(pa, size) ? kalloc_data(size, Z_WAITOK) : NULL;

	if (copy != NULL) {
		vm_offset_t map = ml_io_map_unmappable((vm_offset_t)pa, size, VM_WIMG_DEFAULT);

		memcpy(copy, (const void *)map, size);
		ml_io_unmap(trunc_page(map), round_page(size + (map & PAGE_MASK)));
	}
	return copy;
}

/* The boot loader's device tree, copied from where our loader says it is (abl_fdt=); NULL if there is none. */
static uint8_t *
device_tree(uint32_t *size)
{
	uint64_t pa = 0;
	uint8_t *header, *tree = NULL;

	if (!PE_parse_boot_argn("abl_fdt", &pa, sizeof(pa)) || pa == 0) {
		return NULL;
	}
	header = copy_of(pa, LGA_VPU_TREE_HEADER);
	if (header != NULL) {
		*size = lga_vpu_tree_length(header);
		tree = *size != 0 ? copy_of(pa, *size) : NULL;
		kfree_data(header, LGA_VPU_TREE_HEADER);
	}
	return tree;
}

/* ---- the steps ---- */

static void
hand_over(const uint8_t *file, uint32_t size)
{
	uint32_t tree_size = 0;
	uint8_t *tree = device_tree(&tree_size);
	const char *why = lga_vpu_fw_hand_over(&fw, &hw, file, size, tree, tree != NULL ? tree_size : 0);

	if (tree != NULL) {
		kfree_data(tree, tree_size);
	}

	if (fw.answers != 0) {
		say("lga_vpu: the codec's service: %u answers, the last %u bytes: %x %x\n", fw.answers, fw.answer_len, fw.answer[0],
		    fw.answer[1]);
	}
	if (fw.accepted) {
		say("lga_vpu: the codec's service accepts the firmware\n");
	}
	if (why != NULL) {
		say("lga_vpu: the firmware's hand-over: %s\n", why);
	} else {
		say("lga_vpu: the firmware's memory is back. The codec was not started, and is off\n");
	}
	if (fw.mem != LGA_VPU_MEM_OURS) {
		say("lga_vpu: the firmware's memory is not touched again before a restart\n");
	}
	if (fw.look.left_on) {
		say("lga_vpu: the codec's subsystem is still on\n");
	}
}

static void
service(void *arg __unused, wait_result_t wr __unused)
{
	uint32_t size = 0;
	uint8_t *file = firmware_file(&size);

	if (file != NULL) {
		const char *why = wave6_firmware_wrong(file, size, LGA_VPU_FW_MAX);

		say("lga_vpu: %s, %u bytes: %s\n", FW_PATH, size, why != NULL ? why : "can be the codec's firmware");
		if (why == NULL && asked >= 4) {
			hand_over(file, size);
		}
		kfree_data(file, size);
	}
	thread_terminate(current_thread());
}

void
hakios_lga_vpu_service(uint32_t mode, const struct lga_vpu_hw *block)
{
	thread_t thread;

	if (asked != 0) {
		return;                                 /* once in a boot */
	}
	asked = mode;
	hw = (struct lga_vpu_fw_hw){ block, fw_kernels, fw_open, fw_map, fw_wr32, fw_clean, fw_unmap, fw_send, fw_recv, NULL };
	/* the root is mounted later than this runs: a thread waits for it */
	if (kernel_thread_start(service, NULL, &thread) != KERN_SUCCESS) {
		say("lga_vpu: no thread to read the firmware from\n");
		return;
	}
	thread_deallocate(thread);
}
