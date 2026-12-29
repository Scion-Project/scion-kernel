/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/ufs_guard_test.c: the write guard of the phone's flash (drivers/storage/ufs/guard/hakios.ufs_guard.h, the Pixel 10's list
 * hakios.ufs_guard_frankel.h, and the reading of a unit's two partition tables, hakios.ufs_guard_gpt.h) on a computer, under
 * the address and undefined-behaviour sanitizers. tools/ufs-guard-test.sh also runs it against broken copies of the three,
 * each of which must fail here.
 *
 *   names     every Android partition refused whatever the case or the slot, and any name that is not one of the port's own
 *   tables    a right pair read as it is; every byte of both headers and of the table changed in turn, each found; tables
 *             that contradict each other, wrong geometry, partitions over each other or outside the usable blocks
 *   arming    by name only; one refused name refuses all; boot units, protected units, doubled names, two units
 *   writes    every range around every partition of a phone-like table against rules worked out here another way, and at
 *             the top of the 64-bit block space; the commands that are never sent; a guard stopped, or read only
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static unsigned int
crc32(unsigned int crc, const void *buf, size_t len)
{
	static unsigned int table[256];
	const unsigned char *p = buf;

	for (unsigned int i = 0; i < 256 && table[255] == 0; i++) {
		unsigned int c = i;

		for (int k = 0; k < 8; k++) {
			c = c >> 1 ^ (0xedb88320u & (0u - (c & 1)));
		}
		table[i] = c;
	}
	crc = ~crc;
	while (len-- > 0) {
		crc = crc >> 8 ^ table[(crc ^ *p++) & 0xff];
	}
	return ~crc;
}

#include "hakios.ufs_guard_frankel.h"
#include "hakios.ufs_guard_gpt.h"

static unsigned long checks, failures;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { if (failures++ < 30) { printf("FAIL %d: ", __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

#define UNIT_BLOCKS     40000ull
#define ENTRIES         128u
#define TABLE           4u                      /* its blocks */
#define FIRST           6ull
#define LAST            (UNIT_BLOCKS - 6)

/* ---- a unit's tables, made here ---- */

struct part {
	const char *name;
	uint64_t first, blocks;
};

static const struct part phone[] = {
	{ "bl1_a", 256, 256 }, { "abl_a", 512, 256 }, { "boot_a", 768, 1024 }, { "vbmeta_a", 1792, 16 }, { "persist", 1808, 200 },
	{ "misc", 2008, 1 }, { "super", 2048, 8192 }, { "scion", 10240, 4096 }, { "metadata", 14336, 1024 }, { "userdata", 15360, 8192 },
	{ "scion_data", 23552, 2048 }, { "spare_thing", 25600, 256 }, { "efs", 30000, 100 },
};
#define PHONE_PARTS     (sizeof(phone) / sizeof(phone[0]))

struct image {
	uint8_t mbr[4096], primary[4096], backup[4096], table[TABLE * 4096];
};

static void
put(uint8_t *p, uint64_t v, int bytes)
{
	for (int i = 0; i < bytes; i++, v >>= 8) {
		p[i] = (uint8_t)v;
	}
}

static void
seal(uint8_t *h, const uint8_t *table, uint32_t count)
{
	put(h + 88, crc32(0, table, count * 128), 4);
	put(h + 16, 0, 4);
	put(h + 16, crc32(0, h, 92), 4);
}

static void
make_header(uint8_t *h, uint64_t own, uint64_t other, uint64_t entries)
{
	memset(h, 0, 4096);
	memcpy(h, "EFI PART", 8);
	put(h + 8, 0x10000, 4);
	put(h + 12, 92, 4);
	put(h + 24, own, 8);
	put(h + 32, other, 8);
	put(h + 40, FIRST, 8);
	put(h + 48, LAST, 8);
	memset(h + 56, 0xd1, 16);
	put(h + 72, entries, 8);
	put(h + 80, ENTRIES, 4);
	put(h + 84, 128, 4);
}

static void
make_image(struct image *m, const struct part *parts, size_t n)
{
	memset(m, 0, sizeof(*m));
	m->mbr[510] = 0x55;
	m->mbr[511] = 0xaa;
	for (size_t i = 0; i < n; i++) {
		uint8_t *e = m->table + 128 * i;

		memset(e, (int)(i + 1), 32);
		put(e + 32, parts[i].first, 8);
		put(e + 40, parts[i].first + parts[i].blocks - 1, 8);
		for (size_t k = 0; parts[i].name[k] != 0; k++) {
			e[56 + 2 * k] = (uint8_t)parts[i].name[k];
		}
	}
	make_header(m->primary, 1, UNIT_BLOCKS - 1, 2);
	make_header(m->backup, UNIT_BLOCKS - 1, 1, UNIT_BLOCKS - 1 - TABLE);
	seal(m->primary, m->table, ENTRIES);
	seal(m->backup, m->table, ENTRIES);
}

/* what the driver does with the blocks it read */
static const char *
read_image(const struct image *m, struct ufs_guard_table *t, struct ufs_guard_mark *mark)
{
	struct ufs_guard_head p, b;
	const char *why = ufs_guard_head_read(m->primary, 1, UNIT_BLOCKS, &p);

	why = why != NULL ? why : ufs_guard_head_read(m->backup, UNIT_BLOCKS - 1, UNIT_BLOCKS, &b);
	why = why != NULL ? why : ufs_guard_heads_agree(&p, &b, UNIT_BLOCKS);
	why = why != NULL ? why : ufs_guard_entries_read(m->table, &p, UNIT_BLOCKS, t);
	if (why == NULL && mark != NULL) {
		ufs_guard_mark_make(mark, m->mbr, m->primary, m->backup, &p);
	}
	return why;
}

/* ---- names ---- */

static void
test_names(void)
{
	static const char *const never[] = {
		"userdata", "USERDATA", "userdata_exp.ai", "super", "Super", "metadata", "misc", "persist", "boot_a", "boot_b", "boot", "BOOT_A",
		"init_boot_a", "vendor_boot_b", "vendor_kernel_boot_a", "vbmeta_a", "vbmeta_system_b", "vbmeta_vendor_a", "dtbo_a", "dtbo",
		"bl1_a", "bl2_b", "bl31_a", "pbl_a", "abl_b", "abl", "efs", "efs_backup", "modem_a", "modem_userdata", "frp", "devinfo",
		"tzsw_a", "gsa_a", "ldfw_b", "trusty_persist", "cpm_a", "my_efs_copy", "secEFS", "scion_a", "scion_B", "ios_efs", "", "recovery",
	};
	/* what must be on the list by name, whatever the other two nets would have caught */
	static const char *const listed[] = {
		"userdata", "super", "metadata", "misc", "persist", "boot", "init_boot", "vendor_boot", "vbmeta", "vbmeta_system", "dtbo", "bl1", "bl2",
		"bl31", "abl", "pbl", "efs", "efs_backup", "modem", "modem_userdata", "frp", "devinfo", "vendor", "cache",
	};
	static const char *const own[] = { "scion", "scion_data", "SCION", "ios", "ios_root", "darwin", "scion_ab", "scion_c", "scion-a" };
	static const char *const nobodys[] = { "spare", "cust", "xscion", "sciom", "android_thing", "io", "s" };
	const struct ufs_guard_device *d = &ufs_guard_frankel;

	for (size_t i = 0; i < sizeof(never) / sizeof(never[0]); i++) {
		CHECK(ufs_guard_never(d, never[i]), "%s may be written", never[i]);
	}
	for (size_t i = 0; i < sizeof(listed) / sizeof(listed[0]); i++) {
		char slot[UFS_GUARD_NAME];

		CHECK(ufs_guard_listed(d->never, d->never_count, listed[i]), "%s is not on the list", listed[i]);
		snprintf(slot, sizeof(slot), "%s_b", listed[i]);
		CHECK(ufs_guard_listed(d->never, d->never_count, slot), "%s is not on the list", slot);
	}
	for (size_t i = 0; i < sizeof(own) / sizeof(own[0]); i++) {
		CHECK(!ufs_guard_never(d, own[i]) && ufs_guard_listed(d->own, d->own_count, own[i]), "%s may not be allowed", own[i]);
	}
	for (size_t i = 0; i < sizeof(nobodys) / sizeof(nobodys[0]); i++) {
		CHECK(!ufs_guard_listed(d->own, d->own_count, nobodys[i]), "%s taken for the port's own", nobodys[i]);
	}
	/* the matcher itself */
	static const struct { const char *name, *pattern; bool match; } glob[] = {
		{ "abc", "abc", true }, { "abc", "ab", false }, { "ab", "abc", false }, { "abc", "a*", true }, { "a", "a*", true },
		{ "abc", "*c", true }, { "abc", "*b", false }, { "abcbd", "*b*d", true }, { "aefsb", "*efs*", true }, { "aefb", "*efs*", false },
		{ "", "*", true }, { "", "a", false }, { "ABC", "abc", true }, { "abab", "*ab", true }, { "x", "", false }, { "", "", true },
	};
	for (size_t i = 0; i < sizeof(glob) / sizeof(glob[0]); i++) {
		CHECK(ufs_guard_glob(glob[i].name, strlen(glob[i].name), glob[i].pattern) == glob[i].match, "\"%s\" against \"%s\"",
		    glob[i].name, glob[i].pattern);
	}
	CHECK(ufs_guard_same_name("Scion", "sCION") && !ufs_guard_same_name("scion", "scio") && !ufs_guard_same_name("scio", "scion"),
	    "names compared without case");
	/* a rule for every number, each with its own name */
	for (uint32_t i = 0; i < UFS_GUARD_RULES; i++) {
		for (uint32_t k = 0; k < i; k++) {
			CHECK(strcmp(ufs_guard_rule_name(i), ufs_guard_rule_name(k)) != 0, "rules %u and %u have one name", i, k);
		}
	}
	CHECK(strcmp(ufs_guard_rule_name(UFS_GUARD_RULES), "?") == 0, "a rule that is none");
}

/* ---- tables ---- */

static void
test_tables(void)
{
	static struct image good, bad;
	static struct ufs_guard_table t, u;
	struct ufs_guard_mark a, b;
	const char *why;

	make_image(&good, phone, PHONE_PARTS);
	why = read_image(&good, &t, &a);
	CHECK(why == NULL, "a right pair of tables: %s", why);
	CHECK(t.count == PHONE_PARTS && t.first == FIRST && t.last == LAST && t.unit_blocks == UNIT_BLOCKS, "its geometry");
	for (size_t i = 0; i < PHONE_PARTS && i < t.count; i++) {
		CHECK(strcmp(t.entry[i].name, phone[i].name) == 0 && t.entry[i].first == phone[i].first &&
		    t.entry[i].blocks == phone[i].blocks, "partition %zu", i);
	}
	(void)read_image(&good, &u, &b);
	CHECK(ufs_guard_mark_same(&a, &b), "the same tables, another mark");

	/* one bit of any byte that is anything: refused, or (outside the header proper) at least another mark */
	for (size_t at = 0; at < 4 * 4096 + sizeof(good.table); at += at < 4096 * 4 && (at % 4096) >= 128 ? 97 : 1) {
		uint8_t *byte;
		struct ufs_guard_mark m;

		if (at >= 3 * 4096 && at < 4 * 4096) {
			continue;
		}
		bad = good;
		byte = at < 4096 ? &bad.primary[at] : at < 2 * 4096 ? &bad.backup[at - 4096] : at < 3 * 4096 ? &bad.mbr[at - 2 * 4096] :
		    &bad.table[at - 4 * 4096];
		*byte ^= (uint8_t)(1u << (at % 8));
		why = read_image(&bad, &u, &m);
		if ((at < 2 * 4096 && at % 4096 < 92) || at >= 4 * 4096) {
			CHECK(why != NULL, "byte %zu changed, and the tables are still right", at);
		} else {
			CHECK(why != NULL || !ufs_guard_mark_same(&a, &m), "byte %zu changed, and nobody noticed", at);
		}
	}
	/* a mark that differs in the disk's GUID or the table alone */
	b = a;
	b.disk[15] ^= 1;
	CHECK(!ufs_guard_mark_same(&a, &b), "another disk, the same mark");
	b = a;
	b.entries_crc ^= 1;
	CHECK(!ufs_guard_mark_same(&a, &b), "another table, the same mark");

	/* wrong on purpose, with right CRCs: field, bytes, primary's value, backup's value (0: as it was) */
	static const struct { int at, bytes; uint64_t primary, backup; const char *what; } wrong[] = {
		{ 8, 4, 0x20000, 0, "revision" }, { 24, 8, 2, 0, "own block" }, { 24, 8, 0, UNIT_BLOCKS - 2, "the backup's own block" },
		{ 32, 8, UNIT_BLOCKS - 2, 0, "the backup's place" }, { 32, 8, 0, 2, "the primary's place" },
		{ 40, 8, FIRST + 1, 0, "first usable, primary alone" }, { 48, 8, 0, LAST - 1, "last usable, backup alone" },
		{ 40, 8, 5, 5, "usable blocks over the primary's table" }, { 48, 8, UNIT_BLOCKS - 5, UNIT_BLOCKS - 5, "... over the backup's" },
		{ 48, 8, UNIT_BLOCKS, UNIT_BLOCKS, "... past the unit" }, { 48, 8, 5, 5, "... the wrong way round" },
		{ 56, 1, 7, 0, "the disk's GUID" }, { 72, 8, 1, 0, "the table over its header" }, { 72, 8, 3, 0, "the table into the usable blocks" },
		{ 72, 8, 6, 0, "the table past the first usable block" }, { 72, 8, 0, UNIT_BLOCKS - 4, "the backup's table over its header" },
		{ 72, 8, 0, LAST, "the backup's table in the usable blocks" }, { 72, 8, 0, UNIT_BLOCKS - 1, "the backup's table is its header" },
		{ 80, 4, 257, 257, "too many entries" }, { 84, 4, 256, 256, "entries of 256 bytes" }, { 80, 4, 64, 0, "a shorter table" },
	};
	for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
		static uint8_t big[257 * 256];

		bad = good;
		memcpy(big, bad.table, sizeof(bad.table));
		if (wrong[i].primary != 0) {
			put(bad.primary + wrong[i].at, wrong[i].primary, wrong[i].bytes);
		}
		if (wrong[i].backup != 0) {
			put(bad.backup + wrong[i].at, wrong[i].backup, wrong[i].bytes);
		}
		seal(bad.primary, big, ENTRIES);
		seal(bad.backup, big, ENTRIES);
		CHECK(read_image(&bad, &u, NULL) != NULL, "%s: taken as right", wrong[i].what);
	}
	{
		struct ufs_guard_head h;

		CHECK(ufs_guard_head_read(good.primary, 2, UNIT_BLOCKS, &h) != NULL, "a header read at another block than it says");
		bad = good;
		bad.primary[7] = 'X';
		seal(bad.primary, bad.table, ENTRIES);
		CHECK(ufs_guard_head_read(bad.primary, 1, UNIT_BLOCKS, &h) != NULL, "a signature that is not one");
		bad = good;
		put(bad.primary + 80, UFS_GUARD_ENTRIES + 1, 4);
		seal(bad.primary, bad.table, ENTRIES);
		CHECK(ufs_guard_head_read(bad.primary, 1, UNIT_BLOCKS, &h) != NULL, "more entries than there is room for");
		put(bad.primary + 80, UFS_GUARD_ENTRIES, 4);
		seal(bad.primary, bad.table, ENTRIES);
		CHECK(ufs_guard_head_read(bad.primary, 1, UNIT_BLOCKS, &h) == NULL, "as many entries as there is room for");
		bad = good;
		put(bad.primary + 48, UNIT_BLOCKS, 8);
		seal(bad.primary, bad.table, ENTRIES);
		CHECK(ufs_guard_head_read(bad.primary, 1, UNIT_BLOCKS, &h) != NULL, "a last usable block past the unit");
		/* a backup for another table, right in itself */
		bad = good;
		bad.table[128 * 20 + 56] = 'x';
		seal(bad.backup, bad.table, ENTRIES);
		memcpy(bad.table, good.table, sizeof(bad.table));
		CHECK(read_image(&bad, &u, NULL) != NULL, "a backup header with the CRC of another table");
	}
	for (uint32_t size = 91; size <= 4097; size += 4006) {
		bad = good;
		put(bad.primary + 12, size, 4);
		put(bad.primary + 16, 0, 4);
		put(bad.primary + 16, crc32(0, bad.primary, size > 4096 ? 4096 : size), 4);
		CHECK(read_image(&bad, &u, NULL) != NULL, "a header of %u bytes", size);
	}

	/* partitions that cannot be */
	static const struct { struct part p[2]; const char *what; } odd[] = {
		{ { { "a", 100, 10 }, { "b", 109, 5 } }, "one over the other's last block" },
		{ { { "a", 100, 10 }, { "b", 90, 11 } }, "one over the other's first block" },
		{ { { "a", 100, 10 }, { "b", 102, 2 } }, "one inside the other" },
		{ { { "a", FIRST - 1, 10 }, { "b", 200, 1 } }, "before the usable blocks" },
		{ { { "a", LAST, 2 }, { "b", 200, 1 } }, "past the usable blocks" },
		{ { { "a", 100, 0 }, { "b", 200, 1 } }, "its end before its start" },
	};
	for (size_t i = 0; i < sizeof(odd) / sizeof(odd[0]); i++) {
		make_image(&bad, odd[i].p, 2);
		CHECK(read_image(&bad, &u, NULL) != NULL, "a partition %s: taken as right", odd[i].what);
	}
	const struct part touching[] = { { "a", FIRST, 10 }, { "b", FIRST + 10, 5 }, { "c", LAST, 1 } };
	make_image(&bad, touching, 3);
	CHECK(read_image(&bad, &u, NULL) == NULL && u.count == 3, "partitions side by side, and at both ends");

	/* names: all 36 characters, and what is not ASCII */
	const struct part longest[] = { { "scion_678901234567890123456789012345", FIRST, 1 } };
	make_image(&bad, longest, 1);
	bad.table[56 + 1] = 0x01;                       /* U+0173, not an 's' */
	bad.table[56 + 2 * 7] = ' ';
	seal(bad.primary, bad.table, ENTRIES);
	seal(bad.backup, bad.table, ENTRIES);
	CHECK(read_image(&bad, &u, NULL) == NULL && strcmp(u.entry[0].name, "?cion_6?8901234567890123456789012345") == 0,
	    "a name of 36 characters, one not ASCII: \"%s\"", u.entry[0].name);
}

/* ---- arming ---- */

static struct ufs_guard_table lun0, lun1, lun2;
static struct ufs_guard_unit units[UFS_GUARD_UNITS];

static void
make_units(void)
{
	static const struct part second[] = { { "scion_two", 100, 50 }, { "scion_data", 200, 50 } };
	static const struct part third[] = { { "scion_boot3", 100, 50 } };
	static struct image m;

	make_image(&m, phone, PHONE_PARTS);
	CHECK(read_image(&m, &lun0, NULL) == NULL, "unit 0");
	make_image(&m, second, 1);
	CHECK(read_image(&m, &lun1, NULL) == NULL, "unit 1");
	make_image(&m, third, 1);
	CHECK(read_image(&m, &lun2, NULL) == NULL, "unit 2");
	memset(units, 0, sizeof(units));
	units[0] = (struct ufs_guard_unit){ .present = true, .block_size = 4096, .table = &lun0 };
	units[1] = (struct ufs_guard_unit){ .present = true, .block_size = 4096, .table = &lun1 };
	units[2] = (struct ufs_guard_unit){ .present = true, .block_size = 4096, .table = &lun2, .boot_lun_id = 1 };
}

static const char *
arm(struct ufs_guard *g, const char *names)
{
	char about[UFS_GUARD_NAME];

	memset(g, 0, sizeof(*g));
	g->device = &ufs_guard_frankel;
	return ufs_guard_arm(g, names, units, about);
}

static void
test_arming(void)
{
	static struct ufs_guard g;
	static const char *const right[] = { "scion", "scion_data", "scion,scion_data", "scion_data,scion" };
	static const char *const wrong[] = {
		"", ",", "scion,", ",scion", "scion,,scion_data", "scion scion_data", "scion;", "0", "10240", "0x2800", "10240-14335", "LUN0:10240",
		"scion=10240", "userdata", "super", "metadata", "misc", "persist", "boot_a", "boot", "vbmeta_a", "efs", "bl1_a", "spare_thing",
		"scion,userdata", "userdata,scion", "scion,spare_thing", "scion,scion", "scion_nowhere", "SCION", "Scion", "scio", "scion*", "*",
		"unit0", "gpt", "scion,scion_two", "scion_two,scion", "scion_boot3", "scion_6789012345678901234567890123456789",
	};

	make_units();
	for (size_t i = 0; i < sizeof(right) / sizeof(right[0]); i++) {
		const char *why = arm(&g, right[i]);

		CHECK(why == NULL && g.armed && g.lun == 0 && g.allowed_count == (strchr(right[i], ',') ? 2u : 1u), "%s: %s", right[i], why);
	}
	for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++) {
		const char *why = arm(&g, wrong[i]);

		CHECK(why != NULL && !g.armed && g.allowed_count == 0, "\"%s\" armed the guard", wrong[i]);
		CHECK(ufs_guard_write_rule(&g, 0, 10240, 1) == UFS_GUARD_DEFAULT_DENY, "\"%s\" refused, and a write passes", wrong[i]);
	}
	{
		const char *why = arm(&g, "userdata");

		CHECK(why != NULL && strstr(why, "never written") != NULL, "userdata refused for being on the list: %s", why);
	}
	/* the unit is not one to write */
	CHECK(arm(&g, "scion_two") == NULL && g.lun == 1, "a partition of unit 1");
	CHECK(ufs_guard_write_rule(&g, 1, 100, 50) == UFS_GUARD_PASS && ufs_guard_write_rule(&g, 0, 100, 50) == UFS_GUARD_OTHER_UNIT &&
	    ufs_guard_write_rule(&g, 2, 100, 50) == UFS_GUARD_OTHER_UNIT, "the units on both sides of the one written");
	units[1].boot_lun_id = 2;
	CHECK(arm(&g, "scion_two") != NULL, "a boot unit");
	units[1].boot_lun_id = 0;
	units[1].write_protect = 1;
	CHECK(arm(&g, "scion_two") != NULL, "a write-protected unit");
	units[1].write_protect = 0;
	units[1].block_size = 512;
	CHECK(arm(&g, "scion_two") != NULL, "a unit of 512-byte blocks");
	units[1].block_size = 4096;
	units[1].table = NULL;
	CHECK(arm(&g, "scion_two") != NULL, "a unit whose tables are not right");
	units[1].table = &lun1;
	units[1].present = false;
	CHECK(arm(&g, "scion_two") != NULL, "a unit that is not there");
	units[1].present = true;
	/* a name twice, on one unit or on two, in the same letters or not */
	strcpy(lun1.entry[0].name, "scion");
	CHECK(arm(&g, "scion") != NULL, "a name on two units");
	strcpy(lun1.entry[0].name, "ScIoN");
	CHECK(arm(&g, "scion") != NULL, "a name on two units but for case");
	strcpy(lun1.entry[0].name, "scion_two");
	/* a table whose partitions lie over each other can not get here; if it did, the fence is found */
	{
		struct ufs_guard_range was = lun0.entry[9];

		lun0.entry[9].first = 14000;            /* userdata, into scion */
		CHECK(arm(&g, "scion") != NULL && !g.armed, "userdata over the allowed partition");
		lun0.entry[9] = was;
		was = lun0.entry[7];
		lun0.entry[7].first = 2;
		CHECK(arm(&g, "scion") != NULL && !g.armed, "the allowed partition over the table");
		lun0.entry[7] = was;
	}
	/* more than there is room for */
	for (int i = 0; i < 5; i++) {
		snprintf(lun1.entry[i].name, UFS_GUARD_NAME, "scion_n%d", i);
		lun1.entry[i].first = 100 + 10 * (uint64_t)i;
		lun1.entry[i].blocks = 10;
	}
	lun1.count = 5;
	CHECK(arm(&g, "scion_n0,scion_n1,scion_n2,scion_n3") == NULL && g.allowed_count == 4, "four partitions");
	CHECK(arm(&g, "scion_n0,scion_n1,scion_n2,scion_n3,scion_n4") != NULL && !g.armed, "five partitions");
	/* once, and not while read only or stopped */
	{
		char about[UFS_GUARD_NAME];

		make_units();
		CHECK(arm(&g, "scion") == NULL, "armed");
		CHECK(ufs_guard_arm(&g, "scion_data", units, about) != NULL && g.allowed_count == 1 && g.armed &&
		    strcmp(g.allowed[0].name, "scion") == 0, "armed twice");
		memset(&g, 0, sizeof(g));
		CHECK(ufs_guard_arm(&g, "scion", units, about) != NULL && !g.armed, "without a device's list");
		g.device = &ufs_guard_frankel;
		g.read_only = true;
		CHECK(ufs_guard_arm(&g, "scion", units, about) != NULL && !g.armed, "while read only");
		g.read_only = false;
		g.stopped = true;
		CHECK(ufs_guard_arm(&g, "scion", units, about) != NULL && !g.armed, "after it was stopped");
	}
}

/* ---- writes ---- */

/* the rule worked out block by block, another way than the guard's */
static bool
may_write(const char *const *names, size_t n, uint64_t lba, uint64_t blocks)
{
	const struct part *in = NULL;

	for (size_t i = 0; i < PHONE_PARTS; i++) {
		if (lba >= phone[i].first && lba < phone[i].first + phone[i].blocks) {
			in = &phone[i];
		}
	}
	if (in == NULL || blocks == 0 || (unsigned __int128)lba + blocks > in->first + in->blocks) {
		return false;
	}
	for (size_t i = 0; i < n; i++) {
		if (strcmp(names[i], in->name) == 0) {
			return true;
		}
	}
	return false;
}

static void
command(uint8_t *u, uint8_t type, uint8_t lun, uint8_t op, uint64_t lba, uint32_t blocks)
{
	memset(u, 0, 32);
	u[0] = type;
	u[2] = lun;
	u[16] = op;
	if (op == 0x2a || op == 0x28) {
		for (int i = 0; i < 4; i++) {
			u[18 + i] = (uint8_t)(lba >> (24 - 8 * i));
		}
		u[23] = (uint8_t)(blocks >> 8);
		u[24] = (uint8_t)blocks;
	} else if (op == 0x8a || op == 0x88) {
		for (int i = 0; i < 8; i++) {
			u[18 + i] = (uint8_t)(lba >> (56 - 8 * i));
		}
		for (int i = 0; i < 4; i++) {
			u[26 + i] = (uint8_t)(blocks >> (24 - 8 * i));
		}
	}
}

static void
test_writes(void)
{
	static struct ufs_guard g;
	static const char *const both[] = { "scion", "scion_data" };
	static const uint32_t lengths[] = { 0, 1, 2, 255, 256, 1024, 2048, 4096, 4097, 65535, 65536, 65537, UINT32_MAX };
	uint8_t u[32];

	make_units();
	for (int two = 0; two <= 1; two++) {
		CHECK(arm(&g, two ? "scion,scion_data" : "scion") == NULL, "armed");
		for (size_t p = 0; p <= PHONE_PARTS + 1; p++) {
			uint64_t edge[2] = { p < PHONE_PARTS ? phone[p].first : p == PHONE_PARTS ? FIRST : 0,
				p < PHONE_PARTS ? phone[p].first + phone[p].blocks : p == PHONE_PARTS ? LAST + 1 : UNIT_BLOCKS };

			for (int k = 0; k < 2; k++) {
				for (int off = -5; off <= 5; off++) {
					uint64_t lba = edge[k] + (uint64_t)(int64_t)off;

					for (size_t l = 0; l < sizeof(lengths) / sizeof(lengths[0]); l++) {
						bool want = may_write(both, two ? 2 : 1, lba, lengths[l]);
						enum ufs_guard_rule got;

						command(u, 1, 0, 0x8a, lba, lengths[l]);
						got = ufs_guard_command(&g, u, false);
						CHECK((got == UFS_GUARD_PASS) == want, "WRITE(16) of %u at %llu: %s", lengths[l],
						    (unsigned long long)lba, ufs_guard_rule_name(got));
						if (lba <= UINT32_MAX && lengths[l] <= 0xffff) {
							command(u, 1, 0, 0x2a, lba, lengths[l]);
							CHECK(ufs_guard_command(&g, u, false) == got, "WRITE(10) and (16) differ");
						}
						command(u, 1, 1, 0x8a, lba, lengths[l]);
						CHECK(ufs_guard_command(&g, u, false) == UFS_GUARD_OTHER_UNIT, "unit 1");
					}
				}
			}
		}
	}
	command(u, 1, 0, 0x8a, (1ull << 32) + 10240, 1);
	CHECK(ufs_guard_command(&g, u, false) == UFS_GUARD_TABLE, "WRITE(16): all 64 bits of the block count");
	/* which rule: the strongest */
	CHECK(ufs_guard_write_rule(&g, 0, 0, 1) == UFS_GUARD_TABLE, "the MBR");
	CHECK(ufs_guard_write_rule(&g, 0, 1, 1) == UFS_GUARD_TABLE, "the primary header");
	CHECK(ufs_guard_write_rule(&g, 0, FIRST - 1, 1) == UFS_GUARD_TABLE, "the primary table's last block");
	CHECK(ufs_guard_write_rule(&g, 0, LAST + 1, 1) == UFS_GUARD_TABLE, "the backup table");
	CHECK(ufs_guard_write_rule(&g, 0, UNIT_BLOCKS - 1, 1) == UFS_GUARD_TABLE, "the backup header");
	CHECK(ufs_guard_write_rule(&g, 0, LAST, 2) == UFS_GUARD_TABLE, "into the backup table");
	CHECK(ufs_guard_write_rule(&g, 0, 15360, 1) == UFS_GUARD_DENIED, "userdata");
	CHECK(ufs_guard_write_rule(&g, 0, 14335, 2) == UFS_GUARD_DENIED, "scion's last block and metadata's first");
	CHECK(ufs_guard_write_rule(&g, 0, 10239, 2) == UFS_GUARD_DENIED, "super's last block and scion's first");
	CHECK(ufs_guard_write_rule(&g, 0, 25600, 1) == UFS_GUARD_OUTSIDE, "a partition nobody named");
	CHECK(ufs_guard_write_rule(&g, 0, 29000, 1) == UFS_GUARD_OUTSIDE, "between the partitions");
	CHECK(ufs_guard_write_rule(&g, 0, 10240, 0) == UFS_GUARD_OUTSIDE, "no blocks");
	/* the denied partitions are fences of their own: with the allowed range widened over them, still refused */
	g.allowed[0].first = 0;
	g.allowed[0].blocks = UINT64_MAX;
	for (size_t p = 0; p < PHONE_PARTS; p++) {
		if (ufs_guard_never(&ufs_guard_frankel, phone[p].name)) {
			CHECK(ufs_guard_write_rule(&g, 0, phone[p].first, 1) == UFS_GUARD_DENIED &&
			    ufs_guard_write_rule(&g, 0, phone[p].first + phone[p].blocks - 1, 1) == UFS_GUARD_DENIED, "%s", phone[p].name);
		}
	}
	CHECK(ufs_guard_write_rule(&g, 0, 1, 1) == UFS_GUARD_TABLE && ufs_guard_write_rule(&g, 0, UINT64_MAX, 1) == UFS_GUARD_TABLE,
	    "the tables, with the allowed range over them");

	/* where a sum would wrap */
	CHECK(arm(&g, "scion") == NULL, "armed");
	g.usable_last = UINT64_MAX;
	g.denied_count = 1;
	g.denied[0].first = UINT64_MAX - 9;
	g.denied[0].blocks = 10;
	g.allowed[0].first = UINT64_MAX - 99;
	g.allowed[0].blocks = 90;
	CHECK(ufs_guard_write_rule(&g, 0, UINT64_MAX - 99, 90) == UFS_GUARD_PASS, "the allowed blocks at the top");
	CHECK(ufs_guard_write_rule(&g, 0, UINT64_MAX - 10, 2) == UFS_GUARD_DENIED, "into the denied blocks at the top");
	CHECK(ufs_guard_write_rule(&g, 0, UINT64_MAX - 10, UINT64_MAX) != UFS_GUARD_PASS, "a length that wraps");
	CHECK(ufs_guard_write_rule(&g, 0, 10240, UINT64_MAX - 10240 - 99 + 50) != UFS_GUARD_PASS, "up to the allowed blocks");
	CHECK(!ufs_guard_inside(5, UINT64_MAX, 5, 10) && !ufs_guard_inside(4, 1, 5, 10) && ufs_guard_inside(14, 1, 5, 10) &&
	    !ufs_guard_inside(15, 1, 5, 10) && !ufs_guard_inside(14, 2, 5, 10), "inside");
	CHECK(ufs_guard_meets(4, 2, 5, 1) && !ufs_guard_meets(4, 1, 5, 1) && !ufs_guard_meets(6, 1, 5, 1) && ufs_guard_meets(0, UINT64_MAX, 5, 1) &&
	    !ufs_guard_meets(5, 0, 5, 1) && !ufs_guard_meets(5, 1, 5, 0), "meets");

	/* the commands: every operation on every unit */
	static const uint8_t reads[] = { 0x00, 0x03, 0x12, 0x25, 0x28, 0x88, 0x9e };
	CHECK(arm(&g, "scion") == NULL, "armed");
	for (unsigned op = 0; op < 256; op++) {
		bool reader = memchr(reads, (int)op, sizeof(reads)) != NULL;

		for (unsigned lun = 0; lun < 256; lun++) {
			enum ufs_guard_rule got, want;

			command(u, 1, (uint8_t)lun, (uint8_t)op, 10240, 1);
			got = ufs_guard_command(&g, u, false);
			want = reader ? UFS_GUARD_PASS : op != 0x2a && op != 0x8a && op != 0x35 ? UFS_GUARD_NEVER_SENT :
			    lun >= 0x80 ? UFS_GUARD_WELL_KNOWN : lun != 0 ? UFS_GUARD_OTHER_UNIT : UFS_GUARD_PASS;
			CHECK(got == want, "operation %02x of unit %02x: %s", op, lun, ufs_guard_rule_name(got));
		}
	}
	for (unsigned type = 0; type < 0x40; type++) {
		if (type != 0 && type != 1 && type != 0x16) {
			command(u, (uint8_t)type, 0, 0x28, 0, 1);
			CHECK(ufs_guard_command(&g, u, false) == UFS_GUARD_NEVER_SENT, "transaction type %02x", type);
		}
	}
	for (unsigned fn = 0; fn < 256; fn++) {
		command(u, 0x16, 0, 0, 0, 0);
		u[5] = (uint8_t)fn;
		CHECK((ufs_guard_command(&g, u, false) == UFS_GUARD_PASS) == (fn == 1), "query function %02x", fn);
	}
	/* RPMB's two security protocol commands: of no other unit, and only while its unit is read */
	for (int out = 0; out <= 1; out++) {
		uint8_t op = (uint8_t)(out ? 0xb5 : 0xa2);

		command(u, 1, 0xc4, op, 0, 0);
		CHECK(ufs_guard_command(&g, u, true) == UFS_GUARD_NEVER_SENT, "RPMB's %02x, another protocol", op);
		u[17] = 0xec;
		CHECK(ufs_guard_command(&g, u, false) == UFS_GUARD_NEVER_SENT, "RPMB's %02x, not while its unit is read", op);
		CHECK(ufs_guard_command(&g, u, true) == UFS_GUARD_PASS, "RPMB's %02x, while its unit is read", op);
		for (unsigned lun = 0; lun < 256; lun++) {
			if (lun == 0xc4) {
				continue;
			}
			command(u, 1, (uint8_t)lun, op, 0, 0);
			u[17] = 0xec;
			CHECK(ufs_guard_command(&g, u, true) == UFS_GUARD_NEVER_SENT, "%02x of unit %02x, while RPMB is read", op, lun);
		}
	}
	/* stopped: no write, and the cache may still be flushed; read only and unarmed: neither */
	g.stopped = true;
	CHECK(ufs_guard_write_rule(&g, 0, 10240, 1) == UFS_GUARD_STOPPED, "a write, stopped");
	CHECK(ufs_guard_write_rule(&g, 0, 15360, 1) == UFS_GUARD_DENIED, "userdata, stopped");
	command(u, 1, 0, 0x35, 0, 0);
	CHECK(ufs_guard_command(&g, u, false) == UFS_GUARD_PASS, "a flush, stopped");
	g.read_only = true;
	CHECK(ufs_guard_write_rule(&g, 0, 10240, 1) == UFS_GUARD_READ_ONLY && ufs_guard_command(&g, u, false) == UFS_GUARD_READ_ONLY, "read only");
	memset(&g, 0, sizeof(g));
	g.device = &ufs_guard_frankel;
	CHECK(ufs_guard_write_rule(&g, 0, 10240, 1) == UFS_GUARD_DEFAULT_DENY && ufs_guard_command(&g, u, false) == UFS_GUARD_DEFAULT_DENY, "unarmed");
	command(u, 1, 0xd0, 0x1b, 0, 0);
	CHECK(ufs_guard_command(&g, u, false) == UFS_GUARD_PASS, "the device woken before anything is armed");
	CHECK(arm(&g, "scion") == NULL, "armed");
	g.armed = false;                                /* the list filled in, and not yet in force */
	CHECK(ufs_guard_write_rule(&g, 0, 10240, 1) == UFS_GUARD_DEFAULT_DENY, "a list that is not in force");
	g.allowed_count = 0;
	g.armed = true;                                 /* armed for nothing: still nothing */
	CHECK(ufs_guard_write_rule(&g, 0, 0, 1) == UFS_GUARD_DEFAULT_DENY, "armed for no partition");
}

/* ---- the table read again ---- */

static void
test_unchanged(void)
{
	static struct ufs_guard g;
	static struct ufs_guard_table t;

	make_units();
	CHECK(arm(&g, "scion,scion_data") == NULL, "armed");
	CHECK(ufs_guard_unchanged(&g, &lun0), "the same table");
	CHECK(!ufs_guard_unchanged(&g, NULL), "no table");
#define CHANGED(what, change) do { t = lun0; change; CHECK(!ufs_guard_unchanged(&g, &t), "changed, not seen: %s", what); } while (0)
	CHANGED("scion's place", t.entry[7].first++);
	CHANGED("scion's size", t.entry[7].blocks--);
	CHANGED("scion's name", t.entry[7].name[0] = 'S');
	CHANGED("scion twice", t.entry[11] = t.entry[7]);
	CHANGED("userdata's place", t.entry[9].first++);
	CHANGED("userdata's size", t.entry[9].blocks++);
	CHANGED("userdata gone", strcpy(t.entry[9].name, "spare"));
	CHANGED("the last denied one gone", t.count--);
	CHANGED("another denied one", strcpy(t.entry[11].name, "super2"));
	CHANGED("the first usable block", t.first++);
	CHANGED("the last usable block", t.last--);
	CHANGED("the unit's size", t.unit_blocks++);
}

int
main(void)
{
	test_names();
	test_tables();
	test_arming();
	test_writes();
	test_unchanged();
	printf("ufs-guard-test: %lu checks, %lu failed\n", checks, failures);
	return failures == 0 ? 0 : 1;
}
