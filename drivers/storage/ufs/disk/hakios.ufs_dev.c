/*
 * hakios.ufs_dev.c: the devices: /dev/ufs_NAME and /dev/rufs_NAME of every partition, their open, close, strategy, ioctl and raw read and write.
 */
#include "hakios.ufs_internal.h"
#include "hakios.overlay_dev.h"

static uint32_t ufs_bsize[BLOCK_MAX_PARTS];   /* the block size each device is counted in (spec_open sets 512) */

/* ---- the devices ---- */

int
ufs_open(dev_t dev, int flags, __unused int devtype, __unused proc_t p)
{
	if (ufs_is_data(dev)) {
		if (flags & FWRITE) {
			lck_mtx_lock(&ufs_write_mtx);
			if (ufs_var_busy_pid != 0) {
				lck_mtx_unlock(&ufs_write_mtx);
				return EBUSY;   /* a saver is writing the packed store into darwin */
			}
			ufs_data_used = true;
			lck_mtx_unlock(&ufs_write_mtx);
		}
		return 0;
	}
	if (!ufs_ready || (uint32_t)minor(dev) >= ufs_parts || (ufs_page->part[minor(dev)].flags & BLOCK_PART_UNIT)) {
		return ENXIO;
	}
	if ((flags & FWRITE) && ufs_rw_is((uint32_t)minor(dev))) {
		return ufs_rw_open((uint32_t)minor(dev));       /* the partition tables read again first */
	}
	if (flags & FWRITE) {
		nufs_refused("/dev/ufs_%s opened for writing: a block device of this driver never writes",
		    nufs_pname((uint32_t)minor(dev)));
		return EROFS;           /* a block device of this driver never writes */
	}
	return 0;
}

/* The same, for the character devices: the one partition that takes writes may be opened for them. */
int
ufs_copen(dev_t dev, int flags, int devtype, proc_t p)
{
	if ((flags & FWRITE) && ufs_write_part >= 0 && (uint32_t)minor(dev) == (uint32_t)ufs_write_part) {
		if (ufs_data_used) {
			return EBUSY;   /* the data volume is in darwin this run */
		}
		flags &= ~FWRITE;
	}
	if ((flags & FWRITE) && ufs_own_writes((uint32_t)minor(dev)) && !ufs_rw_is((uint32_t)minor(dev))) {
		flags &= ~FWRITE;
	}
	return ufs_open(dev, flags, devtype, p);
}

int
ufs_close(dev_t dev, int flags, __unused int devtype, __unused proc_t p)
{
	int e = 0;

	if ((flags & FWRITE) && !ufs_is_data(dev) && ufs_own_writes((uint32_t)minor(dev)) && (e = ufshc_sync()) != 0) {
		printf("ufs: own: %s: SYNCHRONIZE CACHE at close failed (%d)\n", ufs_page->part[minor(dev)].name, e);
	}
	return e;
}

/* The last close of /dev/rufs_darwin ends the writing: this kernel's own transfer list goes back in. */
int
ufs_cclose(dev_t dev, int flags, int devtype, proc_t p)
{
	if (ufs_write_part >= 0 && (uint32_t)minor(dev) == (uint32_t)ufs_write_part) {
		ufs_write_restore();
	}
	return ufs_close(dev, flags, devtype, p);
}

void
ufs_strategy(buf_t bp)
{
	uint32_t part = (uint32_t)minor(buf_device(bp));
	uint64_t offset, len, size;
	int error;

	if (ufs_is_data(buf_device(bp))) {
		ufs_data_strategy(bp);
		return;
	}
	if (!ufs_ready || part >= ufs_parts) {
		buf_seterror(bp, ENXIO);
		buf_biodone(bp);
		return;
	}
	if (!(buf_flags(bp) & B_READ) && ufs_rw_is(part)) {
		ufs_rw_strategy(bp, part, (uint64_t)buf_blkno(bp) * ufs_bsize[part]);
		return;
	}
	if (!(buf_flags(bp) & B_READ)) {
		nufs_refused("a write to /dev/ufs_%s: a block device of this driver never writes", nufs_pname(part));
		buf_seterror(bp, EROFS);         /* this device never writes */
		buf_biodone(bp);
		return;
	}
	size = ufs_part_bytes(part);
	offset = (uint64_t)buf_blkno(bp) * ufs_bsize[part];
	len = buf_count(bp);
	if (offset >= size) {
		buf_seterror(bp, offset == size ? 0 : EINVAL);
		buf_setresid(bp, buf_count(bp));
		buf_biodone(bp);
		return;
	}
	if (offset + len > size) {
		len = size - offset;
	}
	/*
	 * A buffer of pages with no kernel mapping (cluster I/O: an exec's page-in on xnu-12377's HFS) has no data pointer:
	 * map it for the copy, as a block driver must (buf_map); a mapped one is read into as before.
	 */
	caddr_t dst = (caddr_t)buf_dataptr(bp);
	bool mapped = false;
	if (dst == NULL) {
		if (buf_map(bp, &dst) != 0 || dst == NULL) {
			buf_seterror(bp, EIO);
			buf_setresid(bp, buf_count(bp));
			buf_biodone(bp);
			return;
		}
		mapped = true;
	}
	error = ufs_read(part, offset, (uint8_t *)dst, len);
	if (mapped) {
		(void)buf_unmap(bp);
	}
	buf_setresid(bp, (uint32_t)(buf_count(bp) - (error ? 0 : len)));
	if (error) {
		buf_seterror(bp, error);
	}
	buf_biodone(bp);
}

int
ufs_ioctl(dev_t dev, u_long cmd, caddr_t data, __unused int fflag, __unused proc_t p)
{
	uint32_t part = (uint32_t)minor(dev), native;
	int error;

	if (ufs_is_data(dev)) {
		return ufs_data_ioctl(cmd, data);
	}
	if (!ufs_ready || part >= ufs_parts) {
		return ENXIO;
	}
	if (ufs_rw_is(part) && ufs_rw_ioctl(part, cmd, data, ufs_bsize[part], &error)) {
		return error;
	}
	native = ufs_page->part[part].block_size;
	switch (cmd) {
	case DKIOCGETBLOCKSIZE:
		*(uint32_t *)data = ufs_bsize[part];
		return 0;
	case DKIOCSETBLOCKSIZE:
		/*
		 * spec_open() sets the block size to 512 to count the device in 512-byte blocks and
		 * then back, and treats a refusal as a broken device; reads are by byte here, so any
		 * power of two from 512 to the native block size will do.
		 */
		if (*(uint32_t *)data < 512 || *(uint32_t *)data > native ||
		    (*(uint32_t *)data & (*(uint32_t *)data - 1)) != 0) {
			return EINVAL;
		}
		ufs_bsize[part] = *(uint32_t *)data;
		return 0;
	case DKIOCGETPHYSICALBLOCKSIZE:
		*(uint32_t *)data = native;
		return 0;
	case DKIOCGETBLOCKCOUNT:
		*(uint64_t *)data = ufs_part_bytes(part) / ufs_bsize[part];
		return 0;
	case DKIOCISWRITABLE:
		*(uint32_t *)data = 0;  /* the block device, which is what a filesystem would ask */
		return 0;
	case DKIOCGETMAXBLOCKCOUNTREAD:
		*(uint64_t *)data = ufs_buffer_size / ufs_bsize[part];
		return 0;
	default:
		return ENOTTY;
	}
}

int
ufs_psize(dev_t dev)
{
	uint32_t part = (uint32_t)minor(dev);

	if (ufs_is_data(dev)) {
		return (int)ufs_data_bsize;
	}
	return ufs_ready && part < ufs_parts ? (int)ufs_bsize[part] : -1;
}

/*
 * A read of /dev/rufs_NAME: a bufferful at a time into memory of this kernel's and out to the
 * reader with uiomove. Not physio, which hands the driver the reader's own address to copy to --
 * and this kernel may not touch user memory itself (PAN): the copy has to go through uiomove.
 * Nothing of this driver is held while it does, for a fault in the reader's memory can come back
 * here as a read of the storage.
 */
int
ufs_cread(dev_t dev, struct uio *uio, __unused int ioflag)
{
	uint32_t part = (uint32_t)minor(dev);
	uint64_t size;
	uint8_t *bounce;
	int error = 0;

	if (!ufs_ready || part >= ufs_parts) {
		return ENXIO;
	}
	size = ufs_part_bytes(part);
	if (uio_offset(uio) < 0) {
		return EINVAL;
	}
	bounce = kalloc_data(ufs_buffer_size, Z_WAITOK);
	if (bounce == NULL) {
		return ENOMEM;
	}
	while (error == 0 && uio_resid(uio) > 0 && (uint64_t)uio_offset(uio) < size) {
		uint64_t at = (uint64_t)uio_offset(uio), want = (uint64_t)uio_resid(uio);

		if (want > ufs_buffer_size) {
			want = ufs_buffer_size;
		}
		if (want > size - at) {
			want = size - at;
		}
		error = ufs_read(part, at, bounce, want);
		if (error == 0) {
			error = uiomove((caddr_t)bounce, (int)want, uio);
		}
	}
	kfree_data(bounce, ufs_buffer_size);
	return error;
}

/*
 * A write to /dev/rufs_darwin: whole blocks, out of user memory a bufferful at a time and into the
 * partition. Nothing of this driver is held while user memory is touched -- a fault there can come
 * back as a read of the storage -- so the bytes are taken first and written after.
 */
int
ufs_cwrite(dev_t dev, struct uio *uio, __unused int ioflag)
{
	uint32_t part = (uint32_t)minor(dev);
	uint64_t nbs;
	uint8_t *bounce;
	int error = 0;

	if (ufs_own) {
		return ufs_own_cwrite(part, uio);
	}
	if (!ufs_ready || part >= ufs_parts || ufs_write_part < 0 || part != (uint32_t)ufs_write_part) {
		nufs_refused("a write to /dev/rufs_%s: %s", nufs_pname(part), ufs_write_part < 0 ?
		    "nothing takes writes in this run" : "not the partition that takes writes");
		return EROFS;
	}
	if (ufs_var_busy_pid != proc_selfpid()) {
		/* one writer of the store at a time, and it says so first (kern.hakios.var_busy) */
		ufs_write_refused++;
		nufs_refused("a write to /dev/rufs_%s by pid %d: not the store's writer (kern.hakios.var_busy)",
		    nufs_pname(part), proc_selfpid());
		return EPERM;
	}
	nbs = ufs_page->part[part].block_size;
	if (uio_offset(uio) < 0 || (uint64_t)uio_offset(uio) % nbs != 0 || (uint64_t)uio_resid(uio) % nbs != 0) {
		return EINVAL;
	}
	bounce = kalloc_data(ufs_buffer_size, Z_WAITOK);
	if (bounce == NULL) {
		return ENOMEM;
	}
	while (error == 0 && uio_resid(uio) > 0) {
		user_ssize_t want = uio_resid(uio);
		off_t at = uio_offset(uio);

		if (want > (user_ssize_t)ufs_buffer_size) {
			want = (user_ssize_t)ufs_buffer_size;
		}
		error = uiomove((caddr_t)bounce, (int)want, uio);
		if (error == 0) {
			error = ufs_write(BLOCK_OP_WRITE, part, (uint64_t)at, bounce, (uint64_t)want);
			if (error != 0) {
				/* these bytes did not go in: the write is to say so, not to count them */
				uio_setoffset(uio, at);
				uio_setresid(uio, uio_resid(uio) + want);
			}
		}
	}
	kfree_data(bounce, ufs_buffer_size);
	return error;
}

/* ---- bringing it up ---- */

/* the block and character device of every partition (not of the units): how many were made */
uint32_t
ufs_make_nodes(void)
{
	uint32_t made = 0;

	ufs_bmajor = bdevsw_add(-1, &ufs_bdevsw);
	ufs_cmajor = ufs_bmajor < 0 ? -1 : cdevsw_add_with_bdev(-1, &ufs_cdevsw, ufs_bmajor);
	if (ufs_cmajor < 0) {
		printf("ufs: no device numbers to be had\n");
		return 0;
	}
	for (uint32_t i = 0; i < ufs_parts; i++) {
		char name[48];

		ufs_bsize[i] = ufs_page->part[i].block_size;
		if (ufs_page->part[i].flags & BLOCK_PART_UNIT) {
			continue;               /* the units are for this kernel's own driver to be checked against */
		}
		snprintf(name, sizeof(name), "ufs_%s", ufs_page->part[i].name);
		if (devfs_make_node(makedev(ufs_bmajor, i), DEVFS_BLOCK, UID_ROOT, GID_OPERATOR, 0640, "%s", name) == NULL) {
			printf("ufs: no node for %s (the same name twice?)\n", name);
			continue;
		}
		snprintf(name, sizeof(name), "rufs_%s", ufs_page->part[i].name);
		(void)devfs_make_node(makedev(ufs_cmajor, i), DEVFS_CHAR, UID_ROOT, GID_OPERATOR, 0640, "%s", name);
		made++;
	}
	return made;
}

/* rootrw=1 of a partition that takes no writes: the file system would only find out when its first ones were lost */
static bool
ufs_root_not_writable(uint32_t part)
{
	uint32_t rootrw = 0;
	int error;

	if (!PE_parse_boot_argn("rootrw", &rootrw, sizeof(rootrw)) || rootrw == 0 || (error = ufs_rw_open(part)) == 0) {
		return false;
	}
	printf("ufs: rootrw=1, and %s may not be written (%d; kern.hakios.ufs_guard has why): not a root\n",
	    nufs_pname(part), error);
	return true;
}

/*
 * The block device of the partition NAME (a GPT name, as /dev/ufs_NAME has it), for a kernel that roots on it directly:
 * FRANKEL's IOFindBSDRoot with rd=ufsroot0 (sweet_ufs_rootdev, ufs_root=NAME), hakios_ufs_rootdev below. ENODEV before
 * hakios_ufs_init() made the nodes, ENOENT when no such partition. Nothing else changes here: the device is the one every
 * partition has, read only unless ufs_native_allow= names it. A root is mounted without its device being opened, so what
 * an opening for writing would have refused is refused here: EROFS with rootrw=1.
 */
int hakios_ufs_dev_by_name(const char *name, dev_t *dev);
int
hakios_ufs_dev_by_name(const char *name, dev_t *dev)
{
	int error;

	if (hakios_overlay_root(name, dev, &error)) {
		return error;           /* ram:NAME, usb: a root that is only read, its writes in memory (hakios.overlay_dev.c) */
	}
	if (ufs_page == NULL || ufs_bmajor < 0) {
		return ENODEV;
	}
	for (uint32_t i = 0; i < ufs_parts; i++) {
		if ((ufs_page->part[i].flags & BLOCK_PART_UNIT) == 0 &&
		    strcmp((const char *)ufs_page->part[i].name, name) == 0) {
			if (ufs_root_not_writable(i)) {
				return EROFS;
			}
			*dev = makedev(ufs_bmajor, i);
			return 0;
		}
	}
	return ENOENT;
}

/*
 * rd=ufsroot0 of a kernel that has no board file for it (ios-16.5: IOFindBSDRoot): the storage brought up now, and the
 * device of the partition ufs_root=NAME (default userdata).
 */
int hakios_ufs_rootdev(dev_t *dev);
int
hakios_ufs_rootdev(dev_t *dev)
{
	char name[36] = "userdata";
	int error;

	hakios_ufs_init();
	(void)PE_parse_boot_argn("ufs_root", name, sizeof(name));
	error = hakios_ufs_dev_by_name(name, dev);
	printf("ufs: root on the partition %s: %s (%d)\n", name, error == 0 ? "found" : "not taken", error);
	return error;
}
