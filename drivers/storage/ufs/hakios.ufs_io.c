/*
 * hakios.ufs_io.c: reading and writing a partition: through the loader's block service (its page and mailbox), or through this kernel's own controller driver where a unit is mapped, falling back to the loader.
 */
#include "hakios.ufs_internal.h"

static uint32_t ufs_loader_gone_said;
static uint64_t ufs_small, ufs_medium, ufs_large; /* requests of <= 4 KB, <= 64 KB, more */
static uint64_t ufs_sequential;                 /* requests that start where the one before ended */
static uint32_t ufs_last_part = ~0u;
static uint64_t ufs_last_end;
static volatile bool ufs_write_busy;            /* a write of ours has this kernel's list out: not a failure */
static bool ufs_write_out, ufs_write_was_native;        /* the list is out for writing, and was in before */

SYSCTL_PROC(_kern_hakios, OID_AUTO, var_busy, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    ufs_sysctl_var_busy, "I", "the claim a writer of /dev/rufs_darwin must hold: 1 takes it, 0 gives it back");

/*
 * Native blocks [lba, lba + count) of partition part, one request of at most the buffer's size:
 * read into dst, or, with src, written from there. Called with ufs_lock held.
 */
int
ufs_request(uint32_t op, uint32_t part, uint64_t lba, uint64_t count, uint8_t *dst, const uint8_t *src)
{
	uint64_t bytes = count * ufs_page->part[part].block_size, started, waited_ms = 0;
	uint32_t seq = ++ufs_seq;
	int64_t status;

	if (ufs_dead) {
		return EIO;
	}
	if (hakios_loader_core_taken()) {
		/* core0=1: the loader's core is the kernel's now (patch 1513), and nobody is there to answer */
		if (ufs_loader_gone_said++ == 0) {
			printf("ufs: a request to the loader (%s), whose core is the kernel's now: refused, not waited on\n",
			    op == BLOCK_OP_READ ? "a read" : "a write");
		}
		ufs_errors++;
		return EIO;
	}
	if (op == BLOCK_OP_READ) {
		if (part == ufs_last_part && lba == ufs_last_end) {
			ufs_sequential++;
		}
		ufs_last_part = part;
		ufs_last_end = lba + count;
	} else if (op != BLOCK_OP_FLUSH) {
		/*
		 * The data into the buffer and out of this core's cache before the request is raised:
		 * core 0 drops its own lines of the buffer and hands it to UEFI's driver.
		 */
		memcpy(ufs_buffer, src, (size_t)bytes);
		FlushPoC_DcacheRegion((vm_offset_t)ufs_buffer, (size_t)bytes);
		ufs_last_part = ~0u;
	}
	ufs_page->ask.part = part;
	ufs_page->ask.lba = lba;
	ufs_page->ask.count = count;
	ufs_page->ask.op = op;
	__asm__ volatile ("dmb sy" ::: "memory");
	ufs_page->ask.request = seq;
	__asm__ volatile ("dmb sy" ::: "memory");

	started = mach_absolute_time();
	while (ufs_page->answer.answered != seq) {
		/* spin briefly for a quick answer, then sleep a millisecond at a time */
		uint64_t us;

		absolutetime_to_nanoseconds(mach_absolute_time() - started, &us);
		us /= 1000;
		if (us < 2000) {
			/* the answer to a small request comes in tens of microseconds: look often */
			__builtin_arm_yield();
			continue;
		}
		IOSleep(1);
		if (++waited_ms > UFS_TIMEOUT_MS) {
			/* no answer: the loader is gone or stuck; nothing more is asked of it */
			printf("ufs: no answer from the loader to request %u in %u s: the storage is off from now on\n",
			    seq, UFS_TIMEOUT_MS / 1000);
			ufs_dead = true;
			ufs_errors++;
			return EIO;
		}
	}
	__asm__ volatile ("dmb sy" ::: "memory");
	{
		uint64_t ns;

		absolutetime_to_nanoseconds(mach_absolute_time() - started, &ns);
		ufs_wait_us += ns / 1000;
	}
	status = ufs_page->answer.status;
	if (status != 0) {
		printf("ufs: %s: blocks %llu..%llu: the loader's %s failed (status %llx)\n",
		    ufs_page->part[part].name, lba, lba + count - 1,
		    op == BLOCK_OP_READ ? "read" : op == BLOCK_OP_FLUSH ? "flush" : "write", (uint64_t)status);
		ufs_errors++;
		return EIO;
	}
	if (op != BLOCK_OP_READ) {
		/* BLOCK_OP_WRITE: the loader has flushed, read the blocks back and found them the same */
		if (op != BLOCK_OP_FLUSH) {
			ufs_writes++;
			ufs_write_bytes += bytes;
		}
		return 0;
	}
	started = mach_absolute_time();
	/*
	 * The buffer is mapped cacheable here (copying out of an uncached mapping went at 870 MB/s,
	 * as slow as the storage itself). Core 0 cleans and invalidates it after every read, and this
	 * side only ever fills it for a write of its own and cleans its lines then; whatever this
	 * core may still hold of an earlier request -- a line brought in by a prefetch, say -- goes
	 * before the copy.
	 */
	FlushPoC_DcacheRegion((vm_offset_t)ufs_buffer, (size_t)bytes);
	memcpy(dst, ufs_buffer, (size_t)bytes);
	{
		uint64_t ns;

		absolutetime_to_nanoseconds(mach_absolute_time() - started, &ns);
		ufs_copy_us += ns / 1000;
	}
	ufs_requests++;
	ufs_bytes += bytes;
	if (bytes <= 4096) {
		ufs_small++;
	} else if (bytes <= 65536) {
		ufs_medium++;
	} else {
		ufs_large++;
	}
	return 0;
}

/* One of this driver's devices (block or character): a request to it costs tens of microseconds */
bool
hakios_ufs_dev(dev_t dev)
{
	return ufs_ready && ((ufs_bmajor >= 0 && major(dev) == ufs_bmajor) ||
	       (ufs_cmajor >= 0 && major(dev) == ufs_cmajor));
}

/*
 * Where the time of reading the storage went, so far: waiting for core 0's answer (of which
 * the loader's own clock says how long ReadBlocks itself took) and copying out of its buffer.
 */
void
hakios_ufs_report(const char *when)
{
	uint64_t loader_ns = 0;

	if (!ufs_ready) {
		return;
	}
	ufshc_report(when);
	if (ufs_own) {
		return;                 /* (no loader, no page: the driver's own report is all there is) */
	}
	absolutetime_to_nanoseconds(ufs_page->answer.ticks, &loader_ns);
	printf("ufs: %s: %llu requests (%llu of 4 KB or less, %llu to 64 KB, %llu more; %llu right after "
	    "the one before), %llu errors, %llu bytes; waiting %llu ms, of it in ReadBlocks %llu ms; "
	    "copying %llu ms\n", when, ufs_requests, ufs_small, ufs_medium, ufs_large, ufs_sequential,
	    ufs_errors, ufs_bytes, ufs_wait_us / 1000, loader_ns / 1000000, ufs_copy_us / 1000);
	if (ufs_write_part >= 0 || ufs_writes != 0 || ufs_write_refused != 0) {
		printf("ufs: %s: %llu writes into darwin, %llu bytes, read back by the loader; %llu did not "
		    "finish, %llu refused here\n", when, ufs_writes, ufs_write_bytes, ufs_write_errors,
		    ufs_write_refused);
	}
}

uint64_t
ufs_part_bytes(uint32_t part)
{
	return ufs_page->part[part].blocks * ufs_page->part[part].block_size;
}

/*
 * Bytes [offset, offset + len) of partition part into dst, whatever their alignment, through the
 * loader: the native blocks that cover them are read a buffer at a time and the wanted bytes
 * copied out.
 */
int
ufs_read_mailbox(uint32_t part, uint64_t offset, uint8_t *dst, uint64_t len)
{
	uint64_t nbs = ufs_page->part[part].block_size, per = ufs_buffer_size / nbs;
	static uint8_t *bounce;
	int error = 0;

	if (ufs_own || ufs_buffer == NULL) {
		return ENXIO;           /* own mode: there is no loader to ask */
	}
	lck_mtx_lock(&ufs_lock);
	/*
	 * Allocated under the lock: two first readers at once would both allocate (one 4 MB leak),
	 * and one could copy out of a buffer the other has just replaced and never filled.
	 */
	if (bounce == NULL) {
		bounce = kalloc_data(ufs_buffer_size, Z_WAITOK);
		if (bounce == NULL) {
			lck_mtx_unlock(&ufs_lock);
			return ENOMEM;
		}
	}
	if (ufshc_list_in()) {
		/* this kernel's own transfer list is in the controller: UEFI's driver must not be asked to ring */
		if (ufs_mailbox_refused++ < 4) {
			printf("ufs: %s: not asked of the loader while this kernel's own transfer list is in\n",
			    ufs_page->part[part].name);
		}
		lck_mtx_unlock(&ufs_lock);
		return EIO;
	}
	while (len > 0 && error == 0) {
		uint64_t first = offset / nbs, skip = offset % nbs;
		uint64_t count = (skip + len + nbs - 1) / nbs, take;

		if (count > per) {
			count = per;
		}
		take = count * nbs - skip;
		if (take > len) {
			take = len;
		}
		if (skip == 0 && take == count * nbs) {
			error = ufs_request(BLOCK_OP_READ, part, first, count, dst, NULL);   /* whole blocks: straight in */
		} else {
			error = ufs_request(BLOCK_OP_READ, part, first, count, bounce, NULL);
			if (error == 0) {
				memcpy(dst, bounce + skip, (size_t)take);
			}
		}
		offset += take;
		dst += take;
		len -= take;
	}
	lck_mtx_unlock(&ufs_lock);
	return error;
}

/* The same, through this kernel's own driver: the partition's unit, from where it begins there */
int
ufs_read_native(uint32_t part, uint64_t offset, uint8_t *dst, uint64_t len)
{
	if (part >= ufs_parts || ufs_lun[part] == 0xff) {
		return ENXIO;
	}
	return ufshc_read(ufs_lun[part], ufs_lun_offset[part] + offset, dst, len);
}

/* The switches of lists, with the loader's mailbox held: nothing is asked of UEFI meanwhile */
int
ufs_native_in(bool prove)
{
	int error;

	lck_mtx_lock(&ufs_lock);
	/* (a loader that did not answer may still be inside UEFI's driver) */
	error = ufs_dead ? EIO : ufshc_switch_in(prove);
	lck_mtx_unlock(&ufs_lock);
	return error;
}

int
ufs_native_out(const char *why)
{
	int error;

	lck_mtx_lock(&ufs_lock);
	error = ufshc_switch_out(why);
	lck_mtx_unlock(&ufs_lock);
	return error;
}

/* ufs=3's summary: a read through the loader, counted */
static int
nufs_loader_read(uint32_t part, uint64_t offset, uint8_t *dst, uint64_t len)
{
	int error = ufs_read_mailbox(part, offset, dst, len);

	if (error == 0) {
		os_atomic_inc(&nufs_sum.reads_loader, relaxed);
		os_atomic_add(&nufs_sum.read_bytes, len, relaxed);
	} else {
		static uint32_t said;

		os_atomic_inc(&nufs_sum.read_errors, relaxed);
		if (said < 8) {
			said++;
			/* (why the loader's path failed: refused here while this kernel's list is in, or UEFI's driver's error) */
			nufs_say("ufs: nufs: %s: a read through the loader at byte %llu, %llu bytes, failed (%d)%s\n",
			    (const char *)ufs_page->part[part].name, offset, len, error, ufshc_list_in() ?
			    " (this kernel's list is still in)" : "");
		}
	}
	return error;
}

/* The way chosen (ufs_native=, kern.hakios.ufs_native); if this kernel's own fails, the loader's */
int
ufs_read(uint32_t part, uint64_t offset, uint8_t *dst, uint64_t len)
{
	/*
	 * No read leaves its partition on the native path either (the loader's path refuses it already):
	 * a short partition would otherwise be read together with the one that follows it. Written
	 * without a sum that can wrap.
	 */
	uint64_t part_size = ufs_part_bytes(part);

	if (offset > part_size || len > part_size - offset) {
		return EINVAL;
	}
	if (ufs_own) {
		return ufs_read_native(part, offset, dst, len);         /* the only way there is */
	}
	if (ufs_nufs_on) {
		/* ufs=3: this kernel's own driver has the controller; the loader is not asked while it does */
		int error = ufs_lun[part] == 0xff ? ENXIO : ufs_read_native(part, offset, dst, len);

		if (error == 0) {
			os_atomic_inc(&nufs_sum.reads_native, relaxed);
			os_atomic_add(&nufs_sum.read_bytes, len, relaxed);
			return 0;
		}
		if (ufs_lun[part] == 0xff) {
			nufs_refused("a read of %s: on a unit this kernel's driver does not read", nufs_pname(part));
			if (ufs_nufs_unmapped++ < 4) {
				nufs_say("ufs: nufs: %s: on a unit this kernel's driver does not read: not read\n",
				    (const char *)ufs_page->part[part].name);
			}
			return ENXIO;
		}
		os_atomic_inc(&nufs_sum.read_errors, relaxed);
		if (ufs_nufs_failed((const char *)ufs_page->part[part].name, offset, error) != 0) {
			return EIO;
		}
		return nufs_loader_read(part, offset, dst, len);
	}
	if (ufs_native_on && ufs_lun[part] != 0xff) {
		int error = ufs_read_native(part, offset, dst, len);

		if (error == 0) {
			return 0;
		}
		if (ufs_write_busy) {
			/* the list is out for a write of ours, not broken: this read goes the other way */
			return nufs_loader_read(part, offset, dst, len);
		}
		if (ufs_native_on) {
			ufs_native_on = false;
			ufs_native_fallbacks++;
			printf("ufs: %s: bytes %llu..%llu: this kernel's own read failed (%d); through the loader from now on\n",
			    ufs_page->part[part].name, offset, offset + len - 1, error);
		}
		ufs_native_out("a read failed");
	}
	return nufs_loader_read(part, offset, dst, len);
}

/*
 * Whole blocks [offset, offset + len) of the one partition that takes writes, from src, through
 * the loader. This kernel's own driver never writes -- its whitelist of commands has no write in
 * it -- so for the length of a write its transfer list goes out and UEFI's driver, which the
 * loader calls, has the controller again; reads meanwhile go through the loader too (ufs_read),
 * which is slower and right. Nothing of Darwin waits on this but the writer itself: the data volume
 * is in memory (ramfs) and only its copy for the next boot is written here.
 */
int
ufs_write(uint32_t op, uint32_t part, uint64_t offset, const uint8_t *src, uint64_t len)
{
	uint64_t nbs, per;
	int error = 0;

	/* the decision is ufs_wf_check()'s (hakios.ufs_wfilter.h, host-tested by tools/ufs-write-filter-test.sh) */
	nbs = (ufs_ready && ufs_write_part >= 0 && part == (uint32_t)ufs_write_part) ? ufs_page->part[part].block_size : 0;
	switch (ufs_wf_check(ufs_ready, ufs_write_part, part, nbs,
	    nbs == 0 ? 0 : ufs_wf_bound(ufs_write_boot_blocks, ufs_write_boot_bs, ufs_page->part[part].blocks, (uint32_t)nbs),
	    ufs_write_first, offset, len)) {
	case UFS_WF_OK:
		break;
	case UFS_WF_NO_PART:
		ufs_write_refused++;
		nufs_refused("a write to %s: %s", nufs_pname(part), ufs_write_part < 0 ? "nothing takes writes in this run" :
		    "not the partition that takes writes");
		return EROFS;
	case UFS_WF_NOT_WHOLE:
		return EINVAL;          /* whole blocks only: nothing is read before a write */
	case UFS_WF_OUTSIDE:
	default:
		/* the Darwin volume, the cryptexes, and anything past the partition's end (as it was at boot): never */
		ufs_write_refused++;
		nufs_refused("a write to %s at byte %llu: outside the blocks it takes writes in", nufs_pname(part), offset);
		return EROFS;
	}
	per = ufs_buffer_size / nbs;
	lck_mtx_lock(&ufs_write_mtx);
	if (ufs_nufs_on) {
		/* ufs=3: through this kernel's own driver, into USERDATA's window only; never the loader's way as well */
		error = ufs_nufs_write(part, offset, src, len);
		lck_mtx_unlock(&ufs_write_mtx);
		return error;
	}
	if (ufs_nufs && !ufs_nufs_on && ufs_dead) {
		lck_mtx_unlock(&ufs_write_mtx);
		return EIO;
	}
	/*
	 * The list goes out once, at the first write, and comes back when the device is closed: a
	 * whole data volume is written a bufferful at a time, and switching the controller's list
	 * for each of those would say so a hundred times over and buy nothing. ufs_native_on is
	 * cleared first, so that a reader about to start goes the other way of its own accord; one
	 * already inside this kernel's driver gets an error and is sent the other way by
	 * ufs_write_busy.
	 */
	if (!ufs_write_out) {
		ufs_write_was_native = ufs_native_on;
		ufs_write_busy = true;
		ufs_write_out = true;
		if (ufs_write_was_native) {
			ufs_native_on = false;
			ufs_native_out("writing the data volume into darwin");
		}
	}
	while (len > 0 && error == 0) {
		uint64_t count = len / nbs;

		if (count > per) {
			count = per;
		}
		lck_mtx_lock(&ufs_lock);
		if (ufshc_list_in()) {
			/* it did not go out after all: UEFI's driver must not be asked to ring */
			error = EIO;
		} else {
			error = ufs_request(op, part, offset / nbs, count, NULL, src);
		}
		lck_mtx_unlock(&ufs_lock);
		offset += count * nbs;
		src += count * nbs;
		len -= count * nbs;
	}
	lck_mtx_unlock(&ufs_write_mtx);
	if (error != 0) {
		ufs_write_errors++;
	}
	return error;
}

/* The writing over: this kernel's own transfer list back in, and reads through it again. */
void
ufs_write_restore(void)
{
	lck_mtx_lock(&ufs_write_mtx);
	if (ufs_write_out) {
		if (ufs_write_was_native && ufs_native_in(false) == 0) {
			ufs_native_on = true;
		}
		ufs_write_busy = false;
		ufs_write_out = false;
	}
	lck_mtx_unlock(&ufs_write_mtx);
}
