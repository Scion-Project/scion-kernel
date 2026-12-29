/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.ufs_guard.h: the write guard of a phone whose flash holds another system: what may be written, in plain C with
 * no kernel headers, so that tools/ufs_guard_test.c checks it on a computer (tools/ufs-guard-test.sh). The controller's
 * driver asks it of every command, below everything that could ask for a write (hc_refusal, hakios.ufshc_upiu.h), and only
 * hakios.ufshc_guard.c changes its state.
 *
 *   default deny   a guard nothing armed lets no write through. It is armed by partition NAMES (never block numbers), and
 *                  the blocks come from the unit's own partition table, both copies checked (hakios.ufs_guard_gpt.h).
 *   deny wins      a name on the device's list (struct ufs_guard_device) is never written, whoever allows it, and one
 *                  name that may not be written refuses the whole list of them. So does a name the device's list of
 *                  the port's own names does not have: an Android partition the deny list forgot is still refused.
 *   the ranges     a write lies wholly inside ONE allowed partition of ONE general-purpose unit, and touches neither the
 *                  partition tables (from block 0 to the first usable block, and from the last usable one to the unit's
 *                  end) nor any denied partition, each looked at again for every write.
 *   the commands   WRITE(10), WRITE(16) and SYNCHRONIZE CACHE(10) are the only commands that change anything and are ever
 *                  sent once armed; reads are not this guard's to judge.
 *   stopped        a guard once stopped (the table changed, the device says write protected) stays stopped.
 */
#ifndef _HAKIOS_UFS_GUARD_H_
#define _HAKIOS_UFS_GUARD_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define UFS_GUARD_UNITS         8               /* the general-purpose logical units, 0-7 */
#define UFS_GUARD_RPMB_UNIT     0xc4            /* the RPMB well-known unit, which is read and never written */
#define UFS_GUARD_NAME          40              /* a GPT name: 36 characters, and what C needs */
#define UFS_GUARD_ALLOWED       4               /* partitions one run may write */
#define UFS_GUARD_ENTRIES       256             /* partitions of one unit's table */

/* why a write (or a command that changes something) is refused: counted by these (ufs_guard_rule_name) */
enum ufs_guard_rule {
	UFS_GUARD_PASS = 0,
	UFS_GUARD_DEFAULT_DENY,                 /* nothing is allowed in this run */
	UFS_GUARD_READ_ONLY,                    /* ufs_native_ro=1 */
	UFS_GUARD_STOPPED,                      /* armed, and stopped since */
	UFS_GUARD_NEVER_SENT,                   /* a command that is never sent: FORMAT UNIT, UNMAP, WRITE BUFFER, a query that writes ... */
	UFS_GUARD_WELL_KNOWN,                   /* a well-known unit: RPMB, boot, device, REPORT LUNS */
	UFS_GUARD_OTHER_UNIT,                   /* a general unit other than the allowed partitions' */
	UFS_GUARD_TABLE,                        /* a partition table's blocks, primary or backup, or the protective MBR */
	UFS_GUARD_DENIED,                       /* a partition on the device's never-written list */
	UFS_GUARD_OUTSIDE,                      /* not wholly inside one allowed partition */
	UFS_GUARD_RULES
};

static inline const char *
ufs_guard_rule_name(uint32_t rule)
{
	static const char *const names[UFS_GUARD_RULES] = {
		"pass", "default-deny", "read-only", "stopped", "never-sent-command", "well-known-unit", "other-unit",
		"partition-table", "denied-partition", "outside-the-partition",
	};

	return rule < UFS_GUARD_RULES ? names[rule] : "?";
}

/* what a device never lets be written, and the only names a port's own partitions may have: hakios.ufs_guard_frankel.h */
struct ufs_guard_device {
	const char *name;
	const char *const *never;               /* patterns: '*' stands for any characters; a slot suffix (_a, _b) is no other name */
	uint32_t never_count;
	const char *const *own;                 /* patterns of the names that may be allowed at all */
	uint32_t own_count;
	bool slots_are_theirs;                  /* any name that ends in _a or _b is a slot of the other system's */
};

/* blocks [first, first + blocks) of the guard's unit */
struct ufs_guard_range {
	uint64_t first, blocks;
	char name[UFS_GUARD_NAME];
};

/* one partition of a unit's table, as hakios.ufs_guard_gpt.h read it */
struct ufs_guard_table {
	uint64_t unit_blocks;
	uint64_t first, last;                   /* the usable blocks: the tables are outside them */
	uint32_t count;
	struct ufs_guard_range entry[UFS_GUARD_ENTRIES];
};

/* a unit as the arming sees it: table NULL when its tables are not right (why says so) */
struct ufs_guard_unit {
	bool present;
	uint8_t boot_lun_id, write_protect;
	uint32_t block_size;
	const struct ufs_guard_table *table;
	const char *why;
};

struct ufs_guard {
	const struct ufs_guard_device *device;
	bool armed, stopped, read_only;
	uint8_t lun;                            /* the one unit written */
	uint64_t unit_blocks;
	uint64_t usable_first, usable_last;
	uint32_t allowed_count, denied_count;
	struct ufs_guard_range allowed[UFS_GUARD_ALLOWED];
	struct ufs_guard_range denied[UFS_GUARD_ENTRIES];
};

/* ---- names ---- */

static inline char
ufs_guard_lower(char c)
{
	return c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
}

/* name[0, n) against a pattern in which '*' stands for any characters, none among them; without case */
static inline bool
ufs_guard_glob(const char *name, size_t n, const char *pattern)
{
	size_t i = 0, p = 0, star = SIZE_MAX, mark = 0;

	while (i < n) {
		if (pattern[p] == '*') {
			star = p++;
			mark = i;
		} else if (pattern[p] != 0 && ufs_guard_lower(pattern[p]) == ufs_guard_lower(name[i])) {
			p++;
			i++;
		} else if (star != SIZE_MAX) {
			p = star + 1;
			i = ++mark;
		} else {
			return false;
		}
	}
	while (pattern[p] == '*') {
		p++;
	}
	return pattern[p] == 0;
}

/* the name ends in _a or _b */
static inline bool
ufs_guard_slotted(const char *name)
{
	size_t n = strlen(name);

	return n > 2 && name[n - 2] == '_' && (ufs_guard_lower(name[n - 1]) == 'a' || ufs_guard_lower(name[n - 1]) == 'b');
}

static inline bool
ufs_guard_listed(const char *const *list, uint32_t count, const char *name)
{
	size_t n = strlen(name);

	for (uint32_t i = 0; i < count; i++) {
		if (ufs_guard_glob(name, n, list[i]) || (ufs_guard_slotted(name) && ufs_guard_glob(name, n - 2, list[i]))) {
			return true;
		}
	}
	return false;
}

/* a partition of that name is never written, whatever is asked */
static inline bool
ufs_guard_never(const struct ufs_guard_device *d, const char *name)
{
	return name[0] == 0 || (d->slots_are_theirs && ufs_guard_slotted(name)) ||
	       ufs_guard_listed(d->never, d->never_count, name);
}

/* two names that are the same but for case */
static inline bool
ufs_guard_same_name(const char *a, const char *b)
{
	size_t i = 0;

	while (a[i] != 0 && ufs_guard_lower(a[i]) == ufs_guard_lower(b[i])) {
		i++;
	}
	return ufs_guard_lower(a[i]) == ufs_guard_lower(b[i]);
}

/* ---- ranges, without a sum that can wrap ---- */

/* [lba, lba + blocks) has a block in common with [first, first + count); no blocks: nothing in common */
static inline bool
ufs_guard_meets(uint64_t lba, uint64_t blocks, uint64_t first, uint64_t count)
{
	return blocks != 0 && count != 0 && (lba >= first ? lba - first < count : first - lba < blocks);
}

/* [lba, lba + blocks) lies wholly inside [first, first + count) */
static inline bool
ufs_guard_inside(uint64_t lba, uint64_t blocks, uint64_t first, uint64_t count)
{
	return blocks != 0 && lba >= first && lba - first < count && blocks <= count - (lba - first);
}

/* ---- the decisions ---- */

/* whether anything at all may be changed on unit lun now */
static inline enum ufs_guard_rule
ufs_guard_unit_rule(const struct ufs_guard *g, uint8_t lun)
{
	if (lun >= 0x80) {
		return UFS_GUARD_WELL_KNOWN;
	}
	if (g->read_only) {
		return UFS_GUARD_READ_ONLY;
	}
	if (!g->armed || g->allowed_count == 0) {
		return UFS_GUARD_DEFAULT_DENY;
	}
	return lun != g->lun ? UFS_GUARD_OTHER_UNIT : UFS_GUARD_PASS;
}

/* a write of [lba, lba + blocks) of unit lun: the strongest rule against it, or UFS_GUARD_PASS */
static inline enum ufs_guard_rule
ufs_guard_write_rule(const struct ufs_guard *g, uint8_t lun, uint64_t lba, uint64_t blocks)
{
	enum ufs_guard_rule rule = ufs_guard_unit_rule(g, lun);
	bool inside = false;

	if (rule != UFS_GUARD_PASS) {
		return rule;
	}
	if (blocks == 0) {
		return UFS_GUARD_OUTSIDE;
	}
	/* the tables: everything before the first usable block and after the last, to the end of any unit */
	if (lba < g->usable_first || lba > g->usable_last || blocks - 1 > g->usable_last - lba) {
		return UFS_GUARD_TABLE;
	}
	for (uint32_t i = 0; i < g->denied_count; i++) {
		if (ufs_guard_meets(lba, blocks, g->denied[i].first, g->denied[i].blocks)) {
			return UFS_GUARD_DENIED;
		}
	}
	for (uint32_t i = 0; i < g->allowed_count; i++) {
		inside |= ufs_guard_inside(lba, blocks, g->allowed[i].first, g->allowed[i].blocks);
	}
	if (!inside) {
		return UFS_GUARD_OUTSIDE;
	}
	return g->stopped ? UFS_GUARD_STOPPED : UFS_GUARD_PASS;
}

static inline uint64_t
ufs_guard_be(const uint8_t *p, uint32_t bytes)
{
	uint64_t v = 0;

	for (uint32_t i = 0; i < bytes; i++) {
		v = v << 8 | p[i];
	}
	return v;
}

/*
 * SECURITY PROTOCOL OUT and IN: the two commands the RPMB unit is read with. They pass the guard only of that unit
 * (0xc4), only while the whitelist's own-mode window has it being read (ufshc_rpmb_read(), whose caller is the secure
 * world), and only of Samsung's protocol 0xEC: neither changes anything, and the message itself is checked where it
 * would be placed (hc_place, hc_rpmb_refusal).
 */
static inline enum ufs_guard_rule
ufs_guard_security_protocol(uint8_t lun, const uint8_t *cdb, bool rpmb_read)
{
	if (rpmb_read && lun == UFS_GUARD_RPMB_UNIT && (cdb[0] == 0xb5 || cdb[0] == 0xa2) && cdb[1] == 0xec) {
		return UFS_GUARD_PASS;
	}
	return UFS_GUARD_NEVER_SENT;
}

/*
 * A command as it would go to the device: the 32 bytes of its UPIU. UFS_GUARD_PASS for one that changes nothing (whether
 * it may be sent is the whitelist's to say) and for a write or a cache flush the guard lets through; else the rule. A
 * stopped guard still lets the cache be flushed: that writes nothing that was not let through before. rpmb_read: the
 * whitelist's own-mode window (hc_policy.rpmb) while ufshc_rpmb_read() reads the RPMB unit -- the guard is const, the
 * window is not its state; only SECURITY PROTOCOL of that unit hinges on it, and only ever to read.
 */
static inline enum ufs_guard_rule
ufs_guard_command(const struct ufs_guard *g, const uint8_t *upiu, bool rpmb_read)
{
	const uint8_t *cdb = upiu + 16;
	uint8_t type = upiu[0] & 0x3f, lun = upiu[2];

	if (type == 0x00) {
		return UFS_GUARD_PASS;          /* NOP OUT */
	}
	if (type == 0x16) {                     /* QUERY REQUEST: function 1 reads, any other writes */
		/* (fDeviceInit is part of enabling a controller found off, before anything can be armed: hc_refusal's to judge) */
		return upiu[5] == 0x01 || !g->armed ? UFS_GUARD_PASS : UFS_GUARD_NEVER_SENT;
	}
	if (type != 0x01) {
		return UFS_GUARD_NEVER_SENT;    /* task management, data out, a vendor's */
	}
	switch (cdb[0]) {
	case 0x2a:                              /* WRITE(10) */
		return ufs_guard_write_rule(g, lun, ufs_guard_be(cdb + 2, 4), ufs_guard_be(cdb + 7, 2));
	case 0x8a:                              /* WRITE(16) */
		return ufs_guard_write_rule(g, lun, ufs_guard_be(cdb + 2, 8), ufs_guard_be(cdb + 10, 4));
	case 0x35:                              /* SYNCHRONIZE CACHE(10) */
		return ufs_guard_unit_rule(g, lun);
	case 0x1b:                              /* START STOP UNIT: waking the device at the start, before anything is armed */
		return g->armed ? UFS_GUARD_NEVER_SENT : UFS_GUARD_PASS;
	case 0x00:                              /* TEST UNIT READY */
	case 0x03:                              /* REQUEST SENSE */
	case 0x12:                              /* INQUIRY */
	case 0x25:                              /* READ CAPACITY(10) */
	case 0x28:                              /* READ(10) */
	case 0x88:                              /* READ(16) */
	case 0x9e:                              /* SERVICE ACTION IN(16) */
		return UFS_GUARD_PASS;
	case 0xb5:                              /* SECURITY PROTOCOL OUT */
	case 0xa2:                              /* SECURITY PROTOCOL IN: RPMB's read; see ufs_guard_security_protocol */
		return ufs_guard_security_protocol(lun, cdb, rpmb_read);
	default:
		return UFS_GUARD_NEVER_SENT;
	}
}

/* ---- arming ---- */

/* the next name of a list separated by commas into name; NULL at the end, "" (and *bad) for one that cannot be a name */
static inline const char *
ufs_guard_next_name(const char *list, char name[UFS_GUARD_NAME], bool *bad)
{
	size_t n = 0;

	while (list[n] != 0 && list[n] != ',') {
		char c = list[n];

		if (n >= UFS_GUARD_NAME - 4 || !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
		    c == '_' || c == '-' || c == '.')) {
			*bad = true;
			return NULL;
		}
		name[n] = c;
		n++;
	}
	name[n] = 0;
	if (n == 0) {
		*bad = true;
		return NULL;
	}
	return list[n] == ',' ? list + n + 1 : NULL;
}

/* one name found on the units and put into the guard; NULL, or why it may not be written */
static inline const char *
ufs_guard_allow_one(struct ufs_guard *g, const char *name, const struct ufs_guard_unit units[UFS_GUARD_UNITS])
{
	const struct ufs_guard_device *d = g->device;
	const struct ufs_guard_range *found = NULL;
	uint8_t lun = 0;

	if (ufs_guard_never(d, name)) {
		return "it is on the list of partitions that are never written";
	}
	if (!ufs_guard_listed(d->own, d->own_count, name)) {
		return "it is not a name this port gives its own partitions";
	}
	if (g->allowed_count == UFS_GUARD_ALLOWED) {
		return "too many partitions";
	}
	for (uint32_t i = 0; i < UFS_GUARD_UNITS; i++) {
		const struct ufs_guard_table *t = units[i].present ? units[i].table : NULL;

		for (uint32_t k = 0; t != NULL && k < t->count; k++) {
			if (!ufs_guard_same_name(t->entry[k].name, name)) {
				continue;
			}
			if (found != NULL) {
				return "two partitions have that name";
			}
			if (strcmp(t->entry[k].name, name) != 0) {
				return "a partition has that name in other letters (capitals)";
			}
			found = &t->entry[k];
			lun = (uint8_t)i;
		}
	}
	if (found == NULL) {
		return "there is no partition of that name on a unit whose tables are right";
	}
	if (units[lun].boot_lun_id != 0 || units[lun].write_protect != 0 || units[lun].block_size != 4096) {
		return "its logical unit is a boot unit, is write protected, or has blocks other than 4096 bytes";
	}
	if (g->allowed_count != 0 && lun != g->lun) {
		return "it is on another logical unit than the first one";
	}
	for (uint32_t i = 0; i < g->allowed_count; i++) {
		if (strcmp(g->allowed[i].name, name) == 0) {
			return "it is named twice";
		}
	}
	g->lun = lun;
	g->allowed[g->allowed_count++] = *found;
	return NULL;
}

/*
 * The guard armed for the partitions names lists (separated by commas), found on units; NULL, or why nothing at all may be
 * written, with the name it is about in about. One name refused refuses them all. g->device is set; the rest of g is
 * filled here, and armed last.
 */
static inline const char *
ufs_guard_arm(struct ufs_guard *g, const char *names, const struct ufs_guard_unit units[UFS_GUARD_UNITS],
    char about[UFS_GUARD_NAME])
{
	const struct ufs_guard_table *t;
	const char *why = NULL;
	bool bad = false;

	about[0] = 0;
	if (g->device == NULL || g->armed || g->stopped) {
		return "it was decided already";
	}
	if (g->read_only) {
		return "everything is read only (ufs_native_ro=1)";
	}
	g->allowed_count = g->denied_count = 0;
	for (const char *next = names; next != NULL && why == NULL;) {
		next = ufs_guard_next_name(next, about, &bad);
		why = bad ? "the list has something that is not a partition's name" : ufs_guard_allow_one(g, about, units);
	}
	if (why != NULL) {
		g->allowed_count = 0;
		return why;
	}
	/* every partition of the unit the device's list denies, as a fence of its own */
	t = units[g->lun].table;
	for (uint32_t i = 0; i < t->count; i++) {
		if (ufs_guard_never(g->device, t->entry[i].name)) {
			g->denied[g->denied_count++] = t->entry[i];
		}
	}
	g->unit_blocks = t->unit_blocks;
	g->usable_first = t->first;
	g->usable_last = t->last;
	/* and what was allowed looked at once more, as a write of all of it would be */
	g->armed = true;
	for (uint32_t i = 0; i < g->allowed_count; i++) {
		if (ufs_guard_write_rule(g, g->lun, g->allowed[i].first, g->allowed[i].blocks) != UFS_GUARD_PASS) {
			memcpy(about, g->allowed[i].name, UFS_GUARD_NAME);
			g->armed = false;
			g->allowed_count = 0;
			return "its blocks meet a partition table or a partition that is never written";
		}
	}
	return NULL;
}

/* the unit's table read again: the allowed and denied partitions are where they were when the guard was armed */
static inline bool
ufs_guard_unchanged(const struct ufs_guard *g, const struct ufs_guard_table *t)
{
	uint32_t denied = 0;

	if (t == NULL || t->unit_blocks != g->unit_blocks || t->first != g->usable_first || t->last != g->usable_last) {
		return false;
	}
	for (uint32_t i = 0; i < g->allowed_count; i++) {
		uint32_t same = 0;

		for (uint32_t k = 0; k < t->count; k++) {
			same += strcmp(t->entry[k].name, g->allowed[i].name) == 0 && t->entry[k].first == g->allowed[i].first &&
			    t->entry[k].blocks == g->allowed[i].blocks;
		}
		if (same != 1) {
			return false;
		}
	}
	for (uint32_t k = 0; k < t->count; k++) {
		if (!ufs_guard_never(g->device, t->entry[k].name)) {
			continue;
		}
		if (denied >= g->denied_count || g->denied[denied].first != t->entry[k].first ||
		    g->denied[denied].blocks != t->entry[k].blocks) {
			return false;
		}
		denied++;
	}
	return denied == g->denied_count;
}

#endif /* _HAKIOS_UFS_GUARD_H_ */
