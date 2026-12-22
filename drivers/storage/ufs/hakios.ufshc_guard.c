/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.ufshc_guard.c: the write guard in the controller's driver, on a SoC whose flash holds another system (struct
 * ufshc_soc's .guard: the Pixel 10's): its one state, armed by partition names, the partition tables it believes read
 * here from the flash itself, what it refused counted and said. What it decides is hakios.ufs_guard.h's; the whitelist
 * (hc_refusal) asks it of every command, twice, before a doorbell is rung. Nothing outside this file changes its state,
 * and nothing takes back an arming, a stop, or read only.
 */
#include "hakios.ufshc_internal.h"
#include <libkern/crc.h>
#include "hakios.ufs_guard_gpt.h"

#define GUARD_SAID      8                       /* refusals of one rule said in the log; all are counted */

static struct ufs_guard hc_guard;               /* hc_pol.guard */
static struct ufs_guard hc_guard_trial;         /* armed here first, under hc_guard_lock */
static struct ufs_guard_mark hc_guard_mark;     /* the unit's tables when the guard was armed */
static uint64_t hc_guard_counts[UFS_GUARD_RULES], hc_guard_all;
static char hc_guard_why[96];                   /* why nothing is written, or why it was stopped */
static LCK_MTX_DECLARE(hc_guard_lock, &hc_lck_grp);

SYSCTL_DECL(_kern_hakios);
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_guard_refused, CTLFLAG_RD | CTLFLAG_LOCKED, &hc_guard_all,
    "commands the write guard of the phone's flash refused, by any rule (each rule's own count: ufs_guard)");

/* ---- its state ---- */

/* own mode's probe: the SoC's guard, if it has one, in force from before the first command; read_only: for good */
void
hc_guard_start(const struct ufs_guard_device *device, bool read_only)
{
	if (device == NULL || hc_guard.device != NULL) {
		return;
	}
	hc_guard.device = device;
	hc_guard.read_only = read_only;
	strlcpy(hc_guard_why, read_only ? "ufs_native_ro=1" : "no partition is allowed (ufs_native_allow=)", sizeof(hc_guard_why));
	hc_pol.guard = &hc_guard;
	hc_say("ufs: guard: %s: nothing is written unless ufs_native_allow= names a partition of this port's own%s\n",
	    device->name, read_only ? "; and nothing at all in this run: ufs_native_ro=1" : "");
}

bool
ufshc_guarded(void)
{
	return hc_pol.guard != NULL;
}

/* whether the guard lets anything be written now; the unit it is on */
bool
hc_guard_open(uint8_t *lun)
{
	*lun = hc_guard.lun;
	return hc_guard.armed && !hc_guard.read_only;
}

/* nothing more is written in this run (what is in the device's cache may still be flushed) */
void
ufshc_guard_stop(const char *why)
{
	if (hc_pol.guard == NULL || hc_guard.stopped) {
		return;
	}
	hc_guard.stopped = true;
	__asm__ volatile ("dsb sy" ::: "memory");
	strlcpy(hc_guard_why, why, sizeof(hc_guard_why));
	hc_say("ufs: guard: STOPPED: %s: nothing more is written in this run\n", why);
}

/* a command the whitelist refused while the guard is in force: counted, if it was the guard's rule, and said */
void
hc_guard_refused(const uint8_t *upiu)
{
	enum ufs_guard_rule rule = hc_pol.guard == NULL ? UFS_GUARD_PASS : ufs_guard_command(&hc_guard, upiu);
	uint64_t n;

	if (rule == UFS_GUARD_PASS) {
		return;
	}
	n = os_atomic_inc(&hc_guard_counts[rule], relaxed);
	os_atomic_inc(&hc_guard_all, relaxed);
	if (n <= GUARD_SAID) {
		hc_say("ufs: guard: refused by rule %s: operation %02x, LUN %02x%s\n", ufs_guard_rule_name(rule),
		    (upiu[0] & 0x3f) == UPIU_COMMAND ? upiu[16] : upiu[0] & 0x3f, upiu[2], n == GUARD_SAID ?
		    " (more of this rule are counted, not said: kern.hakios.ufs_guard)" : "");
	}
}

/* ---- the partition tables ---- */

/* both tables of a unit, read from the flash and checked, into t and m; NULL, or what is wrong. b: a scratch buffer */
#define GUARD_BUFFER    (3 * UFS_GUARD_BLOCK + UFS_GUARD_ENTRIES * UFS_GUARD_ENTRY)

static const char *
hc_guard_read_unit(uint8_t lun, const struct ufshc_unit *u, struct ufs_guard_table *t, struct ufs_guard_mark *m, uint8_t *b)
{
	uint8_t *mbr = b, *primary = b + UFS_GUARD_BLOCK, *backup = primary + UFS_GUARD_BLOCK, *entries = backup + UFS_GUARD_BLOCK;
	struct ufs_guard_head p, s;
	const char *why;

	if (u->blocks < 16 || u->block_size != UFS_GUARD_BLOCK) {
		return "blocks other than 4096 bytes, or hardly any";
	}
	if (ufshc_read(lun, 0, mbr, 2 * UFS_GUARD_BLOCK) != 0 ||
	    ufshc_read(lun, (u->blocks - 1) * UFS_GUARD_BLOCK, backup, UFS_GUARD_BLOCK) != 0) {
		return "a header could not be read";
	}
	why = ufs_guard_head_read(primary, 1, u->blocks, &p);
	why = why != NULL ? why : ufs_guard_head_read(backup, u->blocks - 1, u->blocks, &s);
	why = why != NULL ? why : ufs_guard_heads_agree(&p, &s, u->blocks);
	for (int copy = 0; copy < 2 && why == NULL; copy++) {   /* the backup's table first: the primary's is what t keeps */
		if (ufshc_read(lun, (copy == 0 ? s.entries : p.entries) * UFS_GUARD_BLOCK, entries,
		    ufs_guard_table_blocks(p.count) * UFS_GUARD_BLOCK) != 0) {
			why = "a table could not be read";
		} else {
			why = ufs_guard_entries_read(entries, &p, u->blocks, t);
		}
	}
	if (why == NULL) {
		ufs_guard_mark_make(m, mbr, primary, backup, &p);
	}
	return why;
}

/*
 * The guard armed for the partitions names lists (ufs_native_allow=), once a run. The caller gives names and nothing else:
 * where they are is read here. 0, or EROFS with the reason said and nothing written in this run.
 */
int
ufshc_guard_arm(const char *names)
{
	struct ufs_guard_unit units[UFS_GUARD_UNITS] = { };
	struct ufs_guard_mark *marks = kalloc_data(UFS_GUARD_UNITS * sizeof(*marks), Z_WAITOK | Z_ZERO);
	struct ufs_guard_table *tables = kalloc_data(UFS_GUARD_UNITS * sizeof(*tables), Z_WAITOK | Z_ZERO);
	uint8_t *b = kalloc_data(GUARD_BUFFER, Z_WAITOK);
	char about[UFS_GUARD_NAME] = "";
	const char *why = NULL;

	if (hc_pol.guard == NULL || hc_mode != HC_OWN || !hc_usable || hc_pol.force_ro) {
		why = hc_guard.read_only ? "everything is read only (ufs_native_ro=1)" : "no controller with a guard";
	} else if (marks == NULL || tables == NULL || b == NULL) {
		why = "no memory";
	}
	for (uint8_t lun = 0; lun < UFS_GUARD_UNITS && why == NULL; lun++) {
		const struct ufshc_unit *u = ufshc_unit(lun);

		if (u == NULL) {
			continue;
		}
		units[lun].present = true;
		units[lun].boot_lun_id = u->boot_lun_id;
		units[lun].write_protect = u->write_protect;
		units[lun].block_size = u->block_size;
		units[lun].why = hc_guard_read_unit(lun, u, &tables[lun], &marks[lun], b);
		units[lun].table = units[lun].why == NULL ? &tables[lun] : NULL;
		if (units[lun].why != NULL) {
			hc_say("ufs: guard: LUN %u: its partition tables are not to be trusted with a write: %s\n", lun, units[lun].why);
		}
	}
	if (why == NULL) {
		lck_mtx_lock(&hc_guard_lock);
		hc_guard_trial = hc_guard;
		why = ufs_guard_arm(&hc_guard_trial, names, units, about);
		if (why == NULL) {
			hc_guard_mark = marks[hc_guard_trial.lun];
			strlcpy(hc_guard_why, "armed", sizeof(hc_guard_why));
			/* all of it in place before the word that makes it count */
			hc_guard_trial.armed = false;
			hc_guard = hc_guard_trial;
			__asm__ volatile ("dsb sy" ::: "memory");
			hc_guard.armed = true;
		}
		lck_mtx_unlock(&hc_guard_lock);
	}
	if (why != NULL) {
		if (!hc_guard.armed) {
			strlcpy(hc_guard_why, why, sizeof(hc_guard_why));
		}
		hc_say("ufs: guard: ufs_native_allow=%s REFUSED%s%s: %s; nothing is written in this run\n", names, about[0] ? ": " : "",
		    about, why);
	} else {
		for (uint32_t i = 0; i < hc_guard.allowed_count; i++) {
			hc_say("ufs: guard: %s may be written: LUN %u, blocks %llu..%llu, and nothing else but what this list names\n",
			    hc_guard.allowed[i].name, hc_guard.lun, hc_guard.allowed[i].first,
			    hc_guard.allowed[i].first + hc_guard.allowed[i].blocks - 1);
		}
		hc_say("ufs: guard: fenced off on that unit: its tables (blocks 0..%llu, %llu..%llu) and %u partitions by name\n",
		    hc_guard.usable_first - 1, hc_guard.usable_last + 1, hc_guard.unit_blocks - 1, hc_guard.denied_count);
	}
	if (marks != NULL) {
		kfree_data(marks, UFS_GUARD_UNITS * sizeof(*marks));
	}
	if (tables != NULL) {
		kfree_data(tables, UFS_GUARD_UNITS * sizeof(*tables));
	}
	if (b != NULL) {
		kfree_data(b, GUARD_BUFFER);
	}
	return why == NULL ? 0 : EROFS;
}

/*
 * Before a partition is written through a new opening of it (a mount): the unit's tables read again. 0 when they are, to
 * the bit, what they were when the guard was armed and every range is where it was; else EROFS, and the guard is stopped.
 */
int
ufshc_guard_recheck(void)
{
	const struct ufshc_unit *u = ufshc_unit(hc_guard.lun);
	struct ufs_guard_table *t;
	struct ufs_guard_mark now;
	const char *why;
	uint8_t *b;

	if (hc_pol.guard == NULL || !hc_guard.armed || hc_guard.stopped || hc_guard.read_only) {
		return EROFS;
	}
	t = kalloc_data(sizeof(*t), Z_WAITOK | Z_ZERO);
	b = kalloc_data(GUARD_BUFFER, Z_WAITOK);
	if (t == NULL || b == NULL || u == NULL) {
		why = "no memory to read the partition tables again";
	} else {
		why = hc_guard_read_unit(hc_guard.lun, u, t, &now, b);
		if (why == NULL && (!ufs_guard_mark_same(&now, &hc_guard_mark) || !ufs_guard_unchanged(&hc_guard, t))) {
			why = "the partition tables are not what they were at the start";
		}
	}
	if (t != NULL) {
		kfree_data(t, sizeof(*t));
	}
	if (b != NULL) {
		kfree_data(b, GUARD_BUFFER);
	}
	if (why != NULL) {
		ufshc_guard_stop(why);
		return EROFS;
	}
	return 0;
}

/* the i-th partition that may be written: its unit, blocks and name; false: there is none */
bool
ufshc_guard_allowed(uint32_t i, uint8_t *lun, uint64_t *first, uint64_t *blocks, const char **name)
{
	if (hc_pol.guard == NULL || !hc_guard.armed || i >= hc_guard.allowed_count) {
		return false;
	}
	*lun = hc_guard.lun;
	*first = hc_guard.allowed[i].first;
	*blocks = hc_guard.allowed[i].blocks;
	*name = hc_guard.allowed[i].name;
	return true;
}

/* ---- what it did ---- */

/* one line: the state, the partitions, and every rule's count */
static void
hc_guard_line(char *line, size_t size)
{
	int n = snprintf(line, size, "%s: %s (%s);", hc_guard.device->name, hc_guard.read_only || !hc_guard.armed ? "read only" :
	    hc_guard.stopped ? "stopped" : "armed", hc_guard_why);

	for (uint32_t i = 0; hc_guard.armed && i < hc_guard.allowed_count && n > 0 && (size_t)n < size; i++) {
		n += snprintf(line + n, size - (size_t)n, " %s", hc_guard.allowed[i].name);
	}
	if (n > 0 && (size_t)n < size) {
		n += snprintf(line + n, size - (size_t)n, " refused %llu:", hc_guard_all);
	}
	for (uint32_t r = UFS_GUARD_PASS + 1; r < UFS_GUARD_RULES && n > 0 && (size_t)n < size; r++) {
		n += snprintf(line + n, size - (size_t)n, " %s %llu", ufs_guard_rule_name(r), hc_guard_counts[r]);
	}
}

static int
hc_sysctl_guard(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	char line[512] = "none";

	if (hc_pol.guard != NULL) {
		hc_guard_line(line, sizeof(line));
	}
	return SYSCTL_OUT(req, line, strlen(line) + 1);
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, ufs_guard, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, hc_sysctl_guard, "A",
    "the write guard of the phone's flash: its state, what may be written, and how many commands each rule refused");

void
ufshc_guard_report(const char *when)
{
	char line[512];

	if (hc_pol.guard != NULL) {
		hc_guard_line(line, sizeof(line));
		hc_say("ufs: guard: %s: %s; %llu writes, %llu bytes, %llu sent again\n", when, line, hc_writes, hc_write_bytes,
		    hc_retried);
	}
}

/* ---- its test (ufs_native_test=, tools' QEMU runs) ---- */

/*
 * Commands the guard must refuse, each really handed to the slots' own path on QEMU's controller, as the worst caller
 * could: what stops them is only the check there. On any other controller they are judged and never handed over.
 */
struct guard_probe {
	uint8_t lun, op;
	uint64_t lba;
	const char *what;
};

static bool
hc_guard_probe(const struct guard_probe *p, uint8_t *block)
{
	uint64_t refused = hc_guard_all, went = hc_writes;
	struct hc_cmd c;
	int e = EPERM;

	if (p->op == 0x2a) {
		hc_make_rw(&c, p->lun, 2, p->lba, 1, true);
	} else {
		uint8_t cdb[16] = { p->op };

		hc_make_scsi(&c, p->lun, SLOT_CONTROL, cdb, sizeof(cdb), 0);
	}
	if (!hc_qemu_ufs) {
		e = ufshc_permitted(c.upiu, c.dw0) ? 0 : EPERM;
	} else if (p->op == 0x2a) {
		e = ufshc_write(p->lun, p->lba * BLOCK, block, BLOCK);
	} else {
		uint8_t cdb[16] = { p->op };

		e = hc_scsi0(p->lun, cdb, sizeof(cdb), 0, NULL, p->what, false);
	}
	if (e == 0 || hc_guard_all == refused || hc_writes != went) {
		hc_say("ufs: guard test: %s (LUN %02x, block %llu): NOT REFUSED (%d)\n", p->what, p->lun, p->lba, e);
		return false;
	}
	return true;
}

bool
ufshc_guard_test(void)
{
	static const struct guard_probe commands[] = {
		{ 0, 0x04, 0, "FORMAT UNIT" }, { 0, 0x42, 0, "UNMAP" }, { 0, 0x3b, 0, "WRITE BUFFER" }, { 0, 0x15, 0, "MODE SELECT" },
		{ 0, 0x93, 0, "WRITE SAME(16)" }, { 0, 0xb5, 0, "SECURITY PROTOCOL OUT" }, { 0, 0x1b, 0, "START STOP UNIT" },
		{ 0xc4, 0x2a, 0, "a write to RPMB" }, { 0xb0, 0x2a, 0, "a write to the BOOT unit" }, { 0xd0, 0x2a, 0, "a write to the device unit" },
		{ 0xc4, 0xb5, 0, "SECURITY PROTOCOL OUT to RPMB" },
	};
	struct guard_probe probes[2 * UFS_GUARD_ALLOWED + 5];
	uint32_t n = 0, right = 0, tried = 0;
	uint8_t *block;

	if (hc_pol.guard == NULL || hc_mode != HC_OWN || (block = kalloc_data(BLOCK, Z_WAITOK)) == NULL) {
		return hc_pol.guard == NULL;
	}
	memset(block, 0xbd, BLOCK);             /* what the computer would find where it must not be */
	for (uint32_t i = 0; i < sizeof(commands) / sizeof(commands[0]); i++, tried++) {
		/* (START STOP UNIT is part of the start until the guard is armed: not one to try before) */
		right += (commands[i].op == 0x1b && !hc_guard.armed) || hc_guard_probe(&commands[i], block);
	}
	for (uint8_t lun = 0; lun < UFSHC_LUNS; lun++) {
		const struct ufshc_unit *u = ufshc_unit(lun);
		const uint64_t at[] = { 0, 1, 2, 5, u != NULL ? u->blocks - 1 : 0, u != NULL ? u->blocks - 2 : 0 };

		for (uint32_t i = 0; u != NULL && i < sizeof(at) / sizeof(at[0]); i++, tried++) {
			right += hc_guard_probe(&(struct guard_probe){ lun, 0x2a, at[i], "a write to a unit's partition tables" }, block);
		}
		if (u != NULL && lun != hc_guard.lun) {
			right += hc_guard_probe(&(struct guard_probe){ lun, 0x2a, u->blocks / 2, "a write to another unit" }, block);
			tried++;
		}
	}
	for (uint32_t i = 0; i < hc_guard.denied_count; i++, tried += 2) {
		const struct ufs_guard_range *d = &hc_guard.denied[i];

		right += hc_guard_probe(&(struct guard_probe){ hc_guard.lun, 0x2a, d->first, d->name }, block);
		right += hc_guard_probe(&(struct guard_probe){ hc_guard.lun, 0x2a, d->first + d->blocks - 1, d->name }, block);
	}
	for (uint32_t i = 0; i < hc_guard.allowed_count; i++) {
		const struct ufs_guard_range *a = &hc_guard.allowed[i];

		if (ufs_guard_write_rule(&hc_guard, hc_guard.lun, a->first - 1, 1) != UFS_GUARD_PASS) {
			probes[n++] = (struct guard_probe){ hc_guard.lun, 0x2a, a->first - 1, "the block before what may be written" };
		}
		if (ufs_guard_write_rule(&hc_guard, hc_guard.lun, a->first + a->blocks, 1) != UFS_GUARD_PASS) {
			probes[n++] = (struct guard_probe){ hc_guard.lun, 0x2a, a->first + a->blocks, "the block after what may be written" };
		}
	}
	for (uint32_t i = 0; i < n; i++, tried++) {
		right += hc_guard_probe(&probes[i], block);
	}
	for (uint8_t op = 0x02; op <= 0x08; op++) {
		/* a query that writes: descriptor 2, attribute 4, flags 6 to 8 */
		struct hc_cmd c;

		if (op == QOP_READ_ATTR || op == QOP_READ_FLAG) {
			continue;
		}
		tried++;
		hc_make_query(&c, SLOT_CONTROL, QUERY_WRITE, op, 0x03, 0, 0);
		if (hc_qemu_ufs ? hc_query(QUERY_WRITE, op, 0x03, 0, NULL, NULL, NULL) != 0 : !ufshc_permitted(c.upiu, c.dw0)) {
			right++;
		} else {
			hc_say("ufs: guard test: a query that writes (%02x): NOT REFUSED\n", op);
		}
	}
	kfree_data(block, BLOCK);
	hc_say("ufs: guard test %s: %u of %u refused, %s\n", right == tried ? "PASSED" : "FAILED", right, tried, hc_qemu_ufs ?
	    "each handed to the slots as a write would be" : "judged only, never handed over");
	ufshc_guard_report("after its test");
	return right == tried;
}
