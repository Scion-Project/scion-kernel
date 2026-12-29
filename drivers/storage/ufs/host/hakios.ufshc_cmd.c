/*
 * hakios.ufshc_cmd.c: the commands: reads and writes through the slots, NOP OUT, QUERY, SCSI commands to a unit, SYNCHRONIZE CACHE, the logical units found, the PRDT layout proven by a read.
 */
#include "hakios.ufshc_internal.h"

static LCK_MTX_DECLARE(hc_ctl_lock, &hc_lck_grp);       /* own mode: slot 0, one control command at a time */

/* ---- a command the device could not take just then, sent again ---- */

/*
 * Only a command answered with a status that says nothing is wrong with it (ufshc_verdict): a unit attention, an aborted
 * command, a device busy, its queue full or not ready yet. Never one that was not answered (hc_wait has the path off
 * then), nor one with a medium or hardware error. A write is the same bytes to the same blocks, so twice is as good as
 * once. How often is the SoC's (.retries); 0: as it was before, every one of these is an error.
 */
#define AGAIN_FIRST_MS  2                       /* the wait before the second try of a busy device; doubled at each */

static uint64_t hc_cache_lost;                  /* a device reset forgot writes answered and not yet flushed: the next flush says so */

/* what to do about the slot's last answer; and what a device reset among them means */
static enum ufshc_verdict
hc_verdict(const struct hc_slot *s, bool write)
{
	enum ufshc_verdict v = ufshc_verdict(s->status, s->key, s->asc, s->ascq);

	if (hc_soc->retries != 0 && ufshc_cache_lost(s->status, s->key, s->asc) && hc_dirty) {
		hc_say("ufs: native: the device was reset with writes not yet flushed: the next flush fails for them\n");
		os_atomic_store(&hc_cache_lost, 1, release);
	}
	if (v == UFSHC_PROTECTED && write) {
		ufshc_guard_stop("the device refuses a write as protected");
	}
	return v;
}

/* the command c of bytes data in the slot (still held, its data still in its buffer) until it goes well, or the last error */
static int
hc_again(struct hc_slot *s, const struct hc_cmd *c, uint32_t bytes, bool write, const char *what, int error)
{
	uint32_t wait = AGAIN_FIRST_MS;

	for (uint32_t i = 0; i < hc_soc->retries && error != 0 && error != ETIMEDOUT && !hc_dead; i++) {
		enum ufshc_verdict v = hc_verdict(s, write);

		if (v == UFSHC_PROTECTED) {
			return EROFS;
		}
		if (v != UFSHC_AGAIN && v != UFSHC_AGAIN_LATER) {
			break;
		}
		if (v == UFSHC_AGAIN_LATER) {
			IOSleep(wait);
			wait *= 2;
		}
		os_atomic_inc(&hc_retried, relaxed);
		if (bytes != 0) {
			FlushPoC_DcacheRegion((vm_offset_t)s->data, bytes);
		}
		error = hc_place(s, c, bytes);          /* (the whitelist and the guard once more) */
		if (error == 0) {
			error = hc_ring(s, true);
		}
		if (error != 0) {
			return error;                   /* (never rung: no answer to look at) */
		}
		error = hc_complete(s, c->upiu[2], what, false);
	}
	if (error == EAGAIN) {
		error = hc_verdict(s, write) == UFSHC_PROTECTED && hc_soc->retries != 0 ? EROFS : EIO;
	}
	return error;
}

enum hc_way { HC_READ, HC_READ_CLEAR, HC_WRITE, HC_WRITE_THROUGH };

static void
hc_make_way(struct hc_cmd *c, uint8_t lun, const struct hc_slot *s, uint64_t lba, uint32_t blocks, enum hc_way way)
{
	hc_make_rw(c, lun, (uint8_t)s->number, lba, blocks, way >= HC_WRITE);
	if (way == HC_WRITE_THROUGH) {
		hc_make_fua(c);
	}
	if (way != HC_READ_CLEAR) {
		ufs_encrypt_apply(hc_pol.encrypt, c->upiu, &c->dw0, &c->unit);
	}
}

/*
 * Bytes [offset, offset + len) of logical unit lun into dst (or, write, from src: whole blocks
 * only; through: on the medium when it is answered): the blocks that cover them, a slot's buffer at a
 * time, with as many slots in flight at once as are free (at least one), the wanted bytes copied out
 * of each as it is done.
 */
static int
hc_rw(uint8_t lun, uint64_t offset, uint8_t *buf, uint64_t len, enum hc_way way)
{
	struct {
		struct hc_slot *slot;
		uint64_t lba;
		uint32_t blocks, skip, take;
		uint8_t *to;
	} q[SLOTS];
	uint32_t head = 0, tail = 0, per = hc_slot_buffer / BLOCK;
	bool write = way >= HC_WRITE;
	int error = 0;

	if (!hc_usable || !hc_in || hc_dead || hc_closed) {
		return ENXIO;
	}
	if (write && (offset % BLOCK || len % BLOCK)) {
		return EINVAL;
	}
	while ((len > 0 && error == 0) || head != tail) {
		/* as many more as there are free slots (and one, waiting for it, if none is in flight) */
		while (len > 0 && error == 0 && tail - head < SLOTS) {
			uint64_t first = offset / BLOCK, skip = offset % BLOCK;
			uint64_t blocks = (skip + len + BLOCK - 1) / BLOCK, take;
			struct hc_slot *s = hc_take(head == tail);
			struct hc_cmd c;
			int e;

			if (s == NULL) {
				if (head == tail) {
					error = ENXIO;                  /* the path went off while waiting */
				}
				break;
			}
			if (blocks > per) {
				blocks = per;
			}
			take = blocks * BLOCK - skip;
			if (take > len) {
				take = len;
			}
			hc_make_way(&c, lun, s, first, (uint32_t)blocks, way);
			{
				uint64_t t0 = mach_absolute_time(), t1;

				if (write) {
					memcpy(s->data, buf, (size_t)take);
				}
				t1 = mach_absolute_time();
				/* nothing of the buffer is left in a cache to be written back over what the controller writes */
				FlushPoC_DcacheRegion((vm_offset_t)s->data, (size_t)blocks * BLOCK);
				os_atomic_add(&hc_copy_ticks, t1 - t0, relaxed);
				os_atomic_add(&hc_flush_ticks, mach_absolute_time() - t1, relaxed);
			}
			e = hc_place(s, &c, (uint32_t)blocks * BLOCK);
			if (e == 0) {
				e = hc_ring(s, true);
			}
			if (e == 0 && hc_hang_after != 0 && hc_requests >= hc_hang_after &&
			    os_atomic_cmpxchg(&hc_hanging, 0, 1, relaxed)) {
				hc_hang(s->number);
			}
			if (e != 0) {
				hc_give(s);
				error = e;
				break;
			}
			q[tail % SLOTS].slot = s;
			q[tail % SLOTS].lba = first;
			q[tail % SLOTS].blocks = (uint32_t)blocks;
			q[tail % SLOTS].skip = (uint32_t)skip;
			q[tail % SLOTS].take = (uint32_t)take;
			q[tail % SLOTS].to = buf;
			tail++;
			offset += take;
			buf += take;
			len -= take;
		}
		/* the oldest one done, copied out, its slot free again */
		if (head != tail) {
			typeof(q[0]) *e = &q[head % SLOTS];
			char what[64];
			int r;

			snprintf(what, sizeof(what), "%s LUN %u, blocks %llu..%llu", write ? "write" : "read", lun, e->lba,
			    e->lba + e->blocks - 1);
			r = hc_complete(e->slot, lun, what, false);
			if (r != 0) {
				struct hc_cmd c;

				hc_make_way(&c, lun, e->slot, e->lba, e->blocks, way);
				r = hc_again(e->slot, &c, e->blocks * BLOCK, write, what, r);
			}
			if (r == 0) {
				uint64_t t0 = mach_absolute_time(), t1;

				FlushPoC_DcacheRegion((vm_offset_t)e->slot->data, (size_t)e->blocks * BLOCK);
				t1 = mach_absolute_time();
				os_atomic_add(&hc_flush_ticks, t1 - t0, relaxed);
				os_atomic_inc(&hc_requests, relaxed);
				os_atomic_add(&hc_bytes, (uint64_t)e->blocks * BLOCK, relaxed);
				hc_speed_add(e->slot, write, (uint64_t)e->blocks * BLOCK);
				if (write) {
					os_atomic_inc(&hc_writes, relaxed);
					os_atomic_add(&hc_write_bytes, (uint64_t)e->blocks * BLOCK, relaxed);
				} else if (error == 0) {
					memcpy(e->to, e->slot->data + e->skip, e->take);
					os_atomic_add(&hc_copy_ticks, mach_absolute_time() - t1, relaxed);
				}
			} else if (error == 0) {
				error = r;
			}
			if (r != ETIMEDOUT) {
				hc_give(e->slot);                       /* (a slot that never came back is not used again) */
			}
			head++;
		}
	}
	return error;
}

int
ufshc_read(uint8_t lun, uint64_t offset, uint8_t *dst, uint64_t len)
{
	return hc_rw(lun, offset, dst, len, HC_READ);
}

/* as the flash holds it, never through a key slot (hakios.ufshc_encrypt.c: the record of a key, and the witness) */
int
hc_read_clear(uint8_t lun, uint64_t offset, uint8_t *dst, uint64_t len)
{
	return hc_rw(lun, offset, dst, len, HC_READ_CLEAR);
}

/* the unit writes go to now -- the guard's, or an open window's; false: none does */
bool
hc_write_unit(uint8_t *lun)
{
	if (hc_mode != HC_OWN) {
		return false;
	}
	if (hc_pol.guard != NULL) {
		return hc_guard_open(lun);
	}
	*lun = hc_pol.window ? hc_pol.w_lun : hc_pol.filevol_lun;
	return hc_pol.window || hc_pol.filevol_window;
}

/*
 * Own mode: whole blocks. Without a guard, into the window's unit (the whitelist refuses anything outside the window).
 * With one, whatever is asked goes to the whitelist, so that what the guard refuses is counted there and nowhere else.
 */
static int
hc_write_blocks(uint8_t lun, uint64_t offset, const uint8_t *src, uint64_t len, enum hc_way way)
{
	uint8_t unit = 0;
	bool open = hc_write_unit(&unit);
	int e;

	if (hc_mode != HC_OWN || (hc_pol.guard == NULL && (!open || lun != unit))) {
		return EROFS;
	}
	/*
	 * Something may need a flush from here on; and again once it is answered, for a flush that began while this
	 * write was on its way does not cover it (ufshc_sync clears this before it sends).
	 */
	if (open) {
		hc_dirty = true;
	}
	e = hc_rw(lun, offset, (uint8_t *)(uintptr_t)src, len, way);
	__asm__ volatile ("dmb ish" ::: "memory");
	if (open) {
		hc_dirty = true;
	}
	return e == EPERM && hc_pol.guard != NULL ? EROFS : e;
}

int
ufshc_write(uint8_t lun, uint64_t offset, const uint8_t *src, uint64_t len)
{
	return hc_write_blocks(lun, offset, src, len, HC_WRITE);
}

int
ufshc_write_through(uint8_t lun, uint64_t offset, const uint8_t *src, uint64_t len)
{
	return hc_write_blocks(lun, offset, src, len, HC_WRITE_THROUGH);
}

/* ---- own mode's control commands, in slot 0 (hc_ctl_lock held) ---- */

static int
hc_run0(const struct hc_cmd *c, uint32_t data_in, const char *what)
{
	struct hc_slot *s = &hc_slots[SLOT_CONTROL];
	int e;

	if (data_in) {
		FlushPoC_DcacheRegion((vm_offset_t)s->data, data_in);
	}
	e = hc_place(s, c, data_in);
	if (e == 0) {
		e = hc_ring(s, c->upiu[0] == UPIU_COMMAND);
	}
	if (e == 0) {
		e = hc_wait(s, what, false);
	}
	if (e == 0 && data_in) {
		FlushPoC_DcacheRegion((vm_offset_t)s->data, data_in);
	}
	return e;
}

/*
 * Nothing in flight and nothing more taken, own mode, until hc_unhold: slot 0's lock, and every slot of reads and writes.
 * One at a time (hakios.ufshc_encrypt.c has a lock). false: the path is off, and nothing is held.
 */
bool
hc_hold(struct hc_slot *held[SLOTS])
{
	lck_mtx_lock(&hc_ctl_lock);
	bzero(held, SLOTS * sizeof(held[0]));
	for (uint32_t i = 0; i < hc_nslots; i++) {
		held[i] = hc_take(true);
		if (held[i] == NULL) {
			hc_unhold(held);
			return false;
		}
	}
	return true;
}

void
hc_unhold(struct hc_slot *held[SLOTS])
{
	for (uint32_t i = 0; i < SLOTS && held[i] != NULL; i++) {
		hc_give(held[i]);
	}
	lck_mtx_unlock(&hc_ctl_lock);
}

int
hc_nop(void)
{
	volatile const uint8_t *r = (volatile const uint8_t *)hc_slots[SLOT_CONTROL].ucd + hc_soc->rsp_offset;
	struct hc_cmd c;
	int e;

	bzero(&c, sizeof(c));
	c.upiu[0] = UPIU_NOP_OUT;
	c.upiu[3] = SLOT_CONTROL;
	c.dw0 = UTRD_CT_UFS | UTRD_DD_NONE;
	lck_mtx_lock(&hc_ctl_lock);
	e = hc_run0(&c, 0, "NOP OUT");
	if (e == 0 && (hc_slots[SLOT_CONTROL].utrd[2] & 0xff) != OCS_SUCCESS) {
		e = EIO;
	} else if (e == 0 && ((r[0] & 0x3f) != UPIU_NOP_IN || r[3] != SLOT_CONTROL || r[6] != 0 || r[10] || r[11])) {
		e = hc_protocol(&hc_slots[SLOT_CONTROL], "NOP OUT", "not a NOP IN that says success");
	}
	lck_mtx_unlock(&hc_ctl_lock);
	return e;
}

/* a query: the 32-bit value it answers (attributes; a flag in the low byte), and a descriptor's bytes */
static bool hc_quiet;                           /* looking for units: a unit that is not there is no news */

int
hc_query(uint8_t function, uint8_t opcode, uint8_t idn, uint8_t index, uint32_t *value, uint8_t *desc, uint32_t *desc_len)
{
	struct hc_slot *s = &hc_slots[SLOT_CONTROL];
	volatile const uint8_t *r = (volatile const uint8_t *)s->ucd + hc_soc->rsp_offset;
	uint16_t want = opcode == QOP_READ_DESC ? (uint16_t)*desc_len : 0;
	struct hc_cmd c;
	char what[48];
	int e;

	snprintf(what, sizeof(what), "query %02x/%02x idn %02x index %u", function, opcode, idn, index);
	hc_make_query(&c, SLOT_CONTROL, function, opcode, idn, index, want);
	lck_mtx_lock(&hc_ctl_lock);
	e = hc_run0(&c, 0, what);
	if (e == 0 && (s->utrd[2] & 0xff) != OCS_SUCCESS) {
		if (!hc_quiet) {
			hc_say("ufs: own: %s: OCS %x\n", what, s->utrd[2] & 0xff);
		}
		e = EIO;
	}
	if (e == 0) {
		uint32_t seg = (uint32_t)r[10] << 8 | r[11];

		if ((r[0] & 0x3f) != UPIU_QUERY_RSP || r[3] != SLOT_CONTROL || r[8] != 0 || seg > hc_soc->rsp_length - 32 ||
		    r[12] != opcode || r[13] != idn || r[14] != index) {
			e = hc_protocol(s, what, "not the answer to this query");
		} else if (r[6] != 0) {
			if (!hc_quiet) {
				hc_say("ufs: own: %s: the device answers %02x\n", what, r[6]);
			}
			e = EIO;
		} else {
			if (value != NULL) {
				*value = be32(r + 20);
			}
			if (desc != NULL) {
				uint32_t n = seg < *desc_len ? seg : *desc_len;

				for (uint32_t i = 0; i < n; i++) {
					desc[i] = r[32 + i];
				}
				*desc_len = n;
			}
		}
	}
	lck_mtx_unlock(&hc_ctl_lock);
	return e;
}

/* a SCSI command of no data or data_in bytes into out, in slot 0 */
int
hc_scsi0(uint8_t lun, const uint8_t *cdb, uint32_t cdb_len, uint32_t data_in, uint8_t *out, const char *what, bool quiet)
{
	struct hc_slot *s = &hc_slots[SLOT_CONTROL];
	struct hc_cmd c;
	int e;

	hc_make_scsi(&c, lun, SLOT_CONTROL, cdb, cdb_len, data_in);
	lck_mtx_lock(&hc_ctl_lock);
	e = hc_run0(&c, data_in, what);
	if (e == 0) {
		e = hc_scsi_result(s, lun, what, quiet);
	}
	if (e == 0 && out != NULL) {
		memcpy(out, s->data, data_in);
	}
	lck_mtx_unlock(&hc_ctl_lock);
	return e;
}

/*
 * SYNCHRONIZE CACHE(10) of the unit writes go to: every write answered before this was called is on the medium when it
 * returns 0. An error is an error of those writes too: the device was reset under them, or its cache did not go out.
 */
int
ufshc_sync(void)
{
	static const uint8_t sync10[10] = { 0x35 };
	struct hc_slot *s = &hc_slots[SLOT_CONTROL];
	struct hc_cmd c;
	uint8_t lun;
	int e;

	if (!hc_write_unit(&lun)) {
		return 0;
	}
	hc_make_scsi(&c, lun, SLOT_CONTROL, sync10, sizeof(sync10), 0);
	lck_mtx_lock(&hc_ctl_lock);
	if (!hc_dirty) {                        /* (looked at under the lock: another flush on its way has cleared it already) */
		lck_mtx_unlock(&hc_ctl_lock);
		return 0;
	}
	hc_dirty = false;                       /* (a write from here on sets it again: this flush may not cover it) */
	__asm__ volatile ("dmb ish" ::: "memory");
	e = hc_run0(&c, 0, "SYNCHRONIZE CACHE");
	if (e == 0) {
		e = hc_scsi_result(s, lun, "SYNCHRONIZE CACHE", false);
		if (e != 0) {
			e = hc_again(s, &c, 0, false, "SYNCHRONIZE CACHE", e);
		}
	}
	if (e != 0) {
		hc_dirty = true;
	} else if (os_atomic_xchg(&hc_cache_lost, 0, acquire) != 0) {
		e = EIO;
	}
	lck_mtx_unlock(&hc_ctl_lock);
	return e;
}

/*
 * What the RPMB unit answered to the command just run in slot 0: 0, EAGAIN (a unit attention or busy: ask again) or EIO.
 * Not hc_scsi_result(): Linux's ufshcd looks at no unit number and no residual in a response, and a difference there is no
 * reason to throw an RPMB answer away, whose signature the secure world checks. They are only told.
 */
static int
hc_rpmb_result(struct hc_slot *s, struct ufshc_rpmb_said *said)
{
	volatile const uint8_t *r = (volatile const uint8_t *)s->ucd + hc_soc->rsp_offset, *sense = r + 34;
	uint32_t seg = (uint32_t)r[10] << 8 | r[11], sense_len;

	for (uint32_t i = 0; i < sizeof(said->response); i++) {
		said->response[i] = r[i];
	}
	said->ocs = s->utrd[2] & 0xff;
	said->key = said->asc = said->ascq = 0;
	if (said->ocs != OCS_SUCCESS || (r[0] & 0x3f) != UPIU_RESPONSE || r[3] != s->number) {
		return EIO;
	}
	if (r[7] == 0) {
		return r[6] == 0 ? 0 : EIO;
	}
	if (r[7] == 0x02 && seg >= 2 + 14 && seg <= hc_soc->rsp_length - 32) {
		sense_len = (uint32_t)r[32] << 8 | r[33];
		if (sense_len >= 14 && sense_len <= seg - 2) {
			said->key = sense[2] & 0xf;
			said->asc = sense[12];
			said->ascq = sense[13];
		}
	}
	/* CHECK CONDITION with a unit attention, BUSY, TASK SET FULL */
	return (r[7] == 0x02 && said->key == 6) || r[7] == 0x08 || r[7] == 0x28 ? EAGAIN : EIO;
}

/*
 * One read of the RPMB unit, for the secure world, which made the message and alone can tell whether the answer is genuine
 * (hakios.exynos_srpmb.h): frame, 512 bytes, to the unit; `bytes` of its answer back. Only a message that reads: see
 * hc_rpmb_refusal(). All under hc_ctl_lock, so that nothing else of this kernel comes between the commands at the unit.
 *
 * The commands are those of Samsung's kernel (scsi_ioctl.c srpmb_scsi_ioctl): REQUEST SENSE, whatever comes of it, then the
 * message, then the answer. It sends no TEST UNIT READY to this unit, so neither does this. A read changes nothing, so all of
 * it is done again after a unit attention.
 */
int
ufshc_rpmb_read(const uint8_t *frame, uint8_t *answer, uint32_t bytes, struct ufshc_rpmb_said *said)
{
	static const uint8_t sense[6] = { 0x03, 0, 0, 0, 18, 0 };
	struct hc_slot *s = &hc_slots[SLOT_CONTROL];
	struct hc_cmd c;
	int e = EAGAIN;

	bzero(said, sizeof(*said));
	if (hc_mode != HC_OWN || !hc_usable || !hc_in || hc_dead || hc_closed) {
		return ENXIO;
	}
	if (bytes == 0 || bytes % RPMB_FRAME != 0 || bytes > RPMB_FRAMES_MAX * RPMB_FRAME || bytes > s->data_size) {
		return EINVAL;
	}
	if (hc_rpmb_refusal(frame) != NULL) {
		return EPERM;
	}
	lck_mtx_lock(&hc_ctl_lock);
	hc_pol.rpmb = true;
	while (e == EAGAIN && said->tries < 5) {
		if (said->tries++ != 0) {
			IOSleep(2);
		}
		said->command = 0x03;
		hc_make_scsi(&c, LUN_RPMB, SLOT_CONTROL, sense, sizeof(sense), 18);
		e = hc_run0(&c, 18, "RPMB: REQUEST SENSE");
		if (e != 0) {
			break;
		}
		(void)hc_rpmb_result(s, said);
		said->command = 0xb5;
		memcpy(s->data, frame, RPMB_FRAME);
		hc_make_rpmb(&c, SLOT_CONTROL, true, RPMB_FRAME);
		e = hc_run0(&c, RPMB_FRAME, "RPMB: a read's message");
		if (e == 0) {
			e = hc_rpmb_result(s, said);
		}
		if (e != 0) {
			continue;
		}
		said->command = 0xa2;
		bzero(s->data, bytes);
		hc_make_rpmb(&c, SLOT_CONTROL, false, bytes);
		e = hc_run0(&c, bytes, "RPMB: the answer");
		if (e == 0) {
			e = hc_rpmb_result(s, said);
		}
	}
	if (e == 0) {
		memcpy(answer, s->data, bytes);
	}
	hc_pol.rpmb = false;
	lck_mtx_unlock(&hc_ctl_lock);
	return e;
}

/*
 * The general logical units: each one's descriptor, then TEST UNIT READY (a unit attention or
 * not-ready answered by trying again) and READ CAPACITY(16), whose answer is what is used.
 */
void
hc_find_units(void)
{
	static const uint8_t rc16[16] = { 0x9e, 0x10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 32, 0, 0 };
	static const uint8_t tur[6] = { 0 };

	for (uint8_t lun = 0; lun < UFSHC_LUNS; lun++) {
		struct ufshc_unit *u = &hc_units[lun];
		uint8_t desc[0x23], cap[32];
		uint32_t len = sizeof(desc);
		bool described;
		char what[32];
		int e = EIO;

		hc_quiet = true;
		described = hc_query(QUERY_READ, QOP_READ_DESC, QDESC_UNIT, lun, NULL, desc, &len) == 0 && len >= 0x13;
		hc_quiet = false;
		bzero(u, sizeof(*u));
		if (described) {
			hc_say("ufs: own: LUN %u: descriptor: enabled %u, boot LU %u, write protect %u, block size 2^%u, %llu "
			    "blocks\n", lun, desc[3], desc[4], desc[5], desc[0x0a], be64(desc + 0x0b));
			if (desc[3] == 0) {
				continue;
			}
			u->boot_lun_id = desc[4];
			u->write_protect = desc[5];
		}
		snprintf(what, sizeof(what), "LUN %u's TEST UNIT READY", lun);
		for (int tries = 0; tries < 20 && e != 0 && !hc_dead; tries++) {
			e = hc_scsi0(lun, tur, sizeof(tur), 0, NULL, what, true);
			/*
			 * A unit attention or a unit not ready yet: again. For a unit its descriptor says is enabled,
			 * an error OCS too -- the Exynos 9810's controller can report a device's error as OCS 7
			 * (the mainline port sets UFSHCD_QUIRK_BROKEN_OCS_FATAL_ERROR for it).
			 */
			if (e == EAGAIN || (e == EIO && described)) {
				IOSleep(10);
			} else if (e != 0) {
				break;
			}
		}
		if (e != 0) {
			hc_say("ufs: own: LUN %u: %s (%d)\n", lun, described ? "enabled, but not ready" : "none", e);
			continue;
		}
		snprintf(what, sizeof(what), "LUN %u's READ CAPACITY(16)", lun);
		if (hc_scsi0(lun, rc16, sizeof(rc16), sizeof(cap), cap, what, false) != 0) {
			continue;
		}
		u->blocks = be64(cap) + 1;
		u->block_size = be32(cap + 8);
		u->present = true;
		hc_say("ufs: own: LUN %u: %llu blocks of %u (%llu MB)%s%s%s\n", lun, u->blocks, u->block_size,
		    u->blocks * u->block_size >> 20, u->boot_lun_id ? ", a boot unit" : "",
		    u->write_protect ? ", write protected" : "", u->block_size != BLOCK ? ": not 4096-byte blocks, NOT USED" : "");
	}
}

/*
 * The layout read (SoCs whose layout is taken from their kernel's source, the S9's): ONE READ(10)
 * of blocks 0 and 1 of LUN 0 through this kernel's own descriptor -- two blocks, so two PRDT
 * entries of 4 KB, the second where the entry size says -- into slot 0's page, filled with a
 * pattern first; then byte for byte against the loader's reads of the same blocks (ufs=3's
 * references). TEST UNIT READY before it (a unit attention is answered by trying again). Only a
 * read that comes back GOOD and the same lets own mode go on; anything else is a refusal and
 * the caller gives the controller back. Nothing else carrying data is sent before it.
 */
const char *
hc_layout_read(void)
{
	static const uint8_t tur[6] = { 0 };
	static const uint8_t read10[10] = { 0x28, 0, 0, 0, 0, 0, 0, 0, 2, 0 };    /* LBA 0, 2 blocks */
	static uint8_t got[2 * BLOCK];
	struct hc_slot *s = &hc_slots[SLOT_CONTROL];
	uint32_t saved = hc_pol.read_luns, first = 0, diff = 0;
	int e = EIO;

	if (hc_layout_ref == NULL || hc_layout_ref_blocks < 2) {
		return "no reference read of the loader's to check this driver's layout against";
	}
	if (s->data_size < sizeof(got)) {
		return "slot 0's page is too small for the layout read";
	}
	hc_pol.read_luns = 1;                   /* LUN 0 only, for this one read */
	for (int tries = 0; tries < 20 && e != 0 && !hc_dead; tries++) {
		e = hc_scsi0(0, tur, sizeof(tur), 0, NULL, "LUN 0's TEST UNIT READY (layout read)", true);
		if (e == EAGAIN || e == EIO) {
			IOSleep(10);
		} else if (e != 0) {
			break;
		}
	}
	if (e != 0) {
		hc_pol.read_luns = saved;
		return "LUN 0 does not answer TEST UNIT READY: no layout read";
	}
	memset(s->data, 0xa5, sizeof(got));     /* (what a read that wrote nothing would leave: never the reference) */
	memset(got, 0x5a, sizeof(got));
	e = hc_scsi0(0, read10, sizeof(read10), sizeof(got), got, "the layout read (READ(10), LUN 0, LBA 0-1)", false);
	hc_pol.read_luns = saved;
	if (e != 0) {
		hc_say("ufs: own: layout read: READ(10) of LUN 0's blocks 0-1 failed (%d; OCS %x, doorbell %08x, IS %08x)\n", e,
		    hc_slots[SLOT_CONTROL].utrd[2] & 0xff, hc_read(UFSHC_UTRLDBR), hc_read(UFSHC_IS));
		return "the layout read (READ(10) of LUN 0, LBA 0-1, this driver's descriptor) failed";
	}
	for (uint32_t i = 0; i < sizeof(got); i++) {
		if (got[i] != hc_layout_ref[i]) {
			if (diff++ == 0) {
				first = i;
			}
		}
	}
	hc_say("ufs: own: layout read: LUN 0's blocks 0-1 through this driver's descriptor (PRDT entries of %u bytes, "
	    "offsets in %s): %s the loader's (%u of %u bytes differ%s%u; here %02x %02x %02x %02x ... %02x %02x at 510)\n",
	    hc_soc->prd_entry, hc_soc->prdt_bytes ? "bytes" : "dwords", diff == 0 ? "THE SAME as" : "NOT THE SAME as", diff,
	    (uint32_t)sizeof(got), diff ? ", the first at " : "", diff ? first : 0, got[0], got[1], got[2], got[3], got[510],
	    got[511]);
	return diff == 0 ? NULL : "the layout read (LUN 0, LBA 0-1) through this driver's descriptor is not the loader's";
}
