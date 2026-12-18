/*
 * hakios.ufs_takeover.c: ufs=3's takeover: the fences proven, the soak, the controller taken from the loader after the checks, writes routed and failures handled.
 */
#include "hakios.ufs_internal.h"

static uint32_t ufs_nufs_verify;                /* ufs_native_verify=1: every write read back and compared */
static uint32_t ufs_nufs_soak;                  /* ufs_native_soak=N: N random reads of SYSTEM both ways before the switch */
static LCK_MTX_DECLARE(ufs_nufs_mtx, &ufs_lck_grp);      /* ufs=3: one giving back at a time */

/* The fences (before any window). false: one could not be set, and then everything stays read only. */
static bool
nufs_fences(int data_unit_lun)
{
	uint32_t named = 0;
	bool all = true;

	/* every logical unit but USERDATA's, the ones this kernel cannot tell (boot units) among them */
	for (uint8_t lun = 0; lun < UFSHC_LUNS; lun++) {
		if ((int)lun != data_unit_lun) {
			ufshc_deny_lun(lun);
		}
	}
	for (uint32_t k = 0; k < ufs_nufs_nunits; k++) {
		const struct nufs_unit *u = &ufs_nufs_units[k];

		if (u->lun == 0xff) {
			continue;
		}
		all &= ufshc_deny(u->lun, 0, 6, "LBA 0-5") == 0;
		if (u->gpt) {
			all &= ufshc_deny(u->lun, 0, u->elba + u->tblocks, "the GPT") == 0;
			all &= ufshc_deny(u->lun, u->alt_elba, u->alt - u->alt_elba + 1, "the backup GPT") == 0;
		}
	}
	for (uint32_t i = 0; i < ufs_parts; i++) {
		volatile struct loader_block_part *e = &ufs_page->part[i];

		if ((e->flags & BLOCK_PART_UNIT) || ufs_lun[i] == 0xff || !ufs_nufs_is_protected((const char *)e->name)) {
			continue;
		}
		all &= ufshc_deny(ufs_lun[i], e->start_lba, e->blocks, (const char *)e->name) == 0;
		named++;
	}
	/* and on USERDATA's unit everything outside USERDATA */
	if (data_unit_lun >= 0 && ufs_write_part >= 0) {
		volatile struct loader_block_part *d = &ufs_page->part[ufs_write_part];
		const struct ufshc_unit *n = ufshc_unit((uint8_t)data_unit_lun);

		all &= ufshc_deny((uint8_t)data_unit_lun, 0, d->start_lba, "before USERDATA") == 0;
		if (n != NULL && d->start_lba + d->blocks < n->blocks) {
			all &= ufshc_deny((uint8_t)data_unit_lun, d->start_lba + d->blocks, n->blocks - d->start_lba - d->blocks,
			    "after USERDATA") == 0;
		}
	}
	nufs_say("ufs: nufs: fences set: every logical unit but %s never written; LBA 0-5 and both GPTs of every unit; %u "
	    "protected partitions by name (EFS, RADIO, BOOT, PARAM ...); %s\n", data_unit_lun >= 0 ? "USERDATA's" : "none",
	    named, all ? "all of them in the whitelist" : "ONE COULD NOT BE SET: everything read only");
	for (uint32_t i = 0; i < ufs_parts; i++) {
		volatile struct loader_block_part *e = &ufs_page->part[i];

		if ((e->flags & BLOCK_PART_UNIT) == 0 && ufs_lun[i] != 0xff && ufs_nufs_is_protected((const char *)e->name)) {
			nufs_say("ufs: nufs: protected: %-12s LUN %u blocks %llu..%llu\n", (const char *)e->name, ufs_lun[i],
			    e->start_lba, e->start_lba + e->blocks - 1);
		}
	}
	if (!all) {
		ufshc_force_ro();
	}
	return all;
}

/*
 * The fences proved: writes the whitelist must refuse, made and judged, never sent -- LBA 0, the GPTs, every
 * protected partition's first and last block, another unit, past USERDATA -- and USERDATA's first block, which
 * passes only with the window open. false: one was not refused, or USERDATA's did not do what it should.
 */
static bool
nufs_prove_fences(int data_unit_lun, bool window)
{
	uint32_t tried = 0;
	bool right = true;

	for (uint32_t k = 0; k < ufs_nufs_nunits; k++) {
		const struct nufs_unit *u = &ufs_nufs_units[k];
		const uint64_t lbas[4] = { 0, 1, u->elba, u->alt };

		for (uint32_t j = 0; u->lun != 0xff && j < (u->gpt ? 4u : 1u); j++) {
			const char *why = ufshc_write_refusal(u->lun, lbas[j], 1);

			tried++;
			if (why == NULL) {
				nufs_say("ufs: nufs: fence test: a write of LUN %u block %llu WOULD PASS\n", u->lun, lbas[j]);
				right = false;
			}
		}
	}
	for (uint32_t i = 0; i < ufs_parts; i++) {
		volatile struct loader_block_part *e = &ufs_page->part[i];
		const char *why0, *why1;

		if ((e->flags & BLOCK_PART_UNIT) || ufs_lun[i] == 0xff || (int)i == ufs_write_part) {
			continue;
		}
		why0 = ufshc_write_refusal(ufs_lun[i], e->start_lba, 1);
		why1 = ufshc_write_refusal(ufs_lun[i], e->start_lba + e->blocks - 1, 1);
		tried += 2;
		if (why0 == NULL || why1 == NULL) {
			nufs_say("ufs: nufs: fence test: a write into %s WOULD PASS\n", (const char *)e->name);
			right = false;
		} else if (ufs_nufs_is_protected((const char *)e->name)) {
			nufs_say("ufs: nufs: fence test: %s refused (%s)\n", (const char *)e->name, why0);
		}
	}
	for (uint8_t lun = 0; lun < UFSHC_LUNS; lun++) {
		if ((int)lun != data_unit_lun && ufshc_unit(lun) != NULL) {
			tried++;
			if (ufshc_write_refusal(lun, 100, 1) == NULL) {
				nufs_say("ufs: nufs: fence test: a write of LUN %u WOULD PASS\n", lun);
				right = false;
			}
		}
	}
	if (ufs_write_part >= 0 && data_unit_lun >= 0) {
		volatile struct loader_block_part *d = &ufs_page->part[ufs_write_part];
		const char *first = ufshc_write_refusal((uint8_t)data_unit_lun, d->start_lba, 1);
		const char *past = ufshc_write_refusal((uint8_t)data_unit_lun, d->start_lba + d->blocks - 1, 2);
		const char *before = d->start_lba == 0 ? "(it begins at block 0)" :
		    ufshc_write_refusal((uint8_t)data_unit_lun, d->start_lba - 1, 2);

		tried += 3;
		nufs_say("ufs: nufs: fence test: USERDATA's first block %s (%s); its last and the next refused (%s); the block "
		    "before it and its first refused (%s)\n", first == NULL ? "would pass" : "refused", first == NULL ? "the window" :
		    first, past == NULL ? "WOULD PASS" : past, before == NULL ? "WOULD PASS" : before);
		right &= past != NULL && before != NULL && ((first == NULL) == window);
	}
	nufs_say("ufs: nufs: fence test: %u writes made and judged, none sent: %s\n", tried, right ? "every one as it should be" :
	    "NOT AS IT SHOULD BE");
	nufs_sum.fences_tried = tried;
	nufs_sum.fences = right ? 1 : -1;
	return right;
}

/* The controller back to UEFI, and the run on through the loader if that worked; said either way */
static void
nufs_abort(const char *why)
{
	bool back;

	nufs_say("ufs: nufs: ABORTED: %s\n", why);
	nufs_why(why);
	ufs_nufs_on = false;
	ufs_native_on = false;
	memset(ufs_lun, 0xff, sizeof(ufs_lun));
	back = ufshc_release("ufs=3 aborted");
	if (back) {
		nufs_say("ufs: nufs: UEFI's list is back as it was: the storage goes through the loader for this run (ufs=2)\n");
	} else {
		ufs_dead = true;
		nufs_say("ufs: nufs: THE CONTROLLER COULD NOT BE GIVEN BACK: no storage in this run (the loader refuses while "
		    "the page says this kernel's list is in, and it is not asked)\n");
	}
}

/*
 * ufs_native_soak=N (at most NUFS_SOAK_MAX): N reads of SYSTEM at random blocks, 1 to 16 blocks each (so 1 to 16
 * PRDT entries), first through the loader with the references (each one's FNV-1a kept), then through this kernel's own
 * driver after the self-test, each compared with the loader's. Any read failing or different is a refusal: the
 * controller given back, the run through the loader. Read only: nothing is written.
 */
#define NUFS_SOAK_MAX       2048u
#define NUFS_SOAK_BLOCKS    16u

struct nufs_soak {
	uint64_t block;
	uint32_t count;
	uint64_t fnv;
};

static struct nufs_soak *nufs_soaks;
static uint32_t nufs_soak_part = BLOCK_MAX_PARTS;

static uint64_t
nufs_soak_rand(uint64_t *x)
{
	*x ^= *x << 13;
	*x ^= *x >> 7;
	*x ^= *x << 17;
	return *x;
}

static void
nufs_soak_free(void)
{
	if (nufs_soaks != NULL) {
		kfree_data(nufs_soaks, (vm_size_t)ufs_nufs_soak * sizeof(struct nufs_soak));
		nufs_soaks = NULL;
	}
}

/* the loader's reads, the references. NULL, or why ufs=3 is not taken */
static const char *
nufs_soak_references(void)
{
	uint32_t part = ufs_entry("SYSTEM");
	uint64_t seed = mach_absolute_time() | 1, x, blocks;
	uint8_t *buf;

	if (ufs_nufs_soak > NUFS_SOAK_MAX) {
		ufs_nufs_soak = NUFS_SOAK_MAX;
	}
	if (part >= ufs_parts || nufs_unit_of(part) < 0 || ufs_page->part[part].block_size != 4096 ||
	    (blocks = ufs_page->part[part].blocks) < NUFS_SOAK_BLOCKS) {
		return "ufs_native_soak: no SYSTEM partition of 4 KB blocks on a unit of the loader's";
	}
	nufs_soaks = kalloc_data((vm_size_t)ufs_nufs_soak * sizeof(struct nufs_soak), Z_WAITOK);
	buf = kalloc_data(NUFS_SOAK_BLOCKS * 4096, Z_WAITOK);
	if (nufs_soaks == NULL || buf == NULL) {
		if (buf != NULL) {
			kfree_data(buf, NUFS_SOAK_BLOCKS * 4096);
		}
		nufs_soak_free();
		return "ufs_native_soak: no memory";
	}
	nufs_soak_part = part;
	x = seed;
	for (uint32_t i = 0; i < ufs_nufs_soak; i++) {
		struct nufs_soak *k = &nufs_soaks[i];

		k->count = 1 + (uint32_t)(nufs_soak_rand(&x) % NUFS_SOAK_BLOCKS);
		k->block = nufs_soak_rand(&x) % (blocks - k->count + 1);
		if (ufs_read_mailbox(part, k->block * 4096, buf, (uint64_t)k->count * 4096) != 0) {
			nufs_say("ufs: nufs: soak: SYSTEM blocks %llu..%llu could not be read through the loader\n", k->block,
			    k->block + k->count - 1);
			kfree_data(buf, NUFS_SOAK_BLOCKS * 4096);
			nufs_soak_free();
			return "ufs_native_soak: a read through the loader failed";
		}
		k->fnv = nufs_fnv(buf, (uint64_t)k->count * 4096);
	}
	kfree_data(buf, NUFS_SOAK_BLOCKS * 4096);
	nufs_say("ufs: nufs: soak: %u random reads of SYSTEM (%llu blocks; 1 to %u blocks each, seed %llx) through the loader, "
	    "kept to compare\n", ufs_nufs_soak, blocks, NUFS_SOAK_BLOCKS, seed);
	return NULL;
}

/* after the self-test: the same reads through this kernel's own driver. NULL, or why not */
static const char *
nufs_soak_run(void)
{
	static char why[160];
	uint64_t t0 = mach_absolute_time(), ns, bytes = 0;
	uint8_t *buf = kalloc_data(NUFS_SOAK_BLOCKS * 4096, Z_WAITOK);

	if (buf == NULL) {
		return "ufs_native_soak: no memory";
	}
	why[0] = 0;
	for (uint32_t i = 0; i < ufs_nufs_soak && why[0] == 0; i++) {
		struct nufs_soak *k = &nufs_soaks[i];
		uint64_t len = (uint64_t)k->count * 4096;
		int e;

		memset(buf, 0xa5, (size_t)len);
		e = ufs_read_native(nufs_soak_part, k->block * 4096, buf, len);
		if (e != 0) {
			snprintf(why, sizeof(why), "soak: read %u of %u (SYSTEM blocks %llu..%llu) failed here (%d)", i + 1,
			    ufs_nufs_soak, k->block, k->block + k->count - 1, e);
		} else if (nufs_fnv(buf, len) != k->fnv) {
			snprintf(why, sizeof(why), "soak: read %u of %u (SYSTEM blocks %llu..%llu) NOT the loader's (fnv %llx / %llx)",
			    i + 1, ufs_nufs_soak, k->block, k->block + k->count - 1, nufs_fnv(buf, len), k->fnv);
		}
		bytes += len;
	}
	kfree_data(buf, NUFS_SOAK_BLOCKS * 4096);
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
	if (why[0] != 0) {
		nufs_say("ufs: nufs: %s\n", why);
		return why;
	}
	nufs_say("ufs: nufs: soak passed: %u random reads of SYSTEM (%llu KB) through this driver, every one the loader's, "
	    "%llu ms\n", ufs_nufs_soak, bytes >> 10, ns / 1000000);
	return NULL;
}

/* ufs=3: all of it, from hakios_ufs_init, before the devices answer anything (ufs_ready false) */
void
ufs_nufs_start(void)
{
	char soc[32] = "exynos9810";
	uint32_t ro = 0, step = 5;
	const char *why;
	int data_lun = -1;
	bool window = false;

	ufshc_log_direct(true);
	(void)PE_parse_boot_arg_str("ufs_native_soc", soc, sizeof(soc));
	PE_parse_boot_argn("ufs_native_ro", &ro, sizeof(ro));
	PE_parse_boot_argn("ufs_native_verify", &ufs_nufs_verify, sizeof(ufs_nufs_verify));
	PE_parse_boot_argn("ufs_native_soak", &ufs_nufs_soak, sizeof(ufs_nufs_soak));
	ufs_nufs_ro = ro != 0;
	if (ufs_nufs_ro && ufs_write_part >= 0) {
		/* read only is read only: the loader's write path is not used either */
		ufs_write_part = -1;
		nufs_say("ufs: nufs: ufs_native_ro=1: nothing takes writes this run, through either way\n");
	}
	nufs_say("ufs: nufs: ufs=3: this kernel's own UFS driver (%s) takes the controller after a self-test against the "
	    "loader's reads; %s; the loader's block service is the reference and the fallback\n", soc, ufs_nufs_ro ?
	    "READ ONLY (ufs_native_ro=1)" : ufs_write_part >= 0 ? "USERDATA writable (ufs_write=1)" : "read only (no ufs_write=1)");

	nufs_say("ufs: nufs: step 1: references through the loader\n");
	nufs_sum.step = 1;
	why = nufs_references();
	if (why == NULL && ufs_nufs_soak != 0) {
		why = nufs_soak_references();
	}
	if (why != NULL) {
		nufs_say("ufs: nufs: not taken: %s; through the loader (ufs=2), nothing changed\n", why);
		nufs_why(why);
		goto out;
	}
	nufs_say("ufs: nufs: step 2: the controller taken as UEFI left it (own mode, step %u)\n", step);
	nufs_sum.step = 2;
	if (ufs_nufs_ro || ufs_write_part < 0) {
		ufshc_force_ro();       /* (the whitelist's own fence, from before this kernel's list is in) */
	}
	lck_mtx_lock(&ufs_lock);        /* no request of the loader's in flight, nor any started meanwhile */
	/*
	 * The loader's blocks 0.. of its first unit (LUN 0 on the S9): the reference own mode's layout read
	 * (READ(10) of LUN 0's blocks 0-1 through its own descriptor) must match byte for byte.
	 */
	if (!ufshc_take(soc, step, &ufs_page->kernel_native.list_in, ufs_nufs_nunits > 0 ? ufs_nufs_units[0].ref : NULL,
	    ufs_nufs_nunits > 0 ? ufs_nufs_units[0].head : 0)) {
		const char *taken = ufshc_take_why();
		char reason[sizeof(nufs_sum.why)];

		lck_mtx_unlock(&ufs_lock);
		if (ufshc_release("not taken")) {
			snprintf(reason, sizeof(reason), "the controller could not be taken (step 2: %s)", taken != NULL ? taken :
			    "the lines before say why");
			nufs_say("ufs: nufs: not taken (%s); UEFI's list is in: through the loader (ufs=2)\n", taken != NULL ?
			    taken : "above");
			nufs_why(reason);
		} else {
			ufs_dead = true;
			snprintf(reason, sizeof(reason), "the controller could not be taken (%s), and UEFI's list is NOT back",
			    taken != NULL ? taken : "above");
			nufs_say("ufs: nufs: not taken, and UEFI's list is NOT back: no storage in this run\n");
			nufs_why(reason);
		}
		goto out;
	}
	lck_mtx_unlock(&ufs_lock);
	nufs_say("ufs: nufs: step 3: self-test\n");
	nufs_sum.step = 3;
	why = nufs_selftest();
	nufs_sum.selftest = why == NULL ? 1 : -1;
	if (why != NULL) {
		nufs_abort(why);
		goto out;
	}
	if (ufs_nufs_soak != 0) {
		nufs_say("ufs: nufs: step 3: soak (ufs_native_soak=%u)\n", ufs_nufs_soak);
		why = nufs_soak_run();
		nufs_sum.soak = why == NULL ? 1 : -1;
		if (why != NULL) {
			nufs_abort(why);
			goto out;
		}
	}
	if (ufs_write_part >= 0) {
		int k = nufs_unit_of((uint32_t)ufs_write_part);

		data_lun = k >= 0 ? ufs_nufs_units[k].lun : 0xff;
		if (data_lun == 0xff || strncmp((const char *)ufs_page->part[ufs_write_part].name, UFS_DATA_PART,
		    sizeof(UFS_DATA_PART)) != 0) {
			data_lun = -1;
		}
	}
	nufs_say("ufs: nufs: step 4: the fences\n");
	nufs_sum.step = 4;
	if (!nufs_fences(ufs_nufs_ro ? -1 : data_lun)) {
		ufs_write_part = -1;
	}
	if (!ufs_nufs_ro && ufs_write_part >= 0 && data_lun >= 0) {
		volatile struct loader_block_part *d = &ufs_page->part[ufs_write_part];

		window = ufshc_open_window((uint8_t)data_lun, d->start_lba, d->blocks) == 0;
		if (!window) {
			nufs_say("ufs: nufs: USERDATA's window could not be opened: everything read only\n");
			ufshc_force_ro();
			ufs_write_part = -1;
		}
	} else {
		ufshc_force_ro();
		if (ufs_write_part >= 0) {
			nufs_say("ufs: nufs: USERDATA is not where it should be: everything read only\n");
			ufs_write_part = -1;
		}
	}
	if (!nufs_prove_fences(data_lun, window)) {
		nufs_abort("the fences did not refuse what they must");
		goto out;
	}
	nufs_say("ufs: nufs: step 5: switched: every read%s through this kernel's own driver from now on; the loader is asked "
	    "for nothing (its core the kernel's with core0=1, else the loader's)\n", window ? ", and USERDATA's writes," : "");
	nufs_sum.step = 5;
	ufs_native_mapped = true;
	ufs_native_on = true;
	ufs_nufs_on = true;
	hakios_loader_core_take();      /* core0=1: the loader's core (nothing happens without it) */
out:
	nufs_soak_free();
	nufs_free_units();
	if (ufs_nufs_spots != NULL) {
		kfree_data(ufs_nufs_spots, NUFS_SPOTS_SIZE);
		ufs_nufs_spots = NULL;
	}
}

/*
 * A read through this kernel's own driver failed after the switch: the controller back to UEFI and the loader from
 * now on, if it can be given back; no storage otherwise. 0: the loader may be asked.
 */
int
ufs_nufs_failed(const char *name, uint64_t offset, int error)
{
	int e = 0;

	lck_mtx_lock(&ufs_nufs_mtx);
	if (ufs_nufs_on) {
		nufs_say("ufs: nufs: %s: a read at byte %llu failed here (%d): giving the controller back\n", name, offset, error);
		lck_mtx_lock(&ufs_write_mtx);           /* no write of ours in the middle */
		nufs_abort("a read failed after the switch");
		lck_mtx_unlock(&ufs_write_mtx);
	}
	if (ufs_dead) {
		e = EIO;
	}
	lck_mtx_unlock(&ufs_nufs_mtx);
	return e;
}

/* USERDATA's whole blocks, through the window (the whitelist refuses anything else again); ufs_write_mtx held */
int
ufs_nufs_write(uint32_t part, uint64_t offset, const uint8_t *src, uint64_t len)
{
	int e;

	if (ufs_lun[part] == 0xff) {
		nufs_refused("a write to %s: on a unit this kernel's driver does not write", nufs_pname(part));
		return EROFS;
	}
	e = ufshc_write(ufs_lun[part], ufs_lun_offset[part] + offset, src, len);
	if (e == 0 && ufs_nufs_verify != 0) {
		uint8_t *back = kalloc_data((vm_size_t)len, Z_WAITOK);

		if (back == NULL || ufshc_read(ufs_lun[part], ufs_lun_offset[part] + offset, back, len) != 0) {
			e = EIO;
		} else if (memcmp(back, src, (size_t)len) != 0) {
			if (ufs_nufs_verify_bad++ < 8) {
				nufs_say("ufs: nufs: %s bytes %llu..%llu read back DIFFERENT\n", (const char *)ufs_page->part[part].name,
				    offset, offset + len - 1);
			}
			e = EIO;
		}
		if (back != NULL) {
			kfree_data(back, (vm_size_t)len);
		}
	}
	if (e != 0) {
		ufs_write_errors++;
		if (ufs_write_errors <= 8) {
			nufs_say("ufs: nufs: %s: a write of bytes %llu..%llu failed (%d); not tried the other way\n",
			    (const char *)ufs_page->part[part].name, offset, offset + len - 1, e);
		}
		return e;
	}
	ufs_writes++;
	ufs_write_bytes += len;
	return 0;
}
