// SPDX-License-Identifier: MIT-0
/*
 * hakios.shannon_load.c: RADIO's table of contents read, the image copied into the CP's memory, the NV data put in place
 * (cp_nv: zeros, the builder's file, or EFS's /nv_data.bin read READ-ONLY into RAM) and the secure world's check.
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
#include "hakios.ext4ro.h"
#include "hakios.shannon_internal.h"

bool
read_toc(void)
{
	static uint8_t head[4096];
	uint64_t size = 0;
	int error = ENXIO;

	/* the storage may come up after this thread: two minutes for it */
	for (uint32_t waited = 0; waited < 240; waited++) {
		error = hakios_ufs_read_partition("RADIO", 0, NULL, 0, &size);
		if (error == 0) {
			break;
		}
		IOSleep(500);
	}
	if (error != 0 || size < sizeof(head)) {
		say("cp: no RADIO partition to read (error %d, %llu bytes)\n", error, size);
		return false;
	}
	error = hakios_ufs_read_partition("RADIO", 0, head, sizeof(head), NULL);
	if (error != 0) {
		say("cp: RADIO's first block could not be read (error %d)\n", error);
		return false;
	}
	cp.ntoc = sipc_toc_parse(head, cp.toc, SHANNON_TOC_MAX);
	for (uint32_t i = 0; i < cp.ntoc; i++) {
		const struct toc_entry *e = &cp.toc[i];

		say("cp: RADIO (%llu bytes) entry %u: %s at %#x in the partition, for the CP at %#x, %u bytes, CRC %#x\n", size,
		    i, e->name, e->offset, e->address, e->size, e->crc);
	}
	cp.boot = sipc_toc_find(cp.toc, cp.ntoc, "BOOT");
	cp.main = sipc_toc_find(cp.toc, cp.ntoc, "MAIN");
	cp.vss = sipc_toc_find(cp.toc, cp.ntoc, "VSS");
	cp.nv = sipc_toc_find(cp.toc, cp.ntoc, "NV");
	if (!shannon_toc_usable(cp.toc, cp.ntoc, cp.boot, cp.main, size)) {
		say("cp: RADIO's table of contents is not the one this driver knows: nothing is loaded\n");
		return false;
	}
	/* the image's own memory table, 0xA0 into BOOT: "MEMn", the CP's size, the rest's size, a count, then
	 * (tag, offset, size) entries. Samsung's kernel gives the secure world the memory's address when it is there. */
	{
		uint32_t count = shannon_toc_memtable(head, sizeof(head), cp.boot->offset);

		cp.mem_table = count != 0;
		if (cp.mem_table) {
			for (uint32_t i = 0; i < count; i++) {
				uint32_t t, a, s;

				shannon_toc_memtable_entry(head, cp.boot->offset, i, &t, &a, &s);
				say("cp: the image's memory table: %c%c%c at %#x, %#x bytes\n", (char)(t >> 16), (char)(t >> 8), (char)t,
				    a, s);
				if (shannon_toc_memtable_ipc_moved(t, a, s)) {
					say("cp: the image puts the IPC memory somewhere this driver does not expect: nothing is loaded\n");
					return false;
				}
			}
		} else {
			say("cp: the image has no memory table: the device tree's layout is used\n");
		}
	}
	return true;
}

/* ---- stage 2: loaded and checked ---- */


static bool
copy_entry(const struct toc_entry *e)
{
	uint32_t at = e->address - cp.boot->address;
	uint8_t *dst = (uint8_t *)cp.mem + at;
	uint64_t t0 = now_ms();
	uint32_t crc;

	for (uint32_t done = 0; done < e->size;) {
		uint32_t n = MIN(e->size - done, 1u << 20);
		int error = hakios_ufs_read_partition("RADIO", (uint64_t)e->offset + done, dst + done, n, NULL);

		if (error != 0) {
			say("cp: %s: RADIO could not be read at %#x (error %d)\n", e->name, e->offset + done, error);
			return false;
		}
		done += n;
	}
	crc = sipc_crc32(dst, e->size);
	say("cp: %s: %u bytes of RADIO at %#x copied to the CP's memory at %#x in %llu ms; read back, their CRC is %#x, "
	    "the table's %#x: %s\n", e->name, e->size, e->offset, at, now_ms() - t0, crc, e->crc,
	    crc == e->crc ? "THE SAME" : "DIFFERENT");
	return crc == e->crc;
}

/* cp_nv=2: EFS read through hakios_ufs_read_partition, which only reads (bsd/dev/herolte_ufs.c) */
static int
efs_read(__unused void *ctx, uint64_t off, void *dst, uint32_t len)
{
	return hakios_ufs_read_partition("EFS", off, dst, len, NULL);
}

/*
 * cp_nv=2: /nv_data.bin of the EFS partition into cp.nv_ram (size bytes, the NV place's size), read-only. EFS is not
 * mounted and nothing is ever written to it: the reader has no write path, and the copy stays in kernel memory for the
 * run. Logged: sizes, and the first four hex digits of the copy's CRC-32. Nothing of its bytes.
 */
static bool
nv_from_efs(uint32_t size)
{
	struct ext4ro fs = { .read = efs_read, .ctx = NULL };
	uint64_t part = 0, got = 0, t0 = now_ms();
	int e;

	if ((e = hakios_ufs_read_partition("EFS", 0, NULL, 0, &part)) != 0) {
		say("cp: cp_nv=2: the EFS partition cannot be read (errno %d): not going on\n", e);
		return false;
	}
	if ((e = ext4ro_open(&fs)) != 0) {
		say("cp: cp_nv=2: EFS (%llu bytes) is no ext4 this reader knows (errno %d): not going on\n", part, e);
		return false;
	}
	fs.blk = kalloc_data(fs.block_size, Z_WAITOK);
	fs.blk2 = kalloc_data(fs.block_size, Z_WAITOK);
	cp.nv_ram = kalloc_data(size, Z_WAITOK | Z_ZERO);
	if (fs.blk == NULL || fs.blk2 == NULL || cp.nv_ram == NULL) {
		e = ENOMEM;
	} else {
		e = ext4ro_read_file(&fs, "/nv_data.bin", cp.nv_ram, size, &got);
	}
	if (fs.blk != NULL) {
		kfree_data(fs.blk, fs.block_size);
	}
	if (fs.blk2 != NULL) {
		kfree_data(fs.blk2, fs.block_size);
	}
	if (e != 0 || got != size) {
		say("cp: cp_nv=2: EFS's /nv_data.bin not read (errno %d, %llu bytes, the NV place has %u): not going on\n", e,
		    got, size);
		if (cp.nv_ram != NULL) {
			bzero(cp.nv_ram, size);
			kfree_data(cp.nv_ram, size);
			cp.nv_ram = NULL;
		}
		return false;
	}
	cp.nv_ram_size = size;
	say("cp: NV: EFS's /nv_data.bin read READ-ONLY (EFS %llu bytes, ext4 blocks of %u; the file %u bytes, CRC-32 %04x..., "
	    "%llu ms): kept in RAM only\n", part, fs.block_size, size, sipc_crc32(cp.nv_ram, size) >> 16, now_ms() - t0);
	return true;
}

/* cp_pre (S-Boot pre-stage) = 1: the image, the VSS and the NV data were put in place and accepted by the secure world
 * before the UEFI ran (tools/starlte-modem-prestage/cppre.c); that memory is the secure world's now. Nothing is copied or checked again;
 * NV is read READ-ONLY into RAM once more, for the CP's RFS requests (cp_rfs). */
bool
load_pre_checked(void)
{
	say("cp: cp_pre=1: no second load and no second check (the pre-stage's passed)\n");
	if (cp.nv_file == 2 && cp.nv != NULL) {
		if (!nv_from_efs(cp.nv->size)) {
			return false;
		}
		cp.nv_loaded = true;
		say("cp: NV: EFS's nv_data.bin kept in RAM for the CP's file requests (the pre-stage put the same copy in place)\n");
	}
	return true;
}

static bool
fill_nv(void)
{
	uint32_t at, size;
	uint8_t *dst;
	const uint8_t *file = NULL;
	uint64_t file_size = 0;

	if (cp.nv == NULL) {
		say("cp: the image names no NV place\n");
		return true;
	}
	at = cp.nv->address - cp.boot->address;
	size = cp.nv->size;
	if (cp.nv->address < cp.main->address + cp.main->size || (uint64_t)at + size > CP_IPC_OFFSET || size > (4u << 20)) {
		say("cp: the NV place (%#x, %u bytes) is not where this driver expects one: left alone\n", at, size);
		return false;
	}
	dst = (uint8_t *)cp.mem + at;
	if (cp.nv_file == 2) {
		if (!nv_from_efs(size)) {
			return false;
		}
		memcpy(dst, cp.nv_ram, size);
		cp.nv_loaded = true;
		say("cp: NV: the RAM copy of EFS's nv_data.bin (%u bytes) copied to the CP's memory at %#x\n", size, at);
	} else if (cp.nv_file) {
		file = hakios_image_file("fw", "nv_data.bin", &file_size, NULL);
		if (file == NULL || file_size != size) {
			say("cp: cp_nv=1, but the boot image carries no nv_data.bin of %u bytes (found %llu): not going on\n", size,
			    file_size);
			return false;
		}
		memcpy(dst, file, size);
		cp.nv_loaded = true;
		say("cp: NV: the builder's nv_data.bin (%u bytes, never from the EFS partition by this kernel) copied to the "
		    "CP's memory at %#x\n", size, at);
	} else {
		bzero(dst, size);
		say("cp: NV: the place at %#x (%u bytes) filled with zeros: the CP gets no non-volatile data in this run\n", at,
		    size);
	}
	return true;
}

bool
load_and_check(void)
{
	uint32_t answer;
	uint64_t mode;

	if (!cp_power_first()) {
		return false;
	}
	smc(SMC_SSS_CLK, 0, 0, 0);
	answer = (uint32_t)smc(SMC_CP, 2, 0, 0);
	smc(SMC_SSS_CLK, 1, 0, 0);
	say("cp: the secure world asked to open the CP's memory for loading (mode 2): it answered %#x (%s)\n", answer,
	    smc_error(answer));
	/* (Samsung's daemon goes on whatever this answers: "CP not working" is what a CP that never ran gives) */

	if (!copy_entry(cp.boot) || !copy_entry(cp.main)) {
		say("cp: the image in the CP's memory is not the image in RADIO: the secure world is not asked, nothing started\n");
		return false;
	}
	if (cp.vss != NULL && cp.vss_on) {
		if (cp.vss->address - cp.boot->address + (uint64_t)cp.vss->size > CP_IPC_OFFSET ||
		    cp.vss->address < cp.main->address + cp.main->size) {
			say("cp: VSS is not where this driver expects it: not copied\n");
		} else if (!copy_entry(cp.vss)) {
			return false;
		}
	}
	if (!fill_nv()) {
		return false;
	}

	mode = cp.mem_table ? CP_MEM_PA : 0;
	smc(SMC_SSS_CLK, 0, 0, 0);
	answer = (uint32_t)smc(SMC_CP, mode, cp.boot->size, cp.main->size);
	smc(SMC_SSS_CLK, 1, 0, 0);
	say("cp: THE SECURE WORLD'S CHECK of the image (mode 0, memory %#llx, BOOT %u bytes, MAIN %u bytes): it answered "
	    "%#x (%s)\n", mode, cp.boot->size, cp.main->size, answer, smc_error(answer));
	if (answer != 0) {
		say("cp: the secure world did not accept the image: stopping here, the CP is not started\n");
		return false;
	}
	return true;
}
