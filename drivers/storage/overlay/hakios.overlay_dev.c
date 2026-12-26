/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.overlay_dev.c: a root file system that can be written and writes nothing: /dev/overlay0, the bytes of a disk that is only read,
 * with every write kept in memory (hakios.overlay.h) and gone at the next start.
 *
 *   ufs_root=ram:NAME   over the partition NAME of the phone's flash. The flash driver is asked to read and nothing else: no
 *                       ufs_native_allow= is needed, and with ufs_native_ro=1 it refuses every write besides.
 *   ufs_root=usb        over the image a computer serves on the USB cable (hakios.usb_disk.c)
 *   ufs_root=loop:NAME  the same as usb, but the requests are answered in this kernel from the partition NAME: the protocol tried
 *                       where there is no USB port (QEMU)
 *
 * With rootrw=1. cow_mb=N: how much memory the writes may take (a quarter of the machine's by default, and never more than a third).
 * What the file system frees (DKIOCUNMAP: deleted files) is memory for new writes, so the limit is one of what iOS has on the disk at a
 * time, not of all it ever wrote. The file system asks for the room there is (DKIOCGETROOM), so iOS sees a disk of this size and a full
 * one gives ENOSPC. Past that a write to a new place fails, is said, and counted in kern.hakios.overlay.
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <miscfs/devfs/devfs.h>
#include <os/atomic_private.h>
#include <pexpert/pexpert.h>
#include <sys/buf.h>
#include <sys/conf.h>
#include <sys/disk.h>
#include <sys/errno.h>
#include <sys/fcntl.h>
#include <sys/param.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <vm/vm_kern.h>
#if __has_include(<vm/vm_kern_xnu.h>)
#include <vm/vm_kern_xnu.h>
#endif

#include "hakios.overlay.h"
#include "hakios.overlay_dev.h"
#include "hakios.usb_disk_dev.h"

#ifndef DKIOCGETROOM            /* the xnu fork's sys/disk_private.h: what sweet_hfs asks its disk */
#define DKIOCGETROOM            _IOR('d', 240, uint64_t)
#endif
#define OVL_NATIVE              4096u
#define OVL_MAX_TRANSFER        (1u << 20)
#define OVL_SPARE               16u             /* slabs kept ready: a write may be what the memory it needs is waiting for */

static struct overlay ovl;
static bool ovl_ready;
static int ovl_bmajor = -1;
static uint32_t ovl_bsize = OVL_NATIVE;
static char ovl_name[40];
static uint8_t *ovl_spare[OVL_SPARE];
static uint32_t ovl_spares;
static uint64_t ovl_failed;             /* reads of the disk below that failed */
static uint64_t ovl_freed;              /* pieces the file system gave back */
static bool ovl_full_said;

static LCK_GRP_DECLARE(ovl_grp, "hakios.overlay");
static LCK_RW_DECLARE(ovl_lock, &ovl_grp);      /* readers side by side; a writer alone */
static LCK_MTX_DECLARE(ovl_spare_mtx, &ovl_grp);

static uint8_t *
ovl_slab(bool wait)
{
	vm_offset_t va = 0;

	return kmem_alloc(kernel_map, &va, OVL_SLAB, KMA_DATA | (wait ? 0 : KMA_NOPAGEWAIT), VM_KERN_MEMORY_DIAG) == KERN_SUCCESS ? (uint8_t *)va : NULL;
}

/* keeps the spare slabs, with all the time it takes: nothing waits for it */
static void
ovl_keeper(__unused void *arg, __unused wait_result_t w)
{
	lck_mtx_lock(&ovl_spare_mtx);
	for (;;) {
		while (ovl_spares < OVL_SPARE && ovl.slabs + ovl_spares < ovl.slabs_max) {
			uint8_t *s;

			lck_mtx_unlock(&ovl_spare_mtx);
			s = ovl_slab(true);
			lck_mtx_lock(&ovl_spare_mtx);
			if (s == NULL) {
				break;
			}
			ovl_spare[ovl_spares++] = s;    /* (only this thread adds) */
		}
		(void)msleep(&ovl_spares, &ovl_spare_mtx, PRIBIO, "overlay", NULL);
	}
}

/* overlay_write()'s, under the lock */
static uint8_t *
ovl_slab_new(uint32_t bytes)
{
	uint8_t *s = NULL;

	if (bytes != OVL_SLAB) {
		return NULL;
	}
	lck_mtx_lock(&ovl_spare_mtx);
	if (ovl_spares != 0) {
		s = ovl_spare[--ovl_spares];
	}
	wakeup(&ovl_spares);
	lck_mtx_unlock(&ovl_spare_mtx);
	s = s != NULL ? s : ovl_slab(false);
	if (s != NULL && (ovl.slabs + 1) % 128 == 0) {
		printf("overlay: %u MB of writes held in memory, of %u\n", ovl.slabs + 1, ovl.slabs_max);
	}
	return s;
}

static int
ovl_below(__unused void *ctx, uint64_t offset, uint8_t *to, uint64_t len)
{
	int error = ((const struct ovl_disk *)ctx)->read(offset, to, len);

	if (error != 0 && os_atomic_inc(&ovl_failed, relaxed) <= 8) {
		printf("overlay: %s: a read of %llu bytes at %llu failed (%d)\n", ovl_name, len, offset, error);
	}
	return error;
}

static int
ovl_open(__unused dev_t dev, __unused int flags, __unused int devtype, __unused proc_t p)
{
	return ovl_ready ? 0 : ENXIO;
}

static int
ovl_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused proc_t p)
{
	return 0;
}

static void
ovl_strategy(buf_t bp)
{
	uint64_t offset, len = buf_count(bp), done = 0;
	caddr_t data = (caddr_t)buf_dataptr(bp);
	bool mapped = false;
	int error = 0;

	if (!ovl_ready) {
		error = ENXIO;
		goto out;
	}
	offset = (uint64_t)buf_blkno(bp) * ovl_bsize;
	if (offset >= ovl.size) {
		error = offset == ovl.size && (buf_flags(bp) & B_READ) ? 0 : EINVAL;
		goto out;
	}
	len = len < ovl.size - offset ? len : ovl.size - offset;
	if (data == NULL) {             /* pages with no mapping of the kernel's (cluster I/O) */
		if (buf_map(bp, &data) != 0 || data == NULL) {
			error = EIO;
			goto out;
		}
		mapped = true;
	}
	if (buf_flags(bp) & B_READ) {
		lck_rw_lock_shared(&ovl_lock);
		error = overlay_read(&ovl, offset, (uint8_t *)data, len) == OVL_OK ? 0 : EIO;
		lck_rw_unlock_shared(&ovl_lock);
	} else {
		int e;

		lck_rw_lock_exclusive(&ovl_lock);
		e = overlay_write(&ovl, offset, (const uint8_t *)data, len);
		if (e == OVL_FULL && !ovl_full_said) {
			ovl_full_said = true;
			printf("overlay: FULL: the writes have %u of %u MB and get no more: writes to new places fail from here on (cow_mb=)\n",
			    ovl.slabs, ovl.slabs_max);
		}
		lck_rw_unlock_exclusive(&ovl_lock);
		error = e == OVL_OK ? 0 : e == OVL_FULL ? ENOSPC : EIO;
	}
	if (mapped) {
		(void)buf_unmap(bp);
	}
	done = error == 0 ? len : 0;
out:
	buf_setresid(bp, (uint32_t)(buf_count(bp) - done));
	if (error != 0) {
		buf_seterror(bp, error);
	}
	buf_biodone(bp);
}

/* what the file system no longer needs; its extents are in kernel memory */
static void
ovl_unmap(const dk_unmap_t *u)
{
	for (uint32_t i = 0; i < u->extentsCount; i++) {
		lck_rw_lock_exclusive(&ovl_lock);       /* (one at a time: a mount's list is long) */
		ovl_freed += overlay_unmap(&ovl, u->extents[i].offset, u->extents[i].length);
		lck_rw_unlock_exclusive(&ovl_lock);
	}
}

static int
ovl_ioctl(__unused dev_t dev, u_long cmd, caddr_t data, __unused int fflag, proc_t p)
{
	uint32_t v;

	if (!ovl_ready) {
		return ENXIO;
	}
	switch (cmd) {
	case DKIOCGETBLOCKSIZE:
		*(uint32_t *)data = ovl_bsize;
		return 0;
	case DKIOCSETBLOCKSIZE:         /* spec_open() sets 512 and back */
		v = *(uint32_t *)data;
		if (v < 512 || v > OVL_NATIVE || (v & (v - 1)) != 0) {
			return EINVAL;
		}
		ovl_bsize = v;
		return 0;
	case DKIOCGETPHYSICALBLOCKSIZE:
		*(uint32_t *)data = OVL_NATIVE;
		return 0;
	case DKIOCGETBLOCKCOUNT:
		*(uint64_t *)data = ovl.size / ovl_bsize;
		return 0;
	case DKIOCISWRITABLE:
		*(uint32_t *)data = 1;
		return 0;
	case DKIOCGETMAXBLOCKCOUNTREAD:
	case DKIOCGETMAXBLOCKCOUNTWRITE:
		*(uint64_t *)data = OVL_MAX_TRANSFER / ovl_bsize;
		return 0;
	case DKIOCGETFEATURES:
		*(uint32_t *)data = DK_FEATURE_FORCE_UNIT_ACCESS | DK_FEATURE_UNMAP;
		return 0;
	case DKIOCGETROOM:              /* (read without the lock: a number that moves anyway) */
		*(uint64_t *)data = overlay_room(&ovl);
		return 0;
	case DKIOCUNMAP:
		if (p != kernproc) {
			return ENOTTY;          /* a program's extents would be at an address of its own */
		}
		ovl_unmap((const dk_unmap_t *)(void *)data);
		return 0;
	case DKIOCSYNCHRONIZECACHE:
	case DKIOCSYNCHRONIZE:
		return 0;               /* a write is where it will ever be when it returns */
	default:
		return ENOTTY;
	}
}

static int
ovl_psize(__unused dev_t dev)
{
	return ovl_ready ? (int)ovl_bsize : -1;
}

static const struct bdevsw ovl_bdevsw = {
	.d_open     = ovl_open,
	.d_close    = ovl_close,
	.d_strategy = ovl_strategy,
	.d_ioctl    = ovl_ioctl,
	.d_dump     = eno_dump,
	.d_psize    = ovl_psize,
	.d_type     = D_DISK,
};

SYSCTL_DECL(_kern_hakios);

static int
ovl_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(arg1, arg2, oidp)
	char s[256];

	if (!ovl_ready) {
		return SYSCTL_OUT(req, "none", sizeof("none"));
	}
	snprintf(s, sizeof(s), "%s: %llu MB, %llu KB of it written and in memory (%u MB taken of %u), %llu writes refused, %llu reads failed, %llu KB given back",
	    ovl_name, ovl.size >> 20, (uint64_t)ovl.used * (OVL_PIECE >> 10), ovl.slabs, ovl.slabs_max, ovl.refused, ovl_failed,
	    ovl_freed * (OVL_PIECE >> 10));
	return SYSCTL_OUT(req, s, strlen(s) + 1);
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, overlay, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, ovl_sysctl, "A",
    "the root whose writes stay in memory: how much of it does");

/* ---- the partition below (ram:NAME) ---- */

static char ovl_part[36];

static int
ovl_part_read(uint64_t offset, uint8_t *to, uint64_t len)
{
	return hakios_ufs_read_partition(ovl_part, offset, to, len, NULL);
}

static struct ovl_disk ovl_part_disk = { .read = ovl_part_read };

static int
ovl_start(const struct ovl_disk *disk)
{
	uint64_t third = max_mem / 3 >> 20;
	uint32_t mb = (uint32_t)(max_mem / 4 >> 20), pieces = overlay_pieces(disk->size);
	uint32_t *map;
	uint8_t **slab;
	thread_t t;

	(void)PE_parse_boot_argn("cow_mb", &mb, sizeof(mb));
	mb = mb < 64 ? 64 : mb;
	mb = mb > third ? (uint32_t)third : mb;
	mb = mb > OVL_NUMBER / OVL_SLAB_PIECES ? OVL_NUMBER / OVL_SLAB_PIECES : mb;
	if (pieces == 0 || disk->size % OVL_NATIVE != 0) {
		printf("overlay: %s: %llu bytes are not a disk's size\n", ovl_name, disk->size);
		return EINVAL;
	}
	map = kalloc_data((vm_size_t)pieces * sizeof(*map), Z_WAITOK | Z_ZERO);
	slab = kalloc_type(uint8_t *, mb, Z_WAITOK | Z_ZERO);
	if (map == NULL || slab == NULL) {
		return ENOMEM;
	}
	overlay_init(&ovl, disk->size, map, slab, mb);  /* (a slab is one megabyte) */
	_Static_assert(OVL_SLAB == 1u << 20, "cow_mb= counts slabs");
	_Static_assert(OVL_QUARTER == 4096, "a file system's block");
	ovl.below = ovl_below;
	ovl.ctx = __DECONST(void *, disk);
	ovl.slab_new = ovl_slab_new;
	ovl_bmajor = bdevsw_add(-1, &ovl_bdevsw);
	if (ovl_bmajor < 0) {
		return ENXIO;
	}
	(void)devfs_make_node(makedev(ovl_bmajor, 0), DEVFS_BLOCK, UID_ROOT, GID_OPERATOR, 0640, "overlay0");
	if (kernel_thread_start(ovl_keeper, NULL, &t) == KERN_SUCCESS) {
		thread_deallocate(t);
	}
	ovl_ready = true;
	printf("overlay: the root is %s, %llu MB, only ever read; its writes go to memory, %u MB at most, and are gone at the next start\n",
	    ovl_name, disk->size >> 20, mb);
	return 0;
}

bool
hakios_overlay_root(const char *name, dev_t *dev, int *error)
{
	const struct ovl_disk *disk = NULL;

	if (strncmp(name, "ram:", 4) != 0 && strncmp(name, "loop:", 5) != 0 && strcmp(name, "usb") != 0) {
		return false;
	}
	*error = 0;
	if (!ovl_ready) {
		strlcpy(ovl_name, name, sizeof(ovl_name));
		if (name[0] == 'r') {
			strlcpy(ovl_part, name + 4, sizeof(ovl_part));
			*error = hakios_ufs_read_partition(ovl_part, 0, NULL, 0, &ovl_part_disk.size);
			disk = &ovl_part_disk;
		} else {
			*error = usb_disk_find(name[0] == 'l' ? name + 5 : NULL, &disk);
		}
		*error = *error != 0 ? *error : ovl_start(disk);
	}
	if (*error == 0) {
		*dev = makedev(ovl_bmajor, 0);
	} else {
		printf("overlay: no root on %s (%d)\n", name, *error);
	}
	return true;
}
