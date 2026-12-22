/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.ufs_rw.c: the partitions the write guard lets be written (own mode on a SoC that has one, ufs_native_allow=), as
 * devices a file system can be mounted from for writing: their list, the write of any run of bytes, FUA, the cache flush,
 * and the ioctls that say so. Every other partition's device goes on refusing writes (hakios.ufs_dev.c). Nothing here
 * decides what may be written: the controller's driver does, again, of every command (hakios.ufshc_guard.c).
 */
#include "hakios.ufs_internal.h"

static bool ufs_rw_part[BLOCK_MAX_PARTS];       /* set once, at the start */
static bool ufs_rw_checked;                     /* the partition tables were read again since the start (ufs_rw_open) */
static uint64_t ufs_rw_edges;                   /* writes of part of a block: read, changed, written */
/*
 * Shared by writes of whole blocks, which run side by side as far as the controller has slots; alone for one of part of a
 * block, which reads the block, changes it and writes it back.
 */
static LCK_RW_DECLARE(ufs_rw_lock, &ufs_lck_grp);

SYSCTL_DECL(_kern_hakios);
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_rw_edges, CTLFLAG_RD | CTLFLAG_LOCKED, &ufs_rw_edges,
    "writes of part of a block of a partition the write guard allows: read, changed and written back");

/* partition part takes writes through its block device */
bool
ufs_rw_is(uint32_t part)
{
	return ufs_own && part < BLOCK_MAX_PARTS && ufs_rw_part[part];
}

/*
 * The guard armed for the names ufs_native_allow= lists, and the table's entry of each partition it then lets be written.
 * What this file calls the partition and what the guard read must be the same blocks, or nothing is written.
 */
void
ufs_rw_start(void)
{
	static char names[128];
	uint32_t encrypt = 0, tail;
	uint64_t first, blocks;
	const char *name;
	uint8_t lun;

	/* ufs_native_allow=NAME[,NAME...]: the partitions of this port's own that may be written where the flash is Android's too; none by default */
	if (!PE_parse_boot_arg_str("ufs_native_allow", names, sizeof(names)) || names[0] == 0) {
		return;
	}
	if (strlen(names) >= sizeof(names) - 1) {
		printf("ufs: own: ufs_native_allow= is too long to have been read whole: refused; nothing takes writes\n");
		return;
	}
	if (!ufshc_guarded()) {
		printf("ufs: own: ufs_native_allow=%s: this controller has no write guard: refused (ufs_native_write= is its way)\n", names);
		return;
	}
	if (ufshc_guard_arm(names) != 0) {
		return;                 /* (said) */
	}
	for (uint32_t i = 0; ufshc_guard_allowed(i, &lun, &first, &blocks, &name); i++) {
		uint32_t part = ufs_entry(name);

		if (part == BLOCK_MAX_PARTS || (ufs_page->part[part].flags & BLOCK_PART_UNIT) || ufs_lun[part] != lun ||
		    ufs_page->part[part].start_lba != first || ufs_page->part[part].blocks != blocks ||
		    ufs_page->part[part].block_size != 4096) {
			ufshc_guard_stop("the driver's own table has an allowed partition somewhere else");
			return;
		}
	}
	/* ufs_native_encrypt=N: what those are encrypted with by the host: 0 nothing, 1 look, 3 keys tried, 4 the partition encrypted */
	(void)PE_parse_boot_argn("ufs_native_encrypt", &encrypt, sizeof(encrypt));
	if (!ufshc_encrypt_start(encrypt, &tail)) {
		return;                 /* (said) */
	}
	for (uint32_t i = 0; ufshc_guard_allowed(i, &lun, &first, &blocks, &name); i++) {
		uint32_t part = ufs_entry(name);

		ufs_page->part[part].blocks = blocks - tail;    /* (its end is the encryption's own) */
		ufs_rw_part[part] = true;
		if (ufs_own_write_part < 0) {
			ufs_own_write_part = (int)part;         /* (the one ufs_native_test= tries) */
		}
		printf("ufs: own: /dev/ufs_%s and /dev/rufs_%s take writes\n", name, name);
	}
}

/* before it is written through a new opening (a mount): the partition tables read again; 0, or EROFS */
int
ufs_rw_open(uint32_t part)
{
	int error = ufs_rw_is(part) ? ufshc_guard_recheck() : EROFS;

	if (error == 0) {
		ufs_rw_checked = true;
	}
	return error;
}

/* part of one block: bytes [offset, offset + len) inside one of its 4 KB */
static int
ufs_rw_edge(uint32_t part, uint64_t offset, const uint8_t *src, uint64_t len, bool through)
{
	uint8_t *block = kalloc_data(4096, Z_WAITOK);
	uint64_t at = offset & ~4095ULL, on = ufs_lun_offset[part] + at;
	int error;

	if (block == NULL) {
		return ENOMEM;
	}
	error = ufshc_read(ufs_lun[part], on, block, 4096);
	if (error == 0) {
		memcpy(block + (offset - at), src, (size_t)len);
		error = (through ? ufshc_write_through : ufshc_write)(ufs_lun[part], on, block, 4096);
		ufs_rw_edges++;
	}
	kfree_data(block, 4096);
	return error;
}

/* bytes [offset, offset + len) of the partition from src; through: on the medium when this returns */
int
ufs_rw_write(uint32_t part, uint64_t offset, const uint8_t *src, uint64_t len, bool through)
{
	uint64_t size = ufs_part_bytes(part), all = len;
	bool whole = offset % 4096 == 0 && len % 4096 == 0;
	int error = 0;

	if (!ufs_rw_is(part) || offset > size || len > size - offset) {
		os_atomic_inc(&ufs_write_refused, relaxed);
		return EROFS;
	}
	if (!ufs_rw_checked && (error = ufs_rw_open(part)) != 0) {
		return error;           /* (a root file system is written without its device being opened for it) */
	}
	whole ? lck_rw_lock_shared(&ufs_rw_lock) : lck_rw_lock_exclusive(&ufs_rw_lock);
	while (len > 0 && error == 0) {
		uint64_t in = offset % 4096, take = in == 0 && len >= 4096 ? len & ~4095ULL : 4096 - in < len ? 4096 - in : len;

		error = in == 0 && take >= 4096 ? (through ? ufshc_write_through : ufshc_write)(ufs_lun[part],
		    ufs_lun_offset[part] + offset, src, take) : ufs_rw_edge(part, offset, src, take, through);
		offset += take;
		src += take;
		len -= take;
	}
	whole ? lck_rw_unlock_shared(&ufs_rw_lock) : lck_rw_unlock_exclusive(&ufs_rw_lock);
	if (error == 0) {
		os_atomic_inc(&ufs_writes, relaxed);
		os_atomic_add(&ufs_write_bytes, all, relaxed);
	} else {
		os_atomic_inc(&ufs_write_errors, relaxed);
	}
	return error;
}

/* a write of the block device's: bytes [offset, ...) of a partition ufs_rw_is() of */
void
ufs_rw_strategy(buf_t bp, uint32_t part, uint64_t offset)
{
	caddr_t src = (caddr_t)buf_dataptr(bp);
	uint32_t len = buf_count(bp);
	bool mapped = false;
	int error = 0;

	if (src == NULL && len != 0) {          /* (pages with no kernel mapping: cluster I/O) */
		error = buf_map(bp, &src) != 0 || src == NULL ? EIO : 0;
		mapped = error == 0;
	}
	if (error == 0) {
		error = ufs_rw_write(part, offset, (const uint8_t *)src, len, (buf_flags(bp) & B_FUA) != 0);
	}
	if (mapped) {
		(void)buf_unmap(bp);
	}
	buf_setresid(bp, error ? len : 0);
	if (error) {
		buf_seterror(bp, error);
	}
	buf_biodone(bp);
}

/* the ioctls a partition that takes writes answers differently from the others; false: not one of them */
bool
ufs_rw_ioctl(uint32_t part, u_long cmd, caddr_t data, uint32_t bsize, int *error)
{
	*error = 0;
	switch (cmd) {
	case DKIOCISWRITABLE:
		*(uint32_t *)data = ufs_rw_open(part) == 0;
		return true;
	case DKIOCGETMAXBLOCKCOUNTWRITE:
		*(uint64_t *)data = ufs_buffer_size / bsize;
		return true;
	case DKIOCGETFEATURES:
		/* (no unmap: this driver never sends UNMAP) */
		*(uint32_t *)data = DK_FEATURE_FORCE_UNIT_ACCESS;
		return true;
	case DKIOCSYNCHRONIZECACHE:
	case DKIOCSYNCHRONIZE:                  /* (a barrier too: a flush is one, and more) */
		*error = ufshc_sync();
		return true;
	default:
		return false;
	}
}
