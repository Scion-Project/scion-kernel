/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.ufshc_encrypt.c: the iOS partition encrypted by the host as it goes to the flash (ufs_native_encrypt=): the one
 * state the rule of hakios.ufs_encrypt.h judges every command by, this kernel's one key slot in the host, and what
 * hakios.ufs_encrypt_open.h needs to open the partition. The key comes from whoever holds the SoC's keys
 * (ufshc_encrypt_keys; the Pixel 10's security processor, hakios.ufs_encrypt_gsa.c) and is wrapped wherever it is seen here.
 *
 *   ufs_native_encrypt=0   (the default) nothing encrypted. A partition that has the record of a key stays closed all the
 *                          same: it is never read or written in the clear
 *   ufs_native_encrypt=1   ... and what the host can do and whether this kernel's slot is free, reading only
 *   ufs_native_encrypt=3   ... and a key made, put into the slot and taken out; the flash not touched
 *   ufs_native_encrypt=4   the partition ufs_native_allow= names is encrypted: opened, or made if it holds nothing
 * (2 is the security processor's own step, lga_gsa=2.) Only a partition the write guard allows can be one.
 *
 * Never another slot: not read, not written. The slot's word is looked at once before it is used, and a slot found in use is
 * left alone. Everything the host does is stopped while the slot changes. Compiled and tested on a computer against a
 * model (tools/ufs-encrypt-test.sh); never run on a phone, and not in QEMU, whose controller has no encryption.
 */
#include "hakios.ufshc_internal.h"
#include <libkern/crc.h>
#include "hakios.ufs_encrypt_open.h"

#define SLOT_BYTES      0x80u                   /* a slot's registers; its word is the seventeenth */
#define SLOT_WORD       0x40u
#define ENCRYPT_SAID    8                       /* refusals said in the log; all are counted */

static struct ufs_encrypt hc_encrypt;           /* hc_pol.encrypt, once a partition is looked at */
static const struct ufs_encrypt_keys *hc_keys;
static uint32_t hc_slot_word;                   /* what the slot's word is while its key is in; 0: this slot is not used */
static uint32_t hc_slot_at;                     /* the slot's word */
static bool hc_slot_on;
static uint64_t hc_encrypt_refusals;
static const char *hc_encrypt_why = "not asked for";

SYSCTL_DECL(_kern_hakios);
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_encrypt_refused, CTLFLAG_RD | CTLFLAG_LOCKED, &hc_encrypt_refusals,
    "commands refused because their encryption was not what their blocks need");

static int
hc_sysctl_encrypt(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	static const char *const states[] = { "looking", "closed", "proving", "open" };
	char line[256];

	snprintf(line, sizeof(line), "%s: %s", hc_encrypt.parts == 0 ? "nothing encrypted" : states[hc_encrypt.state], hc_encrypt_why);
	return SYSCTL_OUT(req, line, strlen(line) + 1);
}
SYSCTL_PROC(_kern_hakios, OID_AUTO, ufs_encrypt, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, hc_sysctl_encrypt, "A",
    "the encrypted partition of the phone's flash: open, or closed and why");

void
ufshc_encrypt_keys(const struct ufs_encrypt_keys *keys)
{
	hc_keys = keys;
}

/* a command the whitelist refused: counted here if it was for its encryption */
void
hc_encrypt_refused(const struct hc_cmd *c)
{
	const char *why = ufs_encrypt_refusal(hc_pol.encrypt, c->upiu, c->dw0, c->unit);

	if (why != NULL && os_atomic_inc(&hc_encrypt_refusals, relaxed) <= ENCRYPT_SAID) {
		hc_say("ufs: encrypt: refused: %s (operation %02x, LUN %02x)\n", why, c->upiu[16], c->upiu[2]);
	}
}

/* ---- the slot ---- */

/* why the host cannot encrypt with this kernel's slot; NULL: it can, and the slot is free. Reads only */
static const char *
hc_encrypt_engine(void)
{
	const struct ufshc_crypto_caps *caps = hc_crypto_caps();
	const char *why = hc_soc->encrypt_ready != NULL ? hc_soc->encrypt_ready() : NULL;
	uint32_t word;

	if (caps == NULL) {
		return "the host has no inline encryption";
	}
	if (why != NULL) {
		return why;
	}
	if (hc_keys == NULL) {
		return "nobody here holds keys for this host";
	}
	word = ufshc_crypto_slot_word(caps, ufshc_crypto_find(caps, BLOCK), BLOCK);
	hc_slot_at = caps->slots_at + hc_keys->slot * SLOT_BYTES + SLOT_WORD;
	if (word == 0 || hc_keys->slot >= caps->slots || hc_slot_at + 8 > hc_soc->size) {
		return "the host has no AES-256-XTS on 4096-byte units, or not this slot";
	}
	why = hc_read(hc_slot_at) & UFSHC_CRYPTO_CFG_ON ? "this kernel's key slot is in use by somebody else: left alone" : NULL;
	hc_say("ufs: encrypt: slot %u of %u: its word %08x%s\n", hc_keys->slot, caps->slots, hc_read(hc_slot_at), why == NULL ?
	    ": free" : ": IN USE");
	hc_slot_word = why == NULL ? word : 0;
	return why;
}

static void
op_slot_clear(__unused void *ctx)
{
	struct hc_slot *held[SLOTS];
	const char *why;
	bool stopped;

	if (hc_slot_word == 0) {
		return;                 /* (never this kernel's to empty) */
	}
	stopped = hc_hold(held);        /* (false: the path is off, and nothing is on its way either) */
	hc_write(hc_slot_at, 0);
	hc_slot_on = false;
	why = hc_keys->slot_clear();
	if (stopped) {
		hc_unhold(held);
	}
	hc_say("ufs: encrypt: slot %u emptied%s%s\n", hc_keys->slot, why != NULL ? ": NOT CONFIRMED: " : "", why != NULL ? why : "");
}

static const char *
op_slot_set(__unused void *ctx, const uint8_t *wrapped, uint32_t length)
{
	struct hc_slot *held[SLOTS];
	const char *why;

	if (hc_slot_word == 0) {
		return "this kernel's key slot is not to be used";
	}
	if (!hc_hold(held)) {
		return "the controller's path is off";
	}
	why = hc_keys->slot_set(wrapped, length);
	if (why == NULL) {
		hc_slot_on = true;
		hc_write(hc_slot_at + 4, 0);
		hc_write(hc_slot_at, hc_slot_word);     /* (the word that turns it on last) */
		if (hc_read(hc_slot_at) != hc_slot_word) {
			why = "the slot's word did not stay as it was written";
		}
	}
	hc_unhold(held);
	if (why != NULL) {
		op_slot_clear(ctx);
	}
	return why;
}

/* the run ends (the other processors stopped: no locks), or the controller is given back: nothing goes through the slot again */
void
hc_encrypt_end(void)
{
	hc_encrypt.state = UFS_ENCRYPT_CLOSED;
	if (hc_slot_on) {
		hc_write(hc_slot_at, 0);
		hc_slot_on = false;
	}
}

/* ---- the partition ---- */

static const char *
op_read(void *ctx, uint64_t at, uint32_t blocks, uint8_t *to, bool clear)
{
	uint64_t first = *(const uint64_t *)ctx;

	return (clear ? hc_read_clear : ufshc_read)(hc_encrypt.lun, (first + at) * BLOCK, to, (uint64_t)blocks * BLOCK) == 0 ? NULL :
	       "a read of it failed";
}

static const char *
op_write(void *ctx, uint64_t at, const uint8_t *from)
{
	uint64_t first = *(const uint64_t *)ctx;

	return ufshc_write_through(hc_encrypt.lun, (first + at) * BLOCK, from, BLOCK) == 0 ? NULL : "a write to it failed";
}

static const char *
op_key_make(__unused void *ctx, uint8_t *key, uint32_t size, uint32_t *length)
{
	return hc_keys->key_make(key, size, length);
}

static const char *
op_key_wrap(__unused void *ctx, const uint8_t *key, uint32_t key_length, uint8_t *wrapped, uint32_t size, uint32_t *length)
{
	return hc_keys->key_wrap(key, key_length, wrapped, size, length);
}

static void
op_state(__unused void *ctx, enum ufs_encrypt_state state, bool making)
{
	hc_encrypt.making = making;
	__asm__ volatile ("dmb ish" ::: "memory");
	hc_encrypt.state = state;
	__asm__ volatile ("dmb ish" ::: "memory");
}

/* any allowed partition has a record, or one that cannot be read: it is an encrypted one */
static bool
hc_encrypt_recorded(struct ufs_encrypt_ops *ops, struct ufs_encrypt_work *w)
{
	bool recorded = false;

	for (uint32_t i = 0; i < hc_encrypt.parts; i++) {
		uint32_t length;
		const char *why;
		enum ufs_encrypt_found found;

		ops->ctx = &hc_encrypt.part[i].first;
		found = ufs_encrypt_look(ops, hc_encrypt.part[i].blocks, w, &length, &why);
		recorded = recorded || found == UFS_FOUND_RECORD || found == UFS_FOUND_DAMAGED;
	}
	return recorded;
}

/*
 * The partitions the write guard allows, before anything of them is offered for writing. step: ufs_native_encrypt=. true:
 * they may be used, but for their last *tail blocks; false: closed (said), nothing of them is read or written in this run.
 */
bool
ufshc_encrypt_start(uint32_t step, uint32_t *tail)
{
	struct ufs_encrypt_ops ops = {
		op_read, op_write, op_key_make, op_key_wrap, op_slot_set, op_slot_clear, op_state, NULL,
	};
	struct ufs_encrypt_work *w = kalloc_data(sizeof(*w), Z_WAITOK | Z_ZERO);
	const char *engine = step != 0 ? hc_encrypt_engine() : NULL, *why = NULL, *name;
	uint32_t parts = 0;

	*tail = 0;
	for (; parts < UFS_ENCRYPT_PARTS && ufshc_guard_allowed(parts, &hc_encrypt.lun, &hc_encrypt.part[parts].first,
	    &hc_encrypt.part[parts].blocks, &name); parts++) {
	}
	hc_encrypt.slot = hc_keys != NULL ? hc_keys->slot : 0;
	hc_encrypt.state = w != NULL ? UFS_ENCRYPT_LOOKING : UFS_ENCRYPT_CLOSED;
	hc_encrypt.parts = parts;
	__asm__ volatile ("dmb ish" ::: "memory");
	hc_pol.encrypt = &hc_encrypt;
	if (engine != NULL) {
		hc_say("ufs: encrypt: not on this host: %s\n", engine);
	}
	if (w == NULL) {
		why = "no memory";
	} else if (step > 4) {
		why = "ufs_native_encrypt= is no step this kernel knows";
	} else if (step == 3 && engine == NULL) {
		const char *no = ufs_encrypt_try(&ops, w);

		hc_say("ufs: encrypt: a key made, put into slot %u and taken out, the flash not touched: %s\n", hc_keys->slot,
		    no != NULL ? no : "done");
	}
	if (why == NULL && step < 4) {
		why = hc_encrypt_recorded(&ops, w) ? "it has the record of a key, and ufs_native_encrypt=4 is not given" : NULL;
	} else if (why == NULL) {
		ops.ctx = &hc_encrypt.part[0].first;
		why = engine != NULL ? engine : parts != 1 ? "ufs_native_allow= has to name one partition, and no other" :
		    ufs_encrypt_open(&ops, hc_encrypt.part[0].blocks, w);
		*tail = why == NULL ? UFS_ENCRYPT_TAIL : 0;
	}
	if (w != NULL) {
		memset_s(w, sizeof(*w), 0, sizeof(*w));
		kfree_data(w, sizeof(*w));
	}
	if (why != NULL) {
		op_state(NULL, UFS_ENCRYPT_CLOSED, false);
		hc_encrypt_why = why;
		hc_say("ufs: encrypt: CLOSED: %s; what ufs_native_allow= names is neither read nor written in this run\n", why);
		return false;
	}
	if (step < 4) {
		hc_encrypt.parts = 0;           /* (nothing is encrypted; a command that asks for it is still refused) */
		return true;
	}
	hc_encrypt_why = "through this kernel's key slot";
	hc_say("ufs: encrypt: open: blocks %llu..%llu of LUN %u are read and written through slot %u, and never in the clear\n",
	    hc_encrypt.part[0].first, hc_encrypt.part[0].first + hc_encrypt.part[0].blocks - UFS_ENCRYPT_TAIL - 1, hc_encrypt.lun,
	    hc_encrypt.slot);
	return true;
}
