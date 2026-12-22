/*
 * hakios.ufs_own.c: own mode (ufs_native=4): each unit's GPT read here, its partitions made, the one partition that takes writes, the self test.
 */
#include "hakios.ufs_internal.h"

static struct loader_block *ufs_own_table;
SYSCTL_PROC(_kern_hakios, OID_AUTO, ufs_native, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    ufs_sysctl_native, "I", "1: the phone's storage is read by this kernel's own UFS driver, 0: through the loader");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_native_fallbacks, CTLFLAG_RD | CTLFLAG_LOCKED, &ufs_native_fallbacks,
    "times a read of this kernel's own UFS driver failed and the loader's was used instead");

/* ---- own mode (ufs_native=4): the GPTs read here, one partition that takes writes ---- */

/* Never written, whatever ufs_native_write= says: ufs_never_written and ufs_name_is(), hakios.ufs_wfilter.h. */

/* why the partition may not take writes; NULL: it may */
static const char *
ufs_own_unwritable(uint32_t part)
{
	const char *name = (const char *)ufs_page->part[part].name;
	const struct ufshc_unit *u = ufshc_unit((uint8_t)ufs_page->part[part].unit);

	for (unsigned i = 0; i < sizeof(ufs_never_written) / sizeof(ufs_never_written[0]); i++) {
		if (ufs_name_is(name, ufs_never_written[i])) {
			return "it is one that is never written";
		}
	}
	for (const char *c = name; *c != 0; c++) {
		if (strncasecmp(c, "efs", 3) == 0) {
			return "its name has \"efs\" in it";
		}
	}
	if (ufs_page->part[part].flags & BLOCK_PART_UNIT) {
		return "it is a whole logical unit";
	}
	if (u == NULL || u->boot_lun_id != 0 || u->write_protect != 0) {
		return "its logical unit is a boot unit, write protected, or not there";
	}
	if (ufs_page->part[part].block_size != 4096) {
		return "its blocks are not 4096 bytes";
	}
	return NULL;
}

/* the partition takes writes: ufs_native_write='s one, or one of those the write guard allows (hakios.ufs_rw.c) */
bool
ufs_own_writes(uint32_t part)
{
	return ufs_own && ((ufs_own_write_part >= 0 && part == (uint32_t)ufs_own_write_part) || ufs_rw_is(part));
}

/* Whole blocks [offset, offset + len) of a partition that takes writes, from src. */
static int
ufs_own_write(uint32_t part, uint64_t offset, const uint8_t *src, uint64_t len)
{
	uint64_t size;

	if (!ufs_own_writes(part)) {
		ufs_write_refused++;
		return EROFS;
	}
	size = ufs_part_bytes(part);
	if (len == 0 || offset % 4096 != 0 || len % 4096 != 0) {
		return EINVAL;
	}
	if (offset > size || len > size - offset) {
		ufs_write_refused++;
		return EROFS;
	}
	if (ufs_rw_is(part)) {
		return ufs_rw_write(part, offset, src, len, false);
	}
	if (ufshc_write(ufs_lun[part], ufs_lun_offset[part] + offset, src, len) != 0) {
		ufs_write_errors++;
		return EIO;
	}
	ufs_writes++;
	ufs_write_bytes += len;
	return 0;
}

/* A write to /dev/rufs_NAME in own mode: whole blocks, out of user memory a megabyte at a time. */
int
ufs_own_cwrite(uint32_t part, struct uio *uio)
{
	uint8_t *bounce;
	int error = 0;

	if (!ufs_ready || part >= ufs_parts || !ufs_own_writes(part)) {
		ufs_write_refused++;
		return EROFS;
	}
	if (uio_offset(uio) < 0 || (uint64_t)uio_offset(uio) % 4096 != 0 || (uint64_t)uio_resid(uio) % 4096 != 0) {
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
			if (ufs_rw_is(part)) {                  /* (side by side: hakios.ufs_rw.c has its own lock) */
				error = ufs_rw_write(part, (uint64_t)at, bounce, (uint64_t)want, false);
			} else {
				lck_mtx_lock(&ufs_write_mtx);
				error = ufs_own_write(part, (uint64_t)at, bounce, (uint64_t)want);
				lck_mtx_unlock(&ufs_write_mtx);
			}
			if (error != 0) {
				uio_setoffset(uio, at);
				uio_setresid(uio, uio_resid(uio) + want);
			}
		}
	}
	kfree_data(bounce, ufs_buffer_size);
	return error;
}

uint32_t
ufs_le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

uint64_t
ufs_le64(const uint8_t *p)
{
	return (uint64_t)ufs_le32(p) | (uint64_t)ufs_le32(p + 4) << 32;
}

/*
 * One logical unit's GPT, read with the controller's driver, into the table: its partitions,
 * then the unit itself. Refused whole (and the unit left out) on anything not right.
 */
static const char *
ufs_own_gpt(uint8_t lun, const struct ufshc_unit *u, uint32_t *added)
{
	uint8_t *h = kalloc_data(4096, Z_WAITOK), *t = NULL;
	uint32_t count, tblocks, first_new = ufs_parts;
	uint64_t elba, first, last, backup;
	struct ufs_gpt_head g;
	const char *why = NULL;

	*added = 0;
	if (h == NULL) {
		return "no memory";
	}
	if (ufshc_read(lun, 4096, h, 4096) != 0) {
		why = "its block 1 could not be read";
		goto out;
	}
	why = ufs_gpt_head_check(h, u->blocks, &g);
	if (why != NULL) {
		goto out;
	}
	count = g.count, tblocks = g.tblocks, elba = g.elba, first = g.first, last = g.last, backup = g.backup;
	t = kalloc_data(tblocks * 4096, Z_WAITOK);
	if (t == NULL || ufshc_read(lun, elba * 4096, t, tblocks * 4096) != 0) {
		why = "its partition table could not be read";
		goto out;
	}
	if (crc32(0, t, count * 128) != ufs_le32(h + 88)) {
		why = "the partition table's CRC";
		goto out;
	}
	for (uint32_t i = 0; i < count; i++) {
		const uint8_t *e = t + 128 * i;
		struct loader_block_part *bp;
		uint64_t a = ufs_le64(e + 32), b = ufs_le64(e + 40);
		bool used = false;
		char name[36];
		uint32_t n = 0;

		for (int k = 0; k < 16; k++) {
			used |= e[k] != 0;
		}
		if (!used) {
			continue;
		}
		if (a < first || b < a || b > last) {
			why = "a partition outside the usable range";
			goto out;
		}
		for (uint32_t j = 0; j < i; j++) {
			const uint8_t *o = t + 128 * j;
			bool other = false;

			for (int k = 0; k < 16; k++) {
				other |= o[k] != 0;
			}
			if (other && a <= ufs_le64(o + 40) && ufs_le64(o + 32) <= b) {
				why = "two partitions overlap";
				goto out;
			}
		}
		for (; n < 35 && (e[56 + 2 * n] | e[57 + 2 * n]) != 0; n++) {
			uint16_t ch = (uint16_t)(e[56 + 2 * n] | e[57 + 2 * n] << 8);

			name[n] = ch < 0x80 ? (char)ch : '?';
		}
		name[n] = 0;
		if (n == 0) {
			printf("ufs: own: LUN %u: a partition with no name (blocks %llu..%llu): left out\n", lun, a, b);
			continue;
		}
		if (ufs_entry(name) != BLOCK_MAX_PARTS) {
			printf("ufs: own: LUN %u: a second partition named %s: left out\n", lun, name);
			continue;
		}
		if (ufs_parts + 1 >= BLOCK_MAX_PARTS) {
			why = "more partitions than the table holds";
			goto out;
		}
		bp = &ufs_own_table->part[ufs_parts];
		strlcpy(bp->name, name, sizeof(bp->name));
		bp->block_size = 4096;
		bp->blocks = b - a + 1;
		bp->start_lba = a;
		bp->unit = lun;
		bp->lun = lun;
		ufs_lun[ufs_parts] = lun;
		ufs_lun_offset[ufs_parts] = a * 4096;
		ufs_parts++;
		(*added)++;
	}
	{
		struct loader_block_part *bp = &ufs_own_table->part[ufs_parts];

		snprintf(bp->name, sizeof(bp->name), "unit%u", lun);
		bp->block_size = 4096;
		bp->blocks = u->blocks;
		bp->unit = lun;
		bp->lun = lun;
		bp->flags = BLOCK_PART_UNIT;
		ufs_lun[ufs_parts] = lun;
		ufs_lun_offset[ufs_parts] = 0;
		ufs_parts++;
	}
	printf("ufs: own: LUN %u: GPT right (header and table CRCs, %u entries, usable %llu..%llu, backup at %llu): %u "
	    "partitions\n", lun, count, first, last, backup, *added);
out:
	if (why != NULL) {
		ufs_parts = first_new;          /* (none of this unit's is kept) */
		*added = 0;
	}
	if (t != NULL) {
		kfree_data(t, tblocks * 4096);
	}
	kfree_data(h, 4096);
	return why;
}

/*
 * ufs_native_test=1 (own mode): the refusals that must happen, then, if a partition takes
 * writes, a pattern written, read back, and what was there put back and read back, at its
 * first blocks, its middle and its last blocks.
 */
static void
ufs_own_test(uint32_t mode)
{
	uint8_t *saved = kalloc_data(64 << 10, Z_WAITOK), *pattern = kalloc_data(64 << 10, Z_WAITOK);
	uint8_t *back = kalloc_data(64 << 10, Z_WAITOK);
	uint32_t refused = 0, wrong = 0, places = 0;

	if (saved == NULL || pattern == NULL || back == NULL) {
		printf("ufs: own test: no memory\n");
		goto out;
	}
	bzero(pattern, 64 << 10);
	/* 1. every partition that is not the one: a write refused by the partition layer */
	for (uint32_t i = 0; i < ufs_parts; i++) {
		int e;

		if (ufs_own_writes(i) || (ufs_page->part[i].flags & BLOCK_PART_UNIT)) {
			continue;
		}
		e = ufs_own_write(i, 0, pattern, 4096);
		printf("ufs: own test: a write to %s: %s (%d)\n", ufs_page->part[i].name, e == EROFS ? "refused, as it should be" :
		    "NOT REFUSED", e);
		e == EROFS ? refused++ : wrong++;
	}
	if (ufs_own_write_part >= 0) {
		uint32_t wp = (uint32_t)ufs_own_write_part;
		uint64_t size = ufs_part_bytes(wp), first = ufs_page->part[wp].start_lba, blocks = ufs_page->part[wp].blocks;
		uint8_t lun = ufs_lun[wp];
		const uint64_t at[3] = { 0, size / 2 / 4096 * 4096, size - (64 << 10) };
		int e;

		/* 2. past its end, by the partition layer; around it, by the controller's own whitelist */
		e = ufs_own_write(wp, size, pattern, 4096);
		printf("ufs: own test: a write past the end of %s: %s (%d)\n", ufs_page->part[wp].name, e != 0 ? "refused" :
		    "NOT REFUSED", e);
		e != 0 ? refused++ : wrong++;
		e = ufs_own_write(wp, size - 4096, pattern, 8192);
		printf("ufs: own test: a write across the end of %s: %s (%d)\n", ufs_page->part[wp].name, e != 0 ? "refused" :
		    "NOT REFUSED", e);
		e != 0 ? refused++ : wrong++;
		{
			const struct {
				uint8_t lun;
				uint64_t lba;
				const char *what;
			} probe[] = {
				{ lun, first - 1, "the block before it" }, { lun, first + blocks, "the block after it" },
				{ (uint8_t)(lun ^ 1), first, "its first block's number on the other unit" }, { lun, 1, "the GPT header" },
			};

			for (unsigned k = 0; k < sizeof(probe) / sizeof(probe[0]); k++) {
				e = ufshc_selftest_refusal(probe[k].lun, probe[k].lba);
				printf("ufs: own test: the controller's whitelist on a write of %s (LUN %u, block %llu): %s\n",
				    probe[k].what, probe[k].lun, probe[k].lba, e == EPERM ? "refused, as it should be" : "LET THROUGH");
				e == EPERM ? refused++ : wrong++;
			}
			e = ufshc_selftest_refusal(lun, first + blocks - 1);
			printf("ufs: own test: ... and on its own last block: %s\n", e == 0 ? "let through, as it should be" :
			    "REFUSED");
			e == 0 ? (void)0 : (void)wrong++;
		}
		/* 3. write, read back, put back, read back */
		for (unsigned k = 0; k < 3 && size >= (192 << 10); k++) {
			uint64_t seed = 0x5c10a + k * 7919;
			bool same;

			for (uint32_t i = 0; i < (64 << 10); i++) {
				seed = seed * 6364136223846793005ULL + 1442695040888963407ULL;
				pattern[i] = (uint8_t)(seed >> 33);
			}
			if (ufs_read(wp, at[k], saved, 64 << 10) != 0 || ufs_own_write(wp, at[k], pattern, 64 << 10) != 0 ||
			    ufs_read(wp, at[k], back, 64 << 10) != 0) {
				printf("ufs: own test: %s, 64 KB at %llu: a read or the write FAILED\n", ufs_page->part[wp].name, at[k]);
				wrong++;
				continue;
			}
			same = memcmp(back, pattern, 64 << 10) == 0;
			if (ufs_own_write(wp, at[k], saved, 64 << 10) != 0 || ufs_read(wp, at[k], back, 64 << 10) != 0) {
				printf("ufs: own test: %s, 64 KB at %llu: putting it back FAILED\n", ufs_page->part[wp].name, at[k]);
				wrong++;
				continue;
			}
			printf("ufs: own test: %s, 64 KB at byte %llu (LUN %u blocks %llu..%llu): written, read back %s; put back, "
			    "read back %s\n", ufs_page->part[wp].name, at[k], lun, first + at[k] / 4096, first + at[k] / 4096 + 15,
			    same ? "the same" : "DIFFERENT", memcmp(back, saved, 64 << 10) == 0 ? "as it was" : "NOT AS IT WAS");
			same && memcmp(back, saved, 64 << 10) == 0 ? places++ : wrong++;
		}
		if (mode == 2) {
			/* 4. one block left written, for the computer to find in the image after the run */
			bzero(pattern, 4096);
			snprintf((char *)pattern, 4096, "SCION-UFS-OWN-WRITE %s LUN %u block %llu", ufs_page->part[wp].name, lun, first);
			for (uint32_t i = 64; i < 4096; i++) {
				pattern[i] = (uint8_t)(i * 7 + 3);
			}
			e = ufs_own_write(wp, 0, pattern, 4096);
			printf("ufs: own test: ufs_native_test=2: the first block of %s left written (\"%s\", then i*7+3): %d\n",
			    ufs_page->part[wp].name, (const char *)pattern, e);
			e == 0 ? (void)0 : (void)wrong++;
		}
		e = ufshc_sync();
		printf("ufs: own test: SYNCHRONIZE CACHE: %d\n", e);
		e == 0 ? (void)0 : (void)wrong++;
	}
	printf("ufs: own test %s: %u refusals as they should be, %u places written and put back, %u wrong\n",
	    wrong == 0 ? "PASSED" : "FAILED", refused, places, wrong);
out:
	if (saved != NULL) {
		kfree_data(saved, 64 << 10);
	}
	if (pattern != NULL) {
		kfree_data(pattern, 64 << 10);
	}
	if (back != NULL) {
		kfree_data(back, 64 << 10);
	}
}

/* own mode's start: the controller taken (ufs_native=4) or only looked at (5), then the GPTs and the devices */
void
ufs_own_init(uint32_t mode)
{
	char wname[40] = "";
	uint32_t test = 0, made, units = 0;

	if (!ufshc_own_probe()) {
		if (ufshc_own_stopped()) {
			printf("ufs: own: stopped at the step ufs_native_step= asked for: no storage from it in this run\n");
		} else if (mode == 4) {
			printf("ufs: own: this kernel's own UFS driver is not used: no storage\n");
		}
		return;
	}
	ufs_own_table = kalloc_data(sizeof(struct loader_block), Z_WAITOK);
	if (ufs_own_table == NULL) {
		return;
	}
	ufs_own_table->magic = BLOCK_MAGIC;
	ufs_own_table->version = BLOCK_VERSION;
	ufs_own_table->size = sizeof(struct loader_block);
	ufs_page = ufs_own_table;
	ufs_parts = 0;
	memset(ufs_lun, 0xff, sizeof(ufs_lun));
	for (uint8_t lun = 0; lun < UFSHC_LUNS; lun++) {
		const struct ufshc_unit *u = ufshc_unit(lun);
		const char *why;
		uint32_t added;

		if (u == NULL || u->block_size != 4096) {
			continue;
		}
		why = ufs_own_gpt(lun, u, &added);
		if (why != NULL) {
			printf("ufs: own: LUN %u: no partitions read: %s\n", lun, why);
		}
		units++;
	}
	ufs_own_table->parts = ufs_parts;
	ufs_buffer_size = 1u << 20;     /* (no loader buffer: the size reads and writes are cut into) */
	ufs_buffer = NULL;
	ufs_own = true;
	ufs_native_on = true;
	ufs_native_mapped = true;
	made = ufs_make_nodes();
	ufs_ready = true;
	printf("ufs: own: %u partitions on %u logical units as /dev/ufs_NAME and /dev/rufs_NAME, read by this kernel's own "
	    "UFS driver; nothing asked of the loader\n", made, units);
	for (uint32_t i = 0; i < ufs_parts; i++) {
		volatile struct loader_block_part *e = &ufs_page->part[i];

		printf("ufs: own: %-12s LUN %u, blocks %llu..%llu (%llu MB)%s\n", e->name, e->unit, e->start_lba,
		    e->start_lba + e->blocks - 1, e->blocks * e->block_size >> 20, (e->flags & BLOCK_PART_UNIT) ? ", the whole unit" :
		    "");
	}

	/* ufs_native_write=NAME: own mode: the one partition that takes writes, through /dev/rufs_NAME (never EFS, BOOT, PARAM ...) */
	if (PE_parse_boot_arg_str("ufs_native_write", wname, sizeof(wname)) && wname[0] != 0 && ufs_filevol_selected) {
		printf("ufs: own: ufs_native_write=%s refused with system_apfs=filevol; raw partition writes stay disabled\n", wname);
	} else if (wname[0] != 0 && ufshc_guarded()) {
		printf("ufs: own: ufs_native_write=%s refused: this controller's writes are its write guard's (ufs_native_allow=)\n", wname);
	} else if (wname[0] != 0) {
		uint32_t part = ufs_entry(wname);
		const char *why = part == BLOCK_MAX_PARTS ? "there is no partition of that name" : ufs_own_unwritable(part);

		if (why == NULL && ufshc_open_window(ufs_lun[part], ufs_page->part[part].start_lba, ufs_page->part[part].blocks) != 0) {
			why = "the controller's driver would not open the window";
		}
		if (why != NULL) {
			printf("ufs: own: ufs_native_write=%s REFUSED: %s; nothing takes writes\n", wname, why);
		} else {
			ufs_own_write_part = (int)part;
			printf("ufs: own: /dev/rufs_%s takes writes (whole blocks, LUN %u blocks %llu..%llu); everything else of the "
			    "storage is read only\n", wname, ufs_lun[part], ufs_page->part[part].start_lba,
			    ufs_page->part[part].start_lba + ufs_page->part[part].blocks - 1);
		}
	}
	ufs_rw_start();
	/* ufs_native_test=1: own mode's test at start: the refusals, and writes put back (2: one block left written) */
	if (PE_parse_boot_argn("ufs_native_test", &test, sizeof(test)) && test != 0) {
		ufs_own_test(test);
		(void)ufshc_guard_test();
	}
	test = 0;
	if (PE_parse_boot_argn("ufs_native_bench", &test, sizeof(test)) && test != 0) {
		/* (as with the loader: N threads at random places of darwin, then back to the loader) */
		ufs_native_bench();
		hakios_ufs_report("after the bench");
		loader_return();
	}
}
