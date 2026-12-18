/*
 * hakios.ufshc_cmd.c: the commands: reads and writes through the slots, NOP OUT, QUERY, SCSI commands to a unit, SYNCHRONIZE CACHE, the logical units found, the PRDT layout proven by a read.
 */
#include "hakios.ufshc_internal.h"

static LCK_MTX_DECLARE(hc_ctl_lock, &hc_lck_grp);       /* own mode: slot 0, one control command at a time */

/*
 * Bytes [offset, offset + len) of logical unit lun into dst (or, write, from src: whole blocks
 * only): the blocks that cover them, a slot's buffer at a time, with as many slots in flight at
 * once as are free (at least one), the wanted bytes copied out of each as it is done.
 */
static int
hc_rw(uint8_t lun, uint64_t offset, uint8_t *buf, uint64_t len, bool write)
{
	struct {
		struct hc_slot *slot;
		uint64_t lba;
		uint32_t blocks, skip, take;
		uint8_t *to;
	} q[SLOTS];
	uint32_t head = 0, tail = 0, per = hc_slot_buffer / BLOCK;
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
			hc_make_rw(&c, lun, (uint8_t)s->number, first, (uint32_t)blocks, write);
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
				error = r == EAGAIN ? EIO : r;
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
	return hc_rw(lun, offset, dst, len, false);
}

/* own mode: whole blocks into the window's unit (the whitelist refuses anything outside the window) */
int
ufshc_write(uint8_t lun, uint64_t offset, const uint8_t *src, uint64_t len)
{
	int e;

	if (hc_mode != HC_OWN || (hc_pol.window ? lun != hc_pol.w_lun :
	    (!hc_pol.filevol_window || lun != hc_pol.filevol_lun))) {
		return EROFS;
	}
	hc_dirty = true;
	e = hc_rw(lun, offset, (uint8_t *)(uintptr_t)src, len, true);
	return e;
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

/* SYNCHRONIZE CACHE(10) of the window's unit: what was written is on the medium */
int
ufshc_sync(void)
{
	static const uint8_t sync10[10] = { 0x35 };
	uint8_t lun;
	int e;

	if (hc_mode != HC_OWN || (!hc_pol.window && !hc_pol.filevol_window)) {
		return 0;
	}
	if (!hc_dirty) {
		return 0;
	}
	lun = hc_pol.window ? hc_pol.w_lun : hc_pol.filevol_lun;
	e = hc_scsi0(lun, sync10, sizeof(sync10), 0, NULL, "SYNCHRONIZE CACHE", false);
	if (e == 0) {
		hc_dirty = false;
	}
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
