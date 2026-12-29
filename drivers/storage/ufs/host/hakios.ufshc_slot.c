/*
 * hakios.ufshc_slot.c: the transfer requests: a command placed in a slot, checked again, the doorbell rung, the completion waited for and checked, the slot given back.
 */
#include "hakios.ufshc_internal.h"

/* ---- one command in one slot ---- */

void
hc_put(volatile uint32_t *to, const void *from, uint32_t bytes)
{
	for (uint32_t i = 0; i < bytes / 4; i++) {
		uint32_t w;

		memcpy(&w, (const uint8_t *)from + 4 * i, 4);
		to[i] = w;
	}
}

/*
 * Into the slot: the command UPIU, an empty response, the PRD table for bytes of the slot's
 * buffer, the descriptor (offsets and lengths as the SoC counts them) -- only a command the
 * whitelist passes, and only if what the slot then holds is the same and passes again.
 */
int
hc_place(struct hc_slot *s, const struct hc_cmd *c, uint32_t bytes)
{
	const struct ufshc_soc *soc = hc_soc;
	struct hc_cmd back;
	uint32_t n = 0, entries = (bytes + soc->prd_max - 1) / soc->prd_max;

	if (!ufshc_permitted(c)) {
		return EPERM;
	}
	if (bytes > s->data_size || soc->prdt_offset + entries * soc->prd_entry > hc_ucd_size) {
		hc_say("ufs: native: slot %u: %u bytes do not fit its buffer or its PRD table\n", s->number, bytes);
		return EINVAL;
	}
	if (c->upiu[0] == UPIU_COMMAND && c->upiu[16] == 0xb5) {
		const char *why = bytes == RPMB_FRAME ? hc_rpmb_refusal(s->data) : "a message to RPMB that is not one frame";

		if (why != NULL) {
			hc_refused++;
			hc_say("ufs: native: REFUSED (%s); it goes into no slot\n", why);
			return EPERM;
		}
	}
	hc_put(s->ucd, c->upiu, sizeof(c->upiu));
	for (uint32_t i = sizeof(c->upiu) / 4; i < soc->prdt_offset / 4; i++) {
		s->ucd[i] = 0;
	}
	for (uint32_t at = 0; at < bytes; at += soc->prd_max, n++) {
		volatile uint32_t *prd = s->ucd + (soc->prdt_offset + soc->prd_entry * n) / 4;
		uint64_t pa = s->data_pa + at;
		uint32_t len = bytes - at < soc->prd_max ? bytes - at : soc->prd_max;

		prd[0] = (uint32_t)pa;
		prd[1] = (uint32_t)(pa >> 32);
		prd[2] = 0;
		prd[3] = len - 1;                       /* (Exynos: bits 26-31, key length and encryption, 0: none) */
		for (uint32_t w = 4; w < soc->prd_entry / 4; w++) {
			prd[w] = 0;                     /* (Exynos: the encryption's IVs and keys, unused) */
		}
	}
	s->utrd[0] = c->dw0;
	s->utrd[1] = (uint32_t)c->unit;         /* (0 unless it goes through a key slot) */
	s->utrd[2] = OCS_INVALID;
	s->utrd[3] = (uint32_t)(c->unit >> 32);
	s->utrd[4] = (uint32_t)s->ucd_pa;
	s->utrd[5] = (uint32_t)(s->ucd_pa >> 32);
	if (soc->prdt_bytes) {
		s->utrd[6] = (soc->rsp_offset << 16) | soc->rsp_length;
		s->utrd[7] = (soc->prdt_offset << 16) | (n * soc->prd_entry);
	} else {
		s->utrd[6] = ((soc->rsp_offset / 4) << 16) | (soc->rsp_length / 4);     /* response: offset, length in dwords */
		s->utrd[7] = ((soc->prdt_offset / 4) << 16) | n;                         /* PRD table: offset in dwords, entries */
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	for (int i = 0; i < 8; i++) {
		uint32_t w = s->ucd[i];

		memcpy(back.upiu + 4 * i, &w, 4);
	}
	back.dw0 = s->utrd[0];
	back.unit = (uint64_t)s->utrd[3] << 32 | s->utrd[1];
	if (memcmp(back.upiu, c->upiu, sizeof(back.upiu)) != 0 || back.dw0 != c->dw0 || back.unit != c->unit ||
	    !ufshc_permitted(&back)) {
		hc_say("ufs: native: slot %u does not hold what was put in it: not rung\n", s->number);
		hc_refused++;
		return EPERM;
	}
	hc_dma_sync(s->utrd, 32);
	hc_dma_sync(s->ucd, soc->prdt_offset + n * soc->prd_entry);
	return 0;
}

/*
 * Own mode's completion notification (UTRLCNR, 0x64): UFSHCI 3.0's, and the Exynos 9810's 2.1
 * controller has it too. A slot's bit is set when its request is done; a one written clears it.
 * The slot's bit is cleared before its doorbell is rung (UEFI leaves bits set: 00000014), so a set
 * bit after it is this request's: one of hc_done_sign's three signs. A UTRLCNR bit that does not
 * clear when written turns that sign off (a stale bit must never be taken for a completion).
 */
bool hc_cnr_broken;                      /* a written one did not clear a UTRLCNR bit */

bool
hc_cnr_on(void)
{
	return hc_mode == HC_OWN && !hc_cnr_broken && (hc_ver >= 0x300 || hc_soc->cnr);
}

/*
 * The doorbell: only while this kernel's list is the one in, running, and (shared mode) the
 * loader not taking it back, or (own mode) no fatal status. Before it, the SoC's nexus hook.
 */
int
hc_ring(struct hc_slot *s, bool scsi)
{
	uint32_t bit = 1u << s->number;
	boolean_t istate;
	bool ok;

	lck_mtx_lock(&hc_lock);
	istate = ml_set_interrupts_enabled(FALSE);
	ok = hc_in && !hc_closed && !hc_dead &&
	    hc_read(UFSHC_UTRLBA) == hc_list_lo && hc_read(UFSHC_UTRLBAU) == hc_list_hi &&
	    (hc_read(UFSHC_UTRLRSR) & 1) != 0 && (hc_read(UFSHC_UTRLDBR) & bit) == 0;
	if (hc_mode == HC_SHARED) {
		ok = ok && *hc_loader.take_back == 0;
	} else if (ok && (hc_read(UFSHC_IS) & IS_FATAL)) {
		ok = false;
	}
	if (ok) {
		if (hc_mode == HC_OWN) {
			hc_write(UFSHC_IS, IS_UTRCS);   /* completions acknowledged; error bits stay as evidence (ShengUfs) */
		}
		if (hc_cnr_on()) {
			s->cnr_rung[0] = hc_read(UFSHC_UTRLCNR);
			hc_write(UFSHC_UTRLCNR, bit);   /* no stale notification: a set bit after the doorbell is this request's */
			s->cnr_rung[1] = hc_read(UFSHC_UTRLCNR);
			if (s->cnr_rung[1] & bit) {
				hc_cnr_broken = true;
				hc_say("ufs: native: slot %u: its UTRLCNR bit did not clear when written (UTRLCNR %08x): "
				    "completions from the doorbell alone from now on\n", s->number, hc_read(UFSHC_UTRLCNR));
			}
		}
		if (hc_soc->nexus != NULL) {
			hc_soc->nexus(s->number, scsi);
		}
		s->rung = mach_absolute_time();
		hc_write(UFSHC_UTRLDBR, bit);
	}
	ml_set_interrupts_enabled(istate);
	lck_mtx_unlock(&hc_lock);
	return ok ? 0 : ENXIO;
}

/*
 * ufs_native_hang=N (a test of the loader's side): once N reads are done, the thread that has just
 * rung a doorbell stops the kernel -- every processor spinning with interrupts off, this one
 * included -- with reads in flight and this kernel's list in. The heartbeat stops, and the
 * loader (or the watchdog) must take it from there.
 */
uint32_t hc_hang_after;
volatile uint32_t hc_hanging;

static void
hc_spin_forever(__unused void *parm)
{
	(void)ml_set_interrupts_enabled(FALSE);
	for (;;) {
		__builtin_arm_yield();
	}
}

void
hc_hang(uint32_t slot)
{
	static int parm;

	/* (into the loader's log directly as well: a hung kernel's own log never comes back to it) */
	hc_say_late("ufs: native: ufs_native_hang=%u: the kernel stops HERE, every processor spinning with interrupts "
	    "off; slot %u just rung, doorbell %08x, %u reads in flight, this kernel's list in\n", hc_hang_after, slot,
	    hc_read(UFSHC_UTRLDBR), hc_in_flight);
	cpu_broadcast_xcall(NULL, TRUE, hc_spin_forever, &parm);
}

/* Nothing more is sent from here on; whoever waits for a slot is told. */
void
hc_off(void)
{
	hc_dead = true;
	lck_mtx_lock(&hc_lock);
	wakeup(&hc_free);
	/* those who sleep on a slot's answer look at hc_dead now, not after their own 1 s tick */
	for (uint32_t i = 0; i < SLOTS; i++) {
		wakeup(&hc_slots[i]);
	}
	lck_mtx_unlock(&hc_lock);
}

/*
 * Waiting for the controller. Its interrupt stays off (UEFI's setting; own mode masks it), so a
 * waiter looks for itself. A request is done as soon as any of three signs is there:
 *   - its doorbell bit clear;
 *   - (own mode) its UTRLCNR bit set (hc_cnr_on: cleared before the doorbell, so a set bit is this request's);
 *   - (own mode) its descriptor written back (OCS not f) with a response UPIU of its task tag in its command
 *     descriptor (both made invalid by hc_place before the doorbell).
 */
static void hc_stuck(struct hc_slot *s);
uint32_t hc_spin_us = 2000;              /* boot-arg ufs_native_spin */
/*
 * The S9's slot buffers: every byte of a read is copied out of one, since the controller reaches only below 4 GB and XNU's
 * RAM is above it. Write-combined memory is not cached, so that copy reads it a load at a time; cached, it streams, and
 * hc_rw's FlushPoC_DcacheRegion before the doorbell and after the completion are what keep it right (the list and the
 * descriptors stay write-combined). Boot-arg ufs_native_cached=0: all of it write-combined, as it was.
 */
bool hc_carve_cached;
uint64_t hc_copy_ticks, hc_flush_ticks;  /* hc_rw: time copying out of or into the slots' buffers, and flushing them */
uint64_t hc_sleeps, hc_cleared, hc_finish_failed;
static const char *const hc_by_name[HC_BY_N] = { "its doorbell bit clear", "its UTRLCNR bit", "its descriptor and response" };
uint64_t hc_done_by[HC_BY_N];
static uint32_t hc_decisions_said;
#define HC_DECISIONS_SAID   8                   /* the first few completions said in detail */

/* Which sign says the slot's request is done (HC_BY_* + 1), or 0: not yet. Reads only. */
static int
hc_done_sign(struct hc_slot *s)
{
	uint32_t bit = 1u << s->number;
	volatile const uint8_t *r;
	uint8_t type;

	if ((hc_read(UFSHC_UTRLDBR) & bit) == 0) {
		return HC_BY_DB + 1;
	}
	if (hc_mode != HC_OWN) {
		return 0;
	}
	if (hc_cnr_on() && (hc_read(UFSHC_UTRLCNR) & bit)) {
		return HC_BY_CNR + 1;
	}
	hc_dma_sync(s->utrd, 32);
	if ((s->utrd[2] & 0xff) == OCS_INVALID) {
		return 0;
	}
	r = (volatile const uint8_t *)s->ucd + hc_soc->rsp_offset;
	hc_dma_sync(r, 32);
	type = r[0] & 0x3f;
	if (r[3] == s->number && (type == UPIU_RESPONSE || type == UPIU_NOP_IN || type == UPIU_QUERY_RSP)) {
		return HC_BY_OCS + 1;
	}
	return 0;
}

/* The descriptor written back and the response there (as hc_done_sign's third sign) */
static bool
hc_written_back(struct hc_slot *s)
{
	volatile const uint8_t *r = (volatile const uint8_t *)s->ucd + hc_soc->rsp_offset;
	uint8_t type;

	hc_dma_sync(s->utrd, 32);
	hc_dma_sync(r, 32);
	type = r[0] & 0x3f;
	return (s->utrd[2] & 0xff) != OCS_INVALID && r[3] == s->number &&
	       (type == UPIU_RESPONSE || type == UPIU_NOP_IN || type == UPIU_QUERY_RSP);
}

/*
 * The slot's request is done (by: the sign seen). Own mode's clean-up: IS acknowledged, the UTRLCNR bit
 * written, and a doorbell bit still set cleared with UTRLCLR -- only once the descriptor is written back and
 * the response there (a UTRLCNR bit ahead of them is waited for up to 2 ms), and only while this kernel's list
 * is in. true: the doorbell bit is clear. hc_lock held.
 */
static bool
hc_finish(struct hc_slot *s, int by)
{
	uint32_t bit = 1u << s->number, db0, cnr0, is0, cnr1 = 0, db1;
	uint64_t t;
	bool cleared = false;

	db0 = hc_read(UFSHC_UTRLDBR);
	cnr0 = hc_read(UFSHC_UTRLCNR);
	is0 = hc_read(UFSHC_IS);
	if (hc_mode == HC_OWN) {
		hc_write(UFSHC_IS, IS_UTRCS);
		if (hc_ver >= 0x300 || hc_soc->cnr) {
			hc_write(UFSHC_UTRLCNR, bit);
			cnr1 = hc_read(UFSHC_UTRLCNR);
		}
		if (hc_read(UFSHC_UTRLDBR) & bit) {
			for (t = mach_absolute_time(); !hc_written_back(s) && hc_us_since(t) < 2000;) {
				__builtin_arm_yield();
			}
			if (!hc_written_back(s) || hc_read(UFSHC_UTRLBA) != hc_list_lo || hc_read(UFSHC_UTRLBAU) != hc_list_hi) {
				hc_finish_failed++;
				if (hc_finish_failed <= 4) {
					hc_say("ufs: native: slot %u: done by %s, but its descriptor is not written back (OCS %x) or the "
					    "list is not this kernel's: its doorbell bit left set, waited for again\n", s->number,
					    hc_by_name[by], s->utrd[2] & 0xff);
				}
				return false;
			}
			if ((hc_read(UFSHC_UTRLDBR) & bit) != 0) {
				hc_write(UFSHC_UTRLCLR, hc_soc->clear_with_ones ? bit : ~bit);
				cleared = true;
				for (t = mach_absolute_time(); (hc_read(UFSHC_UTRLDBR) & bit) && hc_us_since(t) < 1000;) {
					__builtin_arm_yield();
				}
			}
		}
	}
	db1 = hc_read(UFSHC_UTRLDBR);
	if (hc_decisions_said < HC_DECISIONS_SAID) {
		volatile const uint8_t *r = (volatile const uint8_t *)s->ucd + hc_soc->rsp_offset;

		hc_decisions_said++;
		hc_say("ufs: native: slot %u: done by %s, %llu us after its doorbell (UTRLCNR at the doorbell %08x, then %08x; "
		    "now doorbell %08x, UTRLCNR %08x, IS %08x, OCS %x, response %02x tag %u status %02x); IS acknowledged, "
		    "UTRLCNR written (then %08x), %s: doorbell %08x%s\n", s->number, hc_by_name[by], hc_us_since(s->rung),
		    s->cnr_rung[0], s->cnr_rung[1], db0, cnr0, is0, s->utrd[2] & 0xff, r[0], r[3], r[7], cnr1,
		    cleared ? "its bit cleared with UTRLCLR" : "UTRLCLR not needed", db1, (db1 & bit) ? ": STILL SET" : "");
	}
	if (db1 & bit) {
		hc_finish_failed++;
		if (hc_finish_failed <= 4) {
			hc_say("ufs: native: slot %u: done (OCS %x) but its doorbell bit stays, and UTRLCLR did not clear it\n",
			    s->number, s->utrd[2] & 0xff);
		}
		return false;
	}
	if (cleared) {
		hc_cleared++;
	}
	hc_done_by[by]++;
	return true;
}

/* how long the slot's command may take, ms: a write and a cache flush longer than anything else */
static uint32_t
hc_time_limit(const struct hc_slot *s)
{
	if ((s->ucd[0] & 0x3f) != UPIU_COMMAND) {
		return TIMEOUT_MS;
	}
	switch (s->ucd[4] & 0xff) {             /* the CDB's operation */
	case 0x2a:
	case 0x8a:
		return TIMEOUT_WRITE_MS;
	case 0x35:
		return TIMEOUT_FLUSH_MS;
	default:
		return TIMEOUT_MS;
	}
}

/*
 * Until the controller is done with the slot's command (hc_done_sign, then hc_finish), and (ShengUfs)
 * its descriptor's OCS written back -- a cleared bit alone is not taken for a completion.
 */
int
hc_wait(struct hc_slot *s, const char *what, bool count)
{
	uint64_t started = mach_absolute_time(), us, polls = 1;
	uint32_t bit = 1u << s->number, ocs, limit = hc_time_limit(s);
	bool slept = false;
	int by;

	s->status = UFSHC_NO_STATUS;            /* (until hc_scsi_result has read one) */

	for (;;) {
		while ((by = hc_done_sign(s)) == 0 && hc_us_since(started) < hc_spin_us) {
			polls++;
			__builtin_arm_yield();
		}
		if (by != 0) {
			bool ok;

			if (by == HC_BY_DB + 1 && hc_mode != HC_OWN) {
				break;          /* (shared mode: the doorbell alone, nothing to clean up) */
			}
			lck_mtx_lock(&hc_lock);
			ok = hc_finish(s, by - 1);
			lck_mtx_unlock(&hc_lock);
			if (ok) {
				break;
			}
		}
		/*
		 * The path went off while this one waited (another slot of the same read timed out):
		 * do not wait out a fresh 10 s per slot (31 slots would hold the read for 310 s).
		 * A slot whose doorbell bit is already clear did finish, so it is read as done.
		 */
		if (hc_dead) {
			if ((hc_read(UFSHC_UTRLDBR) & bit) == 0) {
				break;
			}
			hc_say("ufs: native: slot %u (%s) not waited for: this path is already off\n", s->number, what);
			return ETIMEDOUT;
		}
		us = hc_us_since(started);
		if (us > limit * 1000ULL) {
			hc_say("ufs: native: slot %u (%s) not done in %u s (doorbell %08x, IS %08x, HCS %08x): "
			    "this path is off from now on\n", s->number, what, limit / 1000, hc_read(UFSHC_UTRLDBR),
			    hc_read(UFSHC_IS), hc_read(UFSHC_HCS));
			hc_stuck(s);
			hc_off();
			return ETIMEDOUT;
		}
		if (!slept) {
			slept = true;
			os_atomic_inc(&hc_sleeps, relaxed);
		}
		IOSleep(1);
		polls++;
	}
	s->done_at = mach_absolute_time();
	__asm__ volatile ("dsb sy" ::: "memory");
	hc_dma_sync(s->utrd, 32);
	hc_dma_sync(s->ucd, hc_soc->rsp_offset + hc_soc->rsp_length);
	ocs = s->utrd[2] & 0xff;
	for (uint64_t t = mach_absolute_time(); ocs == OCS_INVALID && hc_us_since(t) < 2000;) {
		__builtin_arm_yield();
		hc_dma_sync(s->utrd, 32);
		ocs = s->utrd[2] & 0xff;
	}
	os_atomic_add(&hc_polls, polls, relaxed);
	if (count) {
		os_atomic_add(&hc_wait_us, hc_us_since(started), relaxed);
	}
	if (hc_mode == HC_OWN) {
		uint32_t is = hc_read(UFSHC_IS);

		if (is & IS_FATAL) {
			hc_say("ufs: own: slot %u (%s): fatal status, IS %08x, HCS %08x: this path is off from now on\n",
			    s->number, what, is, hc_read(UFSHC_HCS));
			hc_off();
			return EIO;
		}
	}
	if (ocs == OCS_INVALID) {
		hc_say("ufs: native: slot %u (%s): the doorbell bit cleared, the descriptor not written back (OCS f)\n",
		    s->number, what);
		return EIO;
	}
	return 0;
}

/* A slot whose doorbell bit did not clear: everything that tells what the controller made of it */
static void
hc_stuck(struct hc_slot *s)
{
	volatile const uint8_t *r;

	if (hc_mode != HC_OWN) {
		return;
	}
	hc_dma_sync(s->utrd, 32);
	hc_dma_sync(s->ucd, hc_soc->rsp_offset + hc_soc->rsp_length);
	r = (volatile const uint8_t *)s->ucd + hc_soc->rsp_offset;
	hc_say("ufs: native: slot %u stuck: its descriptor %08x %08x %08x %08x %08x %08x %08x %08x (OCS %x%s); response "
	    "%02x %02x %02x %02x %02x %02x %02x %02x; UTRLCNR %08x, UTRLRSR %08x, task doorbell %08x, in flight %u\n",
	    s->number, s->utrd[0], s->utrd[1], s->utrd[2], s->utrd[3], s->utrd[4], s->utrd[5], s->utrd[6], s->utrd[7],
	    s->utrd[2] & 0xff, (s->utrd[2] & 0xff) == OCS_INVALID ? ": not written back" : ": WRITTEN BACK", r[0], r[1], r[2],
	    r[3], r[4], r[5], r[6], r[7], hc_read(UFSHC_UTRLCNR), hc_read(UFSHC_UTRLRSR), hc_read(UFSHC_UTMRLDBR), hc_in_flight);
	if (hc_vs_base != 0 && hc_soc->nexus == exynos_nexus) {
		hc_say("ufs: native: slot %u stuck: exynos: UTRL_NEXUS_TYPE %08x\n", s->number, vs_read(EXY_UTRL_NEXUS_TYPE));
	}
}

int
hc_protocol(struct hc_slot *s, const char *what, const char *why)
{
	volatile const uint8_t *r = (volatile const uint8_t *)s->ucd + hc_soc->rsp_offset;

	hc_protocol_errors++;
	hc_say("ufs: native: slot %u (%s): the response is not right (%s): %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x "
	    "%02x %02x\n", s->number, what, why, r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7], r[8], r[9], r[10], r[11]);
	return EIO;
}

/*
 * The response of the SCSI command in the slot (ShengUfs's checks): its type, task tag and
 * LUN, no extra header segment, a data segment that fits, the sense data in fixed or
 * descriptor format, no residual with GOOD status. 0; EAGAIN for CHECK CONDITION (the caller
 * may try again: a unit attention, a unit not ready yet); EIO.
 */
int
hc_scsi_result(struct hc_slot *s, uint8_t lun, const char *what, bool quiet)
{
	volatile const uint8_t *r = (volatile const uint8_t *)s->ucd + hc_soc->rsp_offset;
	uint32_t ocs = s->utrd[2] & 0xff, seg = (uint32_t)r[10] << 8 | r[11], residual = be32(r + 12);
	uint32_t key = 0, asc = 0, ascq = 0;
	const char *bad;

	s->status = UFSHC_NO_STATUS;
	if (ocs != OCS_SUCCESS) {
		if (!quiet) {
			hc_say("ufs: native: slot %u (%s): OCS %x\n", s->number, what, ocs);
		}
		return EIO;
	}
	if ((r[0] & 0x3f) != UPIU_RESPONSE) {
		return hc_protocol(s, what, "transaction type");
	}
	if (r[3] != s->number) {
		return hc_protocol(s, what, "task tag");
	}
	if (r[2] != lun) {
		return hc_protocol(s, what, "logical unit");
	}
	if (r[8] != 0) {
		return hc_protocol(s, what, "extra header segment");
	}
	if (seg > hc_soc->rsp_length - 32) {
		/*
		 * QEMU's UFS model (hw/ufs/lu.c ufs_build_scsi_response_upiu, through 10.1 at least) swaps the data
		 * segment length to big-endian twice, so it arrives little-endian: 2 reads as 0x0200, 2 + 18 bytes
		 * of sense as 0x1400. Linux's ufshcd never reads this field (it takes the sense length from the
		 * segment itself), so nothing else notices; QEMU upstream fixed it in ed621cc8. Only on QEMU's
		 * controller (1b36:0013) is a length that only fits swapped taken swapped, and said once: on a phone it
		 * is a protocol error like any other.
		 */
		uint32_t swapped = (seg >> 8 | seg << 8) & 0xffff;
		static bool said_swapped;

		if (!hc_qemu_ufs || swapped > hc_soc->rsp_length - 32) {
			return hc_protocol(s, what, "data segment length");
		}
		if (!said_swapped) {
			said_swapped = true;
			hc_say("ufs: native: the response's data segment length %u only fits byte-swapped (%u): taken so "
			    "(QEMU's model writes it little-endian)\n", seg, swapped);
		}
		seg = swapped;
	}
	if ((bad = ufshc_sense(r, seg, &key, &asc, &ascq)) != NULL) {
		return hc_protocol(s, what, bad);
	}
	s->status = r[7], s->key = key, s->asc = asc, s->ascq = ascq;
	/*
	 * The status decides, as in Linux's ufshcd: a CHECK CONDITION comes with "target failure" in the
	 * response field from some devices (QEMU's), with "target success" from others.
	 */
	if (r[7] == 0x02) {
		if (!quiet) {
			hc_say("ufs: native: slot %u (%s): CHECK CONDITION, sense key %x asc %02x ascq %02x\n", s->number, what,
			    key, asc, ascq);
		}
		return EAGAIN;
	}
	if (r[6] != 0) {
		hc_say("ufs: native: slot %u (%s): response %02x (target failure), status %02x\n", s->number, what, r[6], r[7]);
		return EIO;
	}
	if (r[7] == 0 && ((r[1] & 0x60) || residual != 0)) {
		return hc_protocol(s, what, "GOOD with a residual");
	}
	if (r[7] != 0) {
		hc_say("ufs: native: slot %u (%s): status %02x, sense key %x asc %02x ascq %02x\n", s->number, what, r[7], key,
		    asc, ascq);
		return EIO;
	}
	return 0;
}

/* Until the controller is done with the slot's command; then whether it went well. */
int
hc_complete(struct hc_slot *s, uint8_t lun, const char *what, bool tur)
{
	int e = hc_wait(s, what, !tur);

	if (e == 0) {
		e = hc_scsi_result(s, lun, what, tur);
		if (e == EAGAIN && tur) {
			e = 0;                          /* (the proof: TEST UNIT READY came back, whatever it says) */
		}
	}
	if (e != 0 && !tur) {
		os_atomic_inc(&hc_errors, relaxed);
	}
	return e;
}

struct hc_slot *
hc_take(bool wait)
{
	struct hc_slot *s = NULL;
	uint64_t t0 = mach_absolute_time();

	lck_mtx_lock(&hc_lock);
	hc_lock_ticks += mach_absolute_time() - t0;
	if (hc_free == 0 && wait && !hc_dead && hc_in) {
		uint64_t w0 = mach_absolute_time();

		hc_slot_waits++;
		while (hc_free == 0 && wait && !hc_dead && hc_in) {
			msleep(&hc_free, &hc_lock, PRIBIO, "ufshc", NULL);
		}
		hc_slot_wait_ticks += mach_absolute_time() - w0;
	}
	if (hc_free != 0 && hc_in && !hc_dead) {
		uint32_t i = (uint32_t)__builtin_ctz(hc_free), f;

		hc_free &= ~(1u << i);
		s = &hc_slots[i];
		f = ++hc_in_flight;
		if (f > hc_most_in_flight) {
			hc_most_in_flight = f;
		}
		hc_flight_hist[f <= 1 ? 0 : f <= 2 ? 1 : f <= 4 ? 2 : f <= 8 ? 3 : f <= 16 ? 4 : 5]++;
	}
	lck_mtx_unlock(&hc_lock);
	return s;
}

void
hc_give(struct hc_slot *s)
{
	lck_mtx_lock(&hc_lock);
	hc_free |= 1u << (s - hc_slots);
	hc_in_flight--;
	wakeup(&hc_free);
	lck_mtx_unlock(&hc_lock);
}
