/*
 * hakios.ufs_data.c: the data volume: darwin from its first writable block, or USERDATA, as one device.
 */
#include "hakios.ufs_internal.h"

static LCK_MTX_DECLARE(ufs_data_mtx, &ufs_lck_grp);     /* one write of the data volume at a time */

/* ---- the data volume: darwin from UFS_WRITE_FIRST on, or USERDATA from its first block ---- */

bool
ufs_is_data(dev_t dev)
{
	return ufs_ready && ufs_write_part >= 0 && (uint32_t)minor(dev) == UFS_DATA_MINOR;
}

uint64_t
ufs_data_bytes(void)
{
	return ufs_part_bytes((uint32_t)ufs_write_part) - ufs_write_first * 4096;
}

/*
 * How the data volume writes: only written, when the loader can (BLOCK_CAN_FAST), the flash's cache flushed when the
 * file system asks (DKIOCSYNCHRONIZE: HFS Plus's journal, where the order of what reaches the flash matters); else as
 * /dev/rufs_darwin writes, each flushed and read back, which is safe and slow.
 */
uint32_t
ufs_data_op(void)
{
	return (ufs_page->write_caps & BLOCK_CAN_FAST) ? BLOCK_OP_WRITE_FAST : BLOCK_OP_WRITE;
}

static int
ufs_data_flush(void)
{
	int error;

	if (ufs_nufs_on) {
		/* ufs=3: the device's cache, through this kernel's own driver (SYNCHRONIZE CACHE to USERDATA's unit) */
		lck_mtx_lock(&ufs_write_mtx);
		error = ufshc_sync();
		lck_mtx_unlock(&ufs_write_mtx);
		return error;
	}
	if (ufs_data_op() != BLOCK_OP_WRITE_FAST) {
		return 0;               /* every write was flushed already */
	}
	lck_mtx_lock(&ufs_write_mtx);
	lck_mtx_lock(&ufs_lock);
	/* one block in bounds, for the loader's checks; nothing of it is touched */
	error = ufshc_list_in() ? EIO : ufs_request(BLOCK_OP_FLUSH, (uint32_t)ufs_write_part, ufs_write_first, 1, NULL, NULL);
	lck_mtx_unlock(&ufs_lock);
	lck_mtx_unlock(&ufs_write_mtx);
	return error;
}

/*
 * Bytes [offset, offset + len) of the data volume, read into p or written from it. A write that is not whole blocks
 * of 4096 (the device may be counted in 512-byte ones) is made whole here: the blocks around it read, patched,
 * written.
 */
static int
ufs_data_io(bool write, uint64_t offset, uint8_t *p, uint64_t len)
{
	uint64_t base = ufs_write_first * 4096, size = ufs_data_bytes();
	uint8_t *bounce;
	int error = 0;

	if (offset > size || len > size - offset) {
		return EINVAL;
	}
	if (!write) {
		return ufs_read((uint32_t)ufs_write_part, base + offset, p, len);
	}
	lck_mtx_lock(&ufs_data_mtx);
	if (offset % 4096 == 0 && len % 4096 == 0) {
		error = ufs_write(ufs_data_op(), (uint32_t)ufs_write_part, base + offset, p, len);
		lck_mtx_unlock(&ufs_data_mtx);
		return error;
	}
	bounce = kalloc_data(ufs_buffer_size, Z_WAITOK);
	if (bounce == NULL) {
		lck_mtx_unlock(&ufs_data_mtx);
		return ENOMEM;
	}
	while (len > 0 && error == 0) {
		uint64_t first = offset & ~4095ULL, skip = offset - first;
		uint64_t span = (skip + len + 4095) & ~4095ULL, take;

		if (span > ufs_buffer_size) {
			span = ufs_buffer_size;
		}
		take = MIN(span - skip, len);
		error = ufs_read((uint32_t)ufs_write_part, base + first, bounce, span);
		if (error == 0) {
			memcpy(bounce + skip, p, (size_t)take);
			error = ufs_write(ufs_data_op(), (uint32_t)ufs_write_part, base + first, bounce, span);
		}
		offset += take;
		p += take;
		len -= take;
	}
	kfree_data(bounce, ufs_buffer_size);
	lck_mtx_unlock(&ufs_data_mtx);
	return error;
}

void
ufs_data_strategy(buf_t bp)
{
	uint64_t offset = (uint64_t)buf_blkno(bp) * ufs_data_bsize, len = buf_count(bp), size = ufs_data_bytes();
	caddr_t mapped;
	int error;

	if (offset >= size) {
		buf_seterror(bp, offset == size ? 0 : EINVAL);
		buf_setresid(bp, buf_count(bp));
		buf_biodone(bp);
		return;
	}
	len = MIN(len, size - offset);
	/* HFS Plus's cluster I/O hands over pages with no kernel address yet: buf_map() gives them one */
	if ((error = buf_map(bp, &mapped)) == 0) {
		error = ufs_data_io(!(buf_flags(bp) & B_READ), offset, (uint8_t *)mapped, len);
		buf_unmap(bp);
	}
	buf_setresid(bp, (uint32_t)(buf_count(bp) - (error ? 0 : len)));
	if (error) {
		buf_seterror(bp, error);
	}
	buf_biodone(bp);
}

int
ufs_data_ioctl(u_long cmd, caddr_t data)
{
	switch (cmd) {
	case DKIOCGETBLOCKSIZE:
		*(uint32_t *)data = ufs_data_bsize;
		return 0;
	case DKIOCSETBLOCKSIZE:
		if (*(uint32_t *)data < 512 || *(uint32_t *)data > 4096 ||
		    (*(uint32_t *)data & (*(uint32_t *)data - 1)) != 0) {
			return EINVAL;
		}
		ufs_data_bsize = *(uint32_t *)data;
		return 0;
	case DKIOCGETPHYSICALBLOCKSIZE:
		*(uint32_t *)data = 4096;
		return 0;
	case DKIOCGETBLOCKCOUNT:
		*(uint64_t *)data = ufs_data_bytes() / ufs_data_bsize;
		return 0;
	case DKIOCISWRITABLE:
		*(uint32_t *)data = 1;
		return 0;
	case DKIOCGETMAXBLOCKCOUNTREAD:
	case DKIOCGETMAXBLOCKCOUNTWRITE:
		*(uint64_t *)data = ufs_buffer_size / ufs_data_bsize;
		return 0;
	case DKIOCSYNCHRONIZE:
	case DKIOCSYNCHRONIZECACHE:
		return ufs_data_flush();
	default:
		return ENOTTY;
	}
}
