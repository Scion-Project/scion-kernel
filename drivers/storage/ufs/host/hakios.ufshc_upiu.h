/*
 * The bytes of a UFS command and the one check every command passes before it reaches the flash, in plain C with no
 * kernel headers, so that tools/ufshc_upiu_test.c checks them on a computer (tools/ufshc-upiu-test.sh). Nothing in here
 * touches hardware, keeps state or says anything: hakios.ufshc.c includes it, builds its commands with it and asks
 * hc_refusal() of every one before it goes into a slot (ufshc_permitted), and says the reason when one is refused.
 *
 *   UTRD, UPIU    the request descriptor's first word (command type, data direction) and the UPIU's transaction
 *                 types, flags, well-known units and query functions, as JESD220 and JESD223 give them; BLOCK, the
 *                 logical block size of every unit this driver reads or writes
 *   the policy    struct hc_policy: what may be sent now -- the units reads may go to, own mode's control commands,
 *                 the one window writes may go into, and ufs=3's fences (read only, units never written, ranges of
 *                 blocks never written: struct hc_deny)
 *   the guard     policy.guard: on a phone whose flash holds another system (hakios.ufs_guard.h) every command that
 *                 changes anything is the guard's to let through, and no window of this policy opens anything beside it
 *   the check     hc_refusal(): NULL when a command may be sent, else why not; hc_protected(), the fences of a write
 *   the builders  hc_make_rw (READ or WRITE, (10) while it fits, (16) beyond), hc_make_scsi, hc_make_tur,
 *                 hc_make_query, and the big-endian helpers they and the check use
 *
 * Moved here unchanged from hakios.ufshc.c (its head says where each fact comes from); the code is that file's.
 */
#ifndef _HAKIOS_UFSHC_UPIU_H_
#define _HAKIOS_UFSHC_UPIU_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "hakios.ufshc.h"
#include "hakios.ufs_guard.h"
#include "hakios.ufs_encrypt.h"

/* the request descriptor's first word: command type, data direction */
#define UTRD_CT_MASK        0xf0000000u
#define UTRD_CT_UFS         (1u << 28)
#define UTRD_DD_MASK        (3u << 25)
#define UTRD_DD_NONE        (0u << 25)
#define UTRD_DD_OUT         (1u << 25)          /* host to device: own mode's window only */
#define UTRD_DD_IN          (2u << 25)
#define OCS_SUCCESS         0x0
#define OCS_INVALID         0xf

#define UPIU_NOP_OUT        0x00
#define UPIU_COMMAND        0x01
#define UPIU_QUERY          0x16
#define UPIU_NOP_IN         0x20
#define UPIU_RESPONSE       0x21
#define UPIU_QUERY_RSP      0x36
#define UPIU_FLAG_READ      0x40
#define UPIU_FLAG_WRITE     0x20
#define LUN_WELL_KNOWN      0x80
#define LUN_DEVICE          0xd0                /* the UFS device well-known unit */
#define LUN_RPMB            0xc4                /* the RPMB well-known unit */
#define RPMB_FRAME          512u                /* one RPMB message */
#define RPMB_FRAMES_MAX     64u
#define RPMB_ASK_COUNTER    0x0002u             /* a message's kind, its last two bytes: read the write counter */
#define RPMB_ASK_READ       0x0004u             /* read data. (1: program the key, 3: write data, 5: a write's result: never sent) */
#define QUERY_READ          0x01                /* query functions */
#define QUERY_WRITE         0x81
#define QOP_READ_DESC       0x01
#define QOP_READ_ATTR       0x03
#define QOP_READ_FLAG       0x05
#define QOP_SET_FLAG        0x06
#define QFLAG_DEVICE_INIT   0x01
#define QATTR_POWER_MODE    0x02
#define QDESC_UNIT          0x02
#define POWER_ACTIVE        0x11

#define BLOCK               4096u               /* the logical block size of every unit here */

struct hc_cmd {
	uint8_t upiu[32];
	uint32_t dw0;
	uint64_t unit;                          /* the data unit number, of a command that goes through a key slot; else 0 */
};

/* what may be sent now (hc_refusal) */
struct hc_policy {
	uint32_t read_luns;                     /* the general units reads may go to */
	bool control;                           /* own mode: NOP, query reads, START STOP UNIT (ACTIVE) to the device */
	bool rpmb;                              /* own mode, while ufshc_rpmb_read() asks: a read's message to RPMB, and its answer */
	bool device_init;                       /* own mode, enabling QEMU's controller: SET FLAG fDeviceInit */
	bool window;                            /* own mode: writes into [w_first, w_first + w_blocks) of w_lun */
	uint8_t w_lun;
	uint64_t w_first, w_blocks;
	/* Additional exception to a SoC's read-only policy: validated filevol extents only. */
	bool filevol_window;
	uint8_t filevol_lun;
	const struct hc_write_range *filevol_ranges;
	uint32_t filevol_range_count;
	/* A boot-argument or runtime fail-closed read-only latch cannot be bypassed. */
	bool force_ro;
	/*
	 * ufs=3 (hakios.ufs.c): checked on every write and SYNCHRONIZE CACHE after the window's own
	 * check, so that a window opened wrong can still not reach them. ro: SoC/default write refusal
	 * except for validated filevol extents; force_ro is an unconditional read-only latch.
	 * deny_luns: whole logical units never written (every unit but the one
	 * USERDATA is on: the others hold the boot loaders); deny: ranges of blocks never written,
	 * whatever the window says (LBA 0-5, both GPTs, EFS, RADIO, BOOT and the rest, by name).
	 */
	bool ro;
	uint32_t deny_luns;
	const struct hc_deny *deny;
	uint32_t ndeny;
	/*
	 * A SoC whose flash holds another system has a guard (struct ufshc_soc's .guard): it alone decides what may be
	 * written there, ro and the windows above are not asked, and every fence of this policy still holds. NULL: none.
	 */
	const struct ufs_guard *guard;
	const struct ufs_encrypt *encrypt;      /* the partitions read and written encrypted or not at all; NULL: nothing is */
};

/* a range of blocks no write may touch (ufshc_deny) */
struct hc_deny {
	uint8_t lun;
	uint64_t first, blocks;
	char what[40];                          /* "protected: EFS", said in every refusal */
};

static inline uint32_t
be32(const volatile uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static inline uint64_t
be64(const volatile uint8_t *p)
{
	return (uint64_t)be32(p) << 32 | be32(p + 4);
}

/*
 * ufs=3's second fence for a write (or SYNCHRONIZE CACHE, blocks 0): read only, a logical unit
 * never written, or any block of a range never written -- each refused with its name. Written
 * without sums that can wrap.
 */
static inline const char *
hc_protected(const struct hc_policy *p, uint8_t lun, uint64_t lba, uint64_t blocks)
{
	if (p->force_ro) {
		return "a write, and everything is read only (ufs_native_ro=1, or no write asked for)";
	}
	if (lun >= UFSHC_LUNS || (p->deny_luns & (1u << lun))) {
		return "a write to a logical unit that is never written (a boot unit, or not USERDATA's)";
	}
	for (uint32_t i = 0; i < p->ndeny; i++) {
		const struct hc_deny *d = &p->deny[i];

		if (d->lun != lun) {
			continue;
		}
		/* [lba, lba + blocks) and [first, first + blocks) meet; a write of no blocks still names its first */
		if (lba >= d->first ? lba - d->first < d->blocks : d->first - lba < (blocks == 0 ? 1 : blocks)) {
			return d->what;
		}
	}
	return NULL;
}

/* Require one command to fit wholly inside a single validated backing-file extent. */
static inline bool
hc_filevol_contains(const struct hc_policy *p, uint8_t lun, uint64_t lba, uint64_t blocks)
{
	uint32_t lo = 0, hi = p->filevol_range_count;

	if (!p->filevol_window || p->filevol_ranges == NULL || p->filevol_range_count == 0 || lun != p->filevol_lun ||
	    blocks == 0) {
		return false;
	}
	while (lo < hi) {
		uint32_t mid = lo + (hi - lo) / 2;
		if (p->filevol_ranges[mid].first <= lba) {
			lo = mid + 1;
		} else {
			hi = mid;
		}
	}
	if (lo == 0) {
		return false;
	}
	const struct hc_write_range *r = &p->filevol_ranges[lo - 1];
	return lba - r->first < r->blocks && blocks <= r->blocks - (lba - r->first);
}

/* a WRITE(10) or (16) that is not one plain write of whole blocks, forced to the medium or not: what is wrong with it */
static inline const char *
hc_write_shape(const uint8_t *upiu, uint32_t dd, uint64_t blocks)
{
	if (dd != UTRD_DD_OUT || (upiu[1] & UPIU_FLAG_WRITE) == 0 || (upiu[1] & UPIU_FLAG_READ)) {
		return "a write without data to the device";
	}
	if ((upiu[17] & ~0x08) != 0) {
		return "a write with options other than FUA";
	}
	return blocks == 0 || be32(upiu + 12) != blocks * BLOCK ? "a write whose length is not what the UPIU expects" : NULL;
}

/*
 * What an RPMB message asks. A read of RPMB also starts with a message to the unit, so the command alone does not tell a read
 * from a write: the message does. Only the two that change nothing pass.
 */
static inline const char *
hc_rpmb_refusal(const uint8_t *frame)
{
	uint32_t kind = (uint32_t)frame[RPMB_FRAME - 2] << 8 | frame[RPMB_FRAME - 1];

	return kind == RPMB_ASK_COUNTER || kind == RPMB_ASK_READ ? NULL : "an RPMB message other than a read's";
}

/* SECURITY PROTOCOL OUT and IN as Samsung's kernel sends them to RPMB (protocol 0xEC, 0x0001), and what a unit attention needs */
static inline const char *
hc_rpmb_command_refusal(const uint8_t *upiu, uint32_t dd)
{
	const uint8_t *cdb = upiu + 16;
	uint32_t expected = be32(upiu + 12), flags = upiu[1];

	switch (cdb[0]) {
	case 0xb5:
	case 0xa2:
		if (cdb[1] != 0xec || cdb[2] != 0 || cdb[3] != 1 || cdb[4] != 0 || cdb[5] != 0 || be32(cdb + 6) != expected ||
		    be32(cdb + 10) != 0 || cdb[14] != 0 || cdb[15] != 0) {
			return "not RPMB's security protocol";
		}
		if (cdb[0] == 0xb5) {
			return dd == UTRD_DD_OUT && flags == UPIU_FLAG_WRITE && expected == RPMB_FRAME ? NULL :
			       "a message to RPMB that is not one frame";
		}
		return dd == UTRD_DD_IN && flags == UPIU_FLAG_READ && expected != 0 && expected % RPMB_FRAME == 0 &&
		       expected <= RPMB_FRAMES_MAX * RPMB_FRAME ? NULL : "an answer from RPMB that is not whole frames";
	case 0x03:
		return dd == UTRD_DD_IN && flags == UPIU_FLAG_READ && expected == 18 && cdb[4] == 18 ? NULL : "REQUEST SENSE of another length";
	default:
		return "a command RPMB is not sent";
	}
}

static inline const char *
hc_refusal(const uint8_t *upiu, uint32_t dw0, const struct hc_policy *p, bool any_command_type)
{
	const uint8_t *cdb = upiu + 16;
	uint32_t dd = dw0 & UTRD_DD_MASK;
	uint64_t expected = be32(upiu + 12);
	uint8_t type = upiu[0] & 0x3f, flags = upiu[1], lun = upiu[2];

	if (p->guard != NULL) {
		enum ufs_guard_rule rule = ufs_guard_command(p->guard, upiu, p->rpmb);

		if (rule != UFS_GUARD_PASS) {
			return ufs_guard_rule_name(rule);
		}
	}
	if (dd == UTRD_DD_MASK) {
		return "data direction 3";
	}
	if (!any_command_type && (dw0 & UTRD_CT_MASK) != UTRD_CT_UFS) {
		return "not a UFS storage command type";
	}
	if (dw0 & (UTRD_CE | UTRD_CCI_MASK)) {
		return "encryption asked for, and nothing has allowed it";
	}
	if (type == UPIU_NOP_OUT) {
		if (!p->control) {
			return "NOP OUT (own mode only)";
		}
		return dd == UTRD_DD_NONE && flags == 0 ? NULL : "NOP OUT with data or flags";
	}
	if (type == UPIU_QUERY) {
		if (!p->control) {
			return "a query (own mode only)";
		}
		if (dd != UTRD_DD_NONE || flags != 0 || upiu[10] != 0 || upiu[11] != 0) {
			return "a query with data";
		}
		if (upiu[5] == QUERY_READ && (upiu[12] == QOP_READ_DESC || upiu[12] == QOP_READ_ATTR ||
		    upiu[12] == QOP_READ_FLAG)) {
			return NULL;
		}
		if (upiu[5] == QUERY_WRITE && upiu[12] == QOP_SET_FLAG && upiu[13] == QFLAG_DEVICE_INIT && p->device_init) {
			return NULL;
		}
		return "a query that writes (only fDeviceInit, only while enabling QEMU's controller)";
	}
	if (type != UPIU_COMMAND) {
		return "not a SCSI command, query or NOP (task management, ...)";
	}
	if (upiu[4] & 0x0f) {
		return "not the SCSI command set";
	}
	if ((flags & UPIU_FLAG_READ) && (flags & UPIU_FLAG_WRITE)) {
		return "both the R and the W flag";
	}
	/* the device's well-known unit: START STOP UNIT to ACTIVE, nothing else; no other well-known unit */
	if (lun == LUN_DEVICE && p->control && cdb[0] == 0x1b) {
		return dd == UTRD_DD_NONE && flags == 0 && cdb[1] == 0 && cdb[2] == 0 && cdb[3] == 0 && cdb[4] == 0x10 &&
		       cdb[5] == 0 ? NULL : "START STOP UNIT other than to ACTIVE";
	}
	if (lun == LUN_RPMB && p->rpmb && p->control) {
		return hc_rpmb_command_refusal(upiu, dd);
	}
	if (lun & LUN_WELL_KNOWN) {
		return "a well-known logical unit";
	}
	if (lun >= UFSHC_LUNS) {
		return "not a general logical unit";
	}
	switch (cdb[0]) {
	case 0x28:      /* READ(10) */
	case 0x88: {    /* READ(16) */
		uint64_t blocks = cdb[0] == 0x28 ? ((uint64_t)cdb[7] << 8 | cdb[8]) : be32(cdb + 10);

		if ((p->read_luns & (1u << lun)) == 0) {
			return "a logical unit reads do not go to now";
		}
		if (dd != UTRD_DD_IN || (flags & UPIU_FLAG_READ) == 0 || (flags & UPIU_FLAG_WRITE)) {
			return "a read without data from the device";
		}
		if (blocks == 0 || expected != blocks * BLOCK) {
			return "a read whose length is not what the UPIU expects";
		}
		return NULL;
	}
	case 0x2a:      /* WRITE(10) */
	case 0x8a: {    /* WRITE(16) */
		uint64_t lba = cdb[0] == 0x2a ? be32(cdb + 2) : be64(cdb + 2);
		uint64_t blocks = cdb[0] == 0x2a ? ((uint64_t)cdb[7] << 8 | cdb[8]) : be32(cdb + 10);
		bool filevol = hc_filevol_contains(p, lun, lba, blocks);
		const char *shape = hc_write_shape(upiu, dd, blocks);

		if (p->guard != NULL) {                 /* (it let these blocks through, above) */
			return shape != NULL ? shape : hc_protected(p, lun, lba, blocks);
		}
		if (p->force_ro || (p->ro && !filevol)) {
			return "data to the device, and everything is read only (ufs_native_ro=1, or no write asked for)";
		}
		if (!p->window && !filevol) {
			return "a write, and no window is open";
		}
		if (p->window && lun != p->w_lun) {
			return "a write to a logical unit other than the window's";
		}
		if (shape != NULL) {
			return shape;
		}
		if (p->window && (lba < p->w_first || lba - p->w_first >= p->w_blocks ||
		    blocks > p->w_blocks - (lba - p->w_first))) {
			return "a write outside the window";
		}
		if (p->filevol_window && !filevol && (!p->window || lun == p->filevol_lun)) {
			return "a write outside the file-volume extents";
		}
		return hc_protected(p, lun, lba, blocks);
	}
	case 0x35:      /* SYNCHRONIZE CACHE(10) */
		if (p->guard == NULL && (!p->window || lun != p->w_lun) && (!p->filevol_window || lun != p->filevol_lun)) {
			return "SYNCHRONIZE CACHE outside the window's unit";
		}
		if (p->force_ro || (p->guard == NULL && p->ro && !p->filevol_window) || (p->deny_luns & (1u << lun))) {
			return "SYNCHRONIZE CACHE, and nothing is written (read only, or a unit never written)";
		}
		return dd == UTRD_DD_NONE && flags == 0 && expected == 0 ? NULL : "SYNCHRONIZE CACHE with data";
	case 0x00:      /* TEST UNIT READY */
		if (!p->control && (p->read_luns & (1u << lun)) == 0) {
			return "a logical unit reads do not go to now";
		}
		return dd == UTRD_DD_NONE && expected == 0 && flags == 0 ? NULL : "TEST UNIT READY with data";
	case 0x03:      /* REQUEST SENSE */
	case 0x12:      /* INQUIRY */
	case 0x25:      /* READ CAPACITY(10) */
	case 0x9e:      /* SERVICE ACTION IN(16): READ CAPACITY(16) only */
		if (!p->control && (p->read_luns & (1u << lun)) == 0) {
			return "a logical unit reads do not go to now";
		}
		if (dd == UTRD_DD_OUT || (flags & UPIU_FLAG_WRITE)) {
			return "data to the device";
		}
		return cdb[0] != 0x9e || (cdb[1] & 0x1f) == 0x10 ? NULL : "a SERVICE ACTION IN other than READ CAPACITY(16)";
	default:
		return "a SCSI operation not on the list";
	}
}

/*
 * The whole check of a command of this kernel's own: its encryption is what its blocks need (hakios.ufs_encrypt.h), and
 * without it hc_refusal lets it through. NULL when it may be sent.
 */
static inline const char *
hc_command_refusal(const struct hc_cmd *c, const struct hc_policy *p)
{
	const char *why = ufs_encrypt_refusal(p->encrypt, c->upiu, c->dw0, c->unit);

	return why != NULL ? why : hc_refusal(c->upiu, p->encrypt != NULL ? c->dw0 & ~(UTRD_CE | UTRD_CCI_MASK) : c->dw0, p, false);
}

static inline void
put_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

/* READ or WRITE of blocks from lba: (10) while it fits, (16) beyond */
static inline void
hc_make_rw(struct hc_cmd *c, uint8_t lun, uint8_t tag, uint64_t lba, uint32_t blocks, bool write)
{
	uint8_t *cdb = c->upiu + 16;

	bzero(c, sizeof(*c));
	c->upiu[0] = UPIU_COMMAND;
	c->upiu[1] = write ? UPIU_FLAG_WRITE : UPIU_FLAG_READ;  /* simple task attribute */
	c->upiu[2] = lun;
	c->upiu[3] = tag;
	put_be32(c->upiu + 12, blocks * BLOCK);
	if (lba + blocks <= 0x100000000ULL && blocks <= 0xffff) {
		cdb[0] = write ? 0x2a : 0x28;
		put_be32(cdb + 2, (uint32_t)lba);
		cdb[7] = (uint8_t)(blocks >> 8);
		cdb[8] = (uint8_t)blocks;
	} else {
		cdb[0] = write ? 0x8a : 0x88;
		put_be32(cdb + 2, (uint32_t)(lba >> 32));
		put_be32(cdb + 6, (uint32_t)lba);
		put_be32(cdb + 10, blocks);
	}
	c->dw0 = UTRD_CT_UFS | (write ? UTRD_DD_OUT : UTRD_DD_IN);      /* no interrupt; encryption is ufs_encrypt_apply's */
}

/* a write made one whose data is on the medium when it is answered (FUA) */
static inline void
hc_make_fua(struct hc_cmd *c)
{
	c->upiu[17] |= 0x08;
}

static inline void
hc_make_scsi(struct hc_cmd *c, uint8_t lun, uint8_t tag, const uint8_t *cdb, uint32_t cdb_len, uint32_t data_in)
{
	bzero(c, sizeof(*c));
	c->upiu[0] = UPIU_COMMAND;
	c->upiu[1] = data_in ? UPIU_FLAG_READ : 0;
	c->upiu[2] = lun;
	c->upiu[3] = tag;
	put_be32(c->upiu + 12, data_in);
	memcpy(c->upiu + 16, cdb, cdb_len);
	c->dw0 = UTRD_CT_UFS | (data_in ? UTRD_DD_IN : UTRD_DD_NONE);
}

/* RPMB's SECURITY PROTOCOL OUT (one frame to the unit) or IN (bytes from it) */
static inline void
hc_make_rpmb(struct hc_cmd *c, uint8_t tag, bool out, uint32_t bytes)
{
	uint8_t cdb[12] = { out ? 0xb5 : 0xa2, 0xec, 0, 1 };

	put_be32(cdb + 6, bytes);
	hc_make_scsi(c, LUN_RPMB, tag, cdb, sizeof(cdb), bytes);
	if (out) {
		c->upiu[1] = UPIU_FLAG_WRITE;
		c->dw0 = UTRD_CT_UFS | UTRD_DD_OUT;
	}
}

static inline void
hc_make_tur(struct hc_cmd *c, uint8_t lun, uint8_t tag)
{
	static const uint8_t tur[6] = { 0x00 };

	hc_make_scsi(c, lun, tag, tur, sizeof(tur), 0);
}

static inline void
hc_make_query(struct hc_cmd *c, uint8_t tag, uint8_t function, uint8_t opcode, uint8_t idn, uint8_t index, uint16_t length)
{
	bzero(c, sizeof(*c));
	c->upiu[0] = UPIU_QUERY;
	c->upiu[3] = tag;
	c->upiu[5] = function;
	c->upiu[12] = opcode;
	c->upiu[13] = idn;
	c->upiu[14] = index;
	c->upiu[18] = (uint8_t)(length >> 8);
	c->upiu[19] = (uint8_t)length;
	c->dw0 = UTRD_CT_UFS | UTRD_DD_NONE;
}

#endif /* _HAKIOS_UFSHC_UPIU_H_ */
