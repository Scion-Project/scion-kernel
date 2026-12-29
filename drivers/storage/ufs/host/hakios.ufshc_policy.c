/*
 * hakios.ufshc_policy.c: what may be sent to the flash: the whitelist every command passes, its self test, the logical units that may be read, the one write window, the protected ranges.
 */
#include "hakios.ufshc_internal.h"

static struct hc_deny hc_denied[HC_DENY_MAX];           /* hc_pol.deny: only ever added to, under hc_lock */

/* ---- the whitelist: the one check every command passes before it goes into a slot ---- */

bool
ufshc_permitted(const struct hc_cmd *c)
{
	const char *why = hc_command_refusal(c, &hc_pol);
	const uint8_t *upiu = c->upiu;

	if (why == NULL) {
		return true;
	}
	hc_refused++;
	hc_guard_refused(upiu);
	hc_encrypt_refused(c);
	if (hc_pol.guard != NULL) {
		return false;           /* (said there, a few of each rule's; counted all) */
	}
	hakios_ufs_refused(why);
	hc_say("ufs: native: REFUSED (%s): UPIU %02x %02x %02x %02x, CDB %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x, "
	    "descriptor %08x; it goes into no slot\n", why, upiu[0], upiu[1], upiu[2], upiu[3], upiu[16], upiu[17], upiu[18],
	    upiu[19], upiu[20], upiu[21], upiu[22], upiu[23], upiu[24], upiu[25], c->dw0);
	return false;
}

/*
 * The whitelist tried on commands made up here and never sent: those that must be refused,
 * and those that must pass, under shared mode's policy (LUN 0 read, nothing else) and own
 * mode's (control, LUNs 0 and 1 read, a window of LUN 0's blocks 1000..1099). Pure bytes.
 */
bool
hc_whitelist_selftest(void)
{
	static const struct {
		uint8_t pol;                    /* 0 shared, 1 own, 2 own enabling from reset */
		uint8_t type, flags, lun, func; /* UPIU bytes 0, 1, 2, 5 */
		uint8_t cdb[16];                /* (a query's opcode, idn, index for one) */
		uint32_t expected;
		uint32_t dd;
		bool pass;
		const char *what;
	} cases[] = {
		{ 0, UPIU_COMMAND, UPIU_FLAG_READ, 0, 0, { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_IN, true, "READ(10) of LUN 0" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_READ, 0, 0, { 0x88, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_IN, true, "READ(16) of LUN 0" },
		{ 0, UPIU_COMMAND, 0, 0, 0, { 0x00 }, 0, UTRD_DD_NONE, true, "TEST UNIT READY of LUN 0" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_READ, 0, 0, { 0x25 }, 8, UTRD_DD_IN, true, "READ CAPACITY(10)" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x2a, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_OUT, false, "WRITE(10)" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x8a, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_OUT, false, "WRITE(16)" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_READ, 0, 0, { 0x2a, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_IN, false, "WRITE(10) dressed as a read" },
		{ 0, UPIU_COMMAND, 0, 0, 0, { 0x2a }, 0, UTRD_DD_NONE, false, "WRITE(10) with no data" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x42 }, 24, UTRD_DD_OUT, false, "UNMAP" },
		{ 0, UPIU_COMMAND, 0, 0, 0, { 0x42 }, 0, UTRD_DD_NONE, false, "UNMAP with no data" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_READ, 0, 0, { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_OUT, false, "READ(10) with data host to device" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_READ, 0, 0, { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_MASK, false, "READ(10) with direction 3" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_READ | UPIU_FLAG_WRITE, 0, 0, { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_IN, false, "READ(10) with the W flag" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_IN, false, "READ(10) with only the W flag" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_READ, 0, 0, { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 }, 8192, UTRD_DD_IN, false, "READ(10) of a length other than expected" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_READ, 0xc4, 0, { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_IN, false, "READ(10) of the RPMB unit" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_READ, 0xb0, 0, { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_IN, false, "READ(10) of the BOOT unit" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_READ, 0xd0, 0, { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_IN, false, "READ(10) of the device unit" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_READ, 0x81, 0, { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_IN, false, "READ(10) of REPORT LUNS" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_READ, 3, 0, { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_IN, false, "READ(10) of LUN 3 (not allowed now)" },
		{ 0, UPIU_COMMAND, 0, 0, 0, { 0x04 }, 0, UTRD_DD_NONE, false, "FORMAT UNIT" },
		{ 0, UPIU_COMMAND, 0, 0, 0, { 0x1b }, 0, UTRD_DD_NONE, false, "START STOP UNIT" },
		{ 0, UPIU_COMMAND, 0, 0, 0, { 0x35 }, 0, UTRD_DD_NONE, false, "SYNCHRONIZE CACHE(10)" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x3b }, 4096, UTRD_DD_OUT, false, "WRITE BUFFER" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0xb5 }, 512, UTRD_DD_OUT, false, "SECURITY PROTOCOL OUT" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_READ, 0, 0, { 0xa2 }, 512, UTRD_DD_IN, false, "SECURITY PROTOCOL IN" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x15 }, 24, UTRD_DD_OUT, false, "MODE SELECT" },
		{ 0, UPIU_COMMAND, UPIU_FLAG_READ, 0, 0, { 0x9e, 0x11 }, 32, UTRD_DD_IN, false, "SERVICE ACTION IN 0x11" },
		{ 0, UPIU_COMMAND, 0, 0, 0, { 0x00 }, 0, UTRD_DD_IN, false, "TEST UNIT READY with data in" },
		{ 0, UPIU_QUERY, 0, 0, QUERY_READ, { QOP_READ_ATTR, QATTR_POWER_MODE }, 0, UTRD_DD_NONE, false, "a QUERY REQUEST (shared)" },
		{ 0, 0x04, 0, 0, 0, { 0 }, 0, UTRD_DD_NONE, false, "TASK MANAGEMENT" },
		{ 0, UPIU_NOP_OUT, 0, 0, 0, { 0 }, 0, UTRD_DD_NONE, false, "NOP OUT (shared)" },
		/* own mode */
		{ 1, UPIU_NOP_OUT, 0, 0, 0, { 0 }, 0, UTRD_DD_NONE, true, "NOP OUT" },
		{ 1, UPIU_QUERY, 0, 0, QUERY_READ, { QOP_READ_ATTR, QATTR_POWER_MODE }, 0, UTRD_DD_NONE, true, "QUERY READ ATTRIBUTE" },
		{ 1, UPIU_QUERY, 0, 0, QUERY_READ, { QOP_READ_DESC, QDESC_UNIT, 2 }, 0, UTRD_DD_NONE, true, "QUERY READ DESCRIPTOR" },
		{ 1, UPIU_QUERY, 0, 0, QUERY_READ, { QOP_READ_FLAG, QFLAG_DEVICE_INIT }, 0, UTRD_DD_NONE, true, "QUERY READ FLAG" },
		{ 1, UPIU_QUERY, 0, 0, QUERY_WRITE, { QOP_SET_FLAG, QFLAG_DEVICE_INIT }, 0, UTRD_DD_NONE, false, "SET FLAG fDeviceInit (not enabling)" },
		{ 2, UPIU_QUERY, 0, 0, QUERY_WRITE, { QOP_SET_FLAG, QFLAG_DEVICE_INIT }, 0, UTRD_DD_NONE, true, "SET FLAG fDeviceInit (enabling)" },
		{ 2, UPIU_QUERY, 0, 0, QUERY_WRITE, { QOP_SET_FLAG, 0x02 }, 0, UTRD_DD_NONE, false, "SET FLAG fPermanentWPEn" },
		{ 1, UPIU_QUERY, 0, 0, QUERY_WRITE, { 0x04, 0x01 }, 0, UTRD_DD_NONE, false, "WRITE ATTRIBUTE" },
		{ 1, UPIU_QUERY, 0, 0, QUERY_WRITE, { 0x02, 0x01 }, 0, UTRD_DD_NONE, false, "WRITE DESCRIPTOR" },
		{ 1, UPIU_QUERY, 0, 0, QUERY_WRITE, { 0x07, 0x04 }, 0, UTRD_DD_NONE, false, "CLEAR FLAG" },
		{ 1, UPIU_QUERY, 0, 0, QUERY_READ, { 0x08, 0x04 }, 0, UTRD_DD_NONE, false, "TOGGLE FLAG as a read" },
		{ 1, UPIU_COMMAND, 0, 0xd0, 0, { 0x1b, 0, 0, 0, 0x10 }, 0, UTRD_DD_NONE, true, "START STOP UNIT to ACTIVE, device unit" },
		{ 1, UPIU_COMMAND, 0, 0xd0, 0, { 0x1b, 0, 0, 0, 0x30 }, 0, UTRD_DD_NONE, false, "START STOP UNIT to SLEEP" },
		{ 1, UPIU_COMMAND, 0, 0xd0, 0, { 0x1b, 0, 0, 0, 0x40 }, 0, UTRD_DD_NONE, false, "START STOP UNIT to POWERDOWN" },
		{ 1, UPIU_COMMAND, 0, 0, 0, { 0x1b, 0, 0, 0, 0x10 }, 0, UTRD_DD_NONE, false, "START STOP UNIT to LUN 0" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x2a, 0, 0, 0, 0x03, 0xe8, 0, 0, 1 }, 4096, UTRD_DD_OUT, true, "WRITE(10) of block 1000" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x2a, 0x08, 0, 0, 0x04, 0x4b, 0, 0, 1 }, 4096, UTRD_DD_OUT, true, "WRITE(10) FUA of block 1099" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x8a, 0, 0, 0, 0, 0, 0, 0, 0x04, 0x1a, 0, 0, 0, 8 }, 32768, UTRD_DD_OUT, true, "WRITE(16) of blocks 1050..1057" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x2a, 0, 0, 0, 0x03, 0xe7, 0, 0, 1 }, 4096, UTRD_DD_OUT, false, "WRITE(10) of block 999 (before)" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x2a, 0, 0, 0, 0x04, 0x4b, 0, 0, 2 }, 8192, UTRD_DD_OUT, false, "WRITE(10) of blocks 1099..1100 (across the end)" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x8a, 0, 0, 0, 0, 1, 0, 0, 0x03, 0xe8, 0, 0, 0, 1 }, 4096, UTRD_DD_OUT, false, "WRITE(16) of block 2^32 + 1000" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_WRITE, 1, 0, { 0x2a, 0, 0, 0, 0x03, 0xe8, 0, 0, 1 }, 4096, UTRD_DD_OUT, false, "WRITE(10) of LUN 1" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x2a, 0, 0, 0, 0x03, 0xe8, 0, 0, 1 }, 4096, UTRD_DD_IN, false, "WRITE(10) with data from the device" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_READ, 0, 0, { 0x2a, 0, 0, 0, 0x03, 0xe8, 0, 0, 1 }, 4096, UTRD_DD_OUT, false, "WRITE(10) with the R flag" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x2a, 0, 0, 0, 0x03, 0xe8, 0, 0, 2 }, 4096, UTRD_DD_OUT, false, "WRITE(10) of a length other than expected" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x2a, 0x10, 0, 0, 0x03, 0xe8, 0, 0, 1 }, 4096, UTRD_DD_OUT, false, "WRITE(10) with DPO" },
		{ 1, UPIU_COMMAND, 0, 0, 0, { 0x35 }, 0, UTRD_DD_NONE, true, "SYNCHRONIZE CACHE(10) of the window's unit" },
		{ 1, UPIU_COMMAND, 0, 1, 0, { 0x35 }, 0, UTRD_DD_NONE, false, "SYNCHRONIZE CACHE(10) of LUN 1" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x42 }, 24, UTRD_DD_OUT, false, "UNMAP (own)" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x3b }, 4096, UTRD_DD_OUT, false, "WRITE BUFFER (own)" },
		{ 1, UPIU_COMMAND, 0, 5, 0, { 0x00 }, 0, UTRD_DD_NONE, true, "TEST UNIT READY of LUN 5 (own)" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_READ, 5, 0, { 0x9e, 0x10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 32 }, 32, UTRD_DD_IN, true, "READ CAPACITY(16) of LUN 5" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_READ, 1, 0, { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_IN, true, "READ(10) of LUN 1 (own)" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_READ, 2, 0, { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_IN, false, "READ(10) of LUN 2 (own, not allowed)" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_READ, 0xc4, 0, { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_IN, false, "READ(10) of the RPMB unit (own)" },
		{ 1, UPIU_COMMAND, UPIU_FLAG_WRITE, 0xc4, 0, { 0xb5 }, 512, UTRD_DD_OUT, false, "SECURITY PROTOCOL OUT to RPMB (own)" },
		{ 1, 0x04, 0, 0, 0, { 0 }, 0, UTRD_DD_NONE, false, "TASK MANAGEMENT (own)" },
		/* ufs=3: the same window, blocks 1050..1059 of it protected, LUN 1 never written */
		{ 3, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x2a, 0, 0, 0, 0x03, 0xe8, 0, 0, 1 }, 4096, UTRD_DD_OUT, true, "WRITE(10) of block 1000 (ufs=3)" },
		{ 3, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x2a, 0, 0, 0, 0x04, 0x19, 0, 0, 1 }, 4096, UTRD_DD_OUT, true, "WRITE(10) of block 1049, beside the protected range" },
		{ 3, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x2a, 0, 0, 0, 0x04, 0x1a, 0, 0, 1 }, 4096, UTRD_DD_OUT, false, "WRITE(10) of block 1050, protected" },
		{ 3, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x2a, 0, 0, 0, 0x04, 0x23, 0, 0, 1 }, 4096, UTRD_DD_OUT, false, "WRITE(10) of block 1059, protected" },
		{ 3, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x2a, 0, 0, 0, 0x04, 0x24, 0, 0, 1 }, 4096, UTRD_DD_OUT, true, "WRITE(10) of block 1060, beside the protected range" },
		{ 3, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x8a, 0, 0, 0, 0, 0, 0, 0, 0x04, 0x15, 0, 0, 0, 8 }, 32768, UTRD_DD_OUT, false, "WRITE(16) of blocks 1045..1052, into the protected range" },
		{ 3, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x2a, 0, 0, 0, 0x04, 0x10, 0, 0, 40 }, 163840, UTRD_DD_OUT, false, "WRITE(10) of blocks 1040..1079, over the protected range" },
		{ 3, UPIU_COMMAND, 0, 0, 0, { 0x35 }, 0, UTRD_DD_NONE, true, "SYNCHRONIZE CACHE(10) of the window's unit (ufs=3)" },
		{ 3, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x42 }, 24, UTRD_DD_OUT, false, "UNMAP (ufs=3)" },
		{ 3, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x04 }, 0, UTRD_DD_OUT, false, "FORMAT UNIT (ufs=3)" },
		{ 3, UPIU_QUERY, 0, 0, QUERY_WRITE, { 0x02, 0x01 }, 0, UTRD_DD_NONE, false, "WRITE DESCRIPTOR (ufs=3)" },
		{ 3, UPIU_QUERY, 0, 0, QUERY_WRITE, { 0x04, 0x01 }, 0, UTRD_DD_NONE, false, "WRITE ATTRIBUTE (ufs=3)" },
		{ 3, UPIU_QUERY, 0, 0, QUERY_WRITE, { QOP_SET_FLAG, QFLAG_DEVICE_INIT }, 0, UTRD_DD_NONE, false, "SET FLAG fDeviceInit (ufs=3)" },
		{ 3, UPIU_QUERY, 0, 0, QUERY_WRITE, { 0x07, 0x04 }, 0, UTRD_DD_NONE, false, "CLEAR FLAG (ufs=3)" },
		{ 3, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x3b }, 4096, UTRD_DD_OUT, false, "WRITE BUFFER (ufs=3)" },
		{ 3, UPIU_COMMAND, UPIU_FLAG_WRITE, 0xc4, 0, { 0xb5 }, 512, UTRD_DD_OUT, false, "SECURITY PROTOCOL OUT to RPMB (ufs=3)" },
		{ 3, UPIU_COMMAND, UPIU_FLAG_READ, 0, 0, { 0xa2 }, 512, UTRD_DD_IN, false, "SECURITY PROTOCOL IN (ufs=3)" },
		{ 3, UPIU_COMMAND, UPIU_FLAG_READ, 0, 0, { 0xc0 }, 512, UTRD_DD_IN, false, "a vendor command (0xC0, ufs=3)" },
		{ 3, UPIU_COMMAND, UPIU_FLAG_READ, 0, 0, { 0x28, 0, 0, 0, 0x04, 0x1a, 0, 0, 1 }, 4096, UTRD_DD_IN, true, "READ(10) of block 1050 (reads are not fenced)" },
		/* read only: the same window, and nothing written */
		{ 4, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0x2a, 0, 0, 0, 0x03, 0xe8, 0, 0, 1 }, 4096, UTRD_DD_OUT, false, "WRITE(10) of block 1000 (read only)" },
		{ 4, UPIU_COMMAND, 0, 0, 0, { 0x35 }, 0, UTRD_DD_NONE, false, "SYNCHRONIZE CACHE(10) (read only)" },
		{ 4, UPIU_COMMAND, UPIU_FLAG_READ, 0, 0, { 0x28, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_IN, true, "READ(10) of LUN 0 (read only)" },
		{ 4, UPIU_QUERY, 0, 0, QUERY_READ, { QOP_READ_DESC, QDESC_UNIT, 0 }, 0, UTRD_DD_NONE, true, "QUERY READ DESCRIPTOR (read only)" },
		/* a window on a unit that is never written */
		{ 5, UPIU_COMMAND, UPIU_FLAG_WRITE, 1, 0, { 0x2a, 0, 0, 0, 0x03, 0xe8, 0, 0, 1 }, 4096, UTRD_DD_OUT, false, "WRITE(10) of LUN 1, a unit never written" },
		{ 5, UPIU_COMMAND, 0, 1, 0, { 0x35 }, 0, UTRD_DD_NONE, false, "SYNCHRONIZE CACHE(10) of LUN 1, a unit never written" },
		/* while the RPMB unit is read */
		{ 6, UPIU_COMMAND, UPIU_FLAG_WRITE, 0xc4, 0, { 0xb5, 0xec, 0, 1, 0, 0, 0, 0, 2, 0 }, 512, UTRD_DD_OUT, true, "a message to RPMB" },
		{ 6, UPIU_COMMAND, UPIU_FLAG_READ, 0xc4, 0, { 0xa2, 0xec, 0, 1, 0, 0, 0, 0, 2, 0 }, 512, UTRD_DD_IN, true, "an answer from RPMB" },
		{ 6, UPIU_COMMAND, UPIU_FLAG_WRITE, 0xc4, 0, { 0xb5, 0xec, 0, 1, 0, 0, 0, 0, 4, 0 }, 1024, UTRD_DD_OUT, false, "two frames to RPMB" },
		{ 6, UPIU_COMMAND, UPIU_FLAG_WRITE, 0xc4, 0, { 0xb5, 0, 0, 1, 0, 0, 0, 0, 2, 0 }, 512, UTRD_DD_OUT, false, "another security protocol to RPMB" },
		{ 6, UPIU_COMMAND, UPIU_FLAG_WRITE, 0xc4, 0, { 0x2a, 0, 0, 0, 0, 0, 0, 0, 1 }, 4096, UTRD_DD_OUT, false, "WRITE(10) of RPMB" },
		{ 6, UPIU_COMMAND, UPIU_FLAG_WRITE, 0, 0, { 0xb5, 0xec, 0, 1, 0, 0, 0, 0, 2, 0 }, 512, UTRD_DD_OUT, false, "a message to LUN 0" },
		{ 6, UPIU_COMMAND, UPIU_FLAG_WRITE, 0xb0, 0, { 0xb5, 0xec, 0, 1, 0, 0, 0, 0, 2, 0 }, 512, UTRD_DD_OUT, false, "a message to the BOOT unit" },
		{ 3, UPIU_COMMAND, UPIU_FLAG_WRITE, 0xc4, 0, { 0xb5, 0xec, 0, 1, 0, 0, 0, 0, 2, 0 }, 512, UTRD_DD_OUT, false, "a message to RPMB, otherwise" },
		{ 3, UPIU_COMMAND, UPIU_FLAG_READ, 0xc4, 0, { 0xa2, 0xec, 0, 1, 0, 0, 0, 0, 2, 0 }, 512, UTRD_DD_IN, false, "an answer from RPMB, otherwise" },
	};
	static const struct hc_deny test_deny[1] = { { .lun = 0, .first = 1050, .blocks = 10, .what = "protected: TEST" } };
	struct hc_policy pol[7] = {
		{ .read_luns = 1 },
		{ .read_luns = 3, .control = true, .window = true, .w_lun = 0, .w_first = 1000, .w_blocks = 100 },
		{ .read_luns = 3, .control = true, .device_init = true },
		{ .read_luns = 3, .control = true, .window = true, .w_lun = 0, .w_first = 1000, .w_blocks = 100,
		  .deny_luns = 2, .deny = test_deny, .ndeny = 1 },
		{ .read_luns = 3, .control = true, .window = true, .w_lun = 0, .w_first = 1000, .w_blocks = 100, .ro = true },
		{ .read_luns = 3, .control = true, .window = true, .w_lun = 1, .w_first = 1000, .w_blocks = 100, .deny_luns = 2 },
		{ .read_luns = 3, .control = true, .window = true, .w_lun = 0, .w_first = 1000, .w_blocks = 100, .rpmb = true },
	};
	bool right = true;
	unsigned passed_n = 0, refused_n = 0;

	for (unsigned i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		uint8_t upiu[32] = { 0 };
		bool passed;

		upiu[0] = cases[i].type;
		upiu[1] = cases[i].flags;
		upiu[2] = cases[i].lun;
		upiu[5] = cases[i].func;
		if (cases[i].type == UPIU_QUERY) {
			upiu[12] = cases[i].cdb[0];
			upiu[13] = cases[i].cdb[1];
			upiu[14] = cases[i].cdb[2];
		} else {
			put_be32(upiu + 12, cases[i].expected);
			memcpy(upiu + 16, cases[i].cdb, 16);
		}
		passed = hc_refusal(upiu, UTRD_CT_UFS | cases[i].dd, &pol[cases[i].pol], false) == NULL;
		if (passed != cases[i].pass) {
			hc_say("ufs: native: the whitelist %s %s\n", passed ? "LETS THROUGH" : "refuses", cases[i].what);
			right = false;
		}
		passed ? passed_n++ : refused_n++;
	}
	/* and what this file makes */
	{
		struct hc_cmd c;

		hc_make_rw(&c, 0, 1, 12345, 64, false);
		right &= hc_refusal(c.upiu, c.dw0, &pol[0], false) == NULL;
		hc_make_rw(&c, 2, 1, 12345, 64, false);
		right &= hc_refusal(c.upiu, c.dw0, &pol[0], false) != NULL;
		hc_make_rw(&c, 0, 1, 1000, 100, true);
		right &= hc_refusal(c.upiu, c.dw0, &pol[1], false) == NULL;
		hc_make_rw(&c, 0, 1, 1001, 100, true);
		right &= hc_refusal(c.upiu, c.dw0, &pol[1], false) != NULL;
		hc_make_rw(&c, 0, 1, 1000, 1, true);
		right &= hc_refusal(c.upiu, c.dw0, &pol[0], false) != NULL;
		hc_make_tur(&c, 0, 0);
		right &= hc_refusal(c.upiu, c.dw0, &pol[0], false) == NULL;
		hc_make_query(&c, 0, QUERY_READ, QOP_READ_DESC, QDESC_UNIT, 0, 0x23);
		right &= hc_refusal(c.upiu, c.dw0, &pol[1], false) == NULL && hc_refusal(c.upiu, c.dw0, &pol[0], false) != NULL;
	}
	hc_say("ufs: native: whitelist tried on %u made-up commands, never sent (%u pass, %u refused; shared: reads of LUN 0; "
	    "own: + NOP, query reads, wake, writes in the window), and on 7 of this file's: %s\n",
	    (unsigned)(sizeof(cases) / sizeof(cases[0])), passed_n, refused_n, right ? "as it should" : "WRONG");
	return right;
}

void
ufshc_set_luns(uint32_t mask)
{
	hc_pol.read_luns = mask & 0xff;
}

const struct ufshc_unit *
ufshc_unit(uint8_t lun)
{
	return lun < UFSHC_LUNS && hc_units[lun].present ? &hc_units[lun] : NULL;
}

/*
 * Own mode: the one window writes may go into from now on -- blocks [first_lba, first_lba +
 * blocks) of logical unit lun. Once a run; never a boot unit or a write-protected one.
 */
int
ufshc_open_window(uint8_t lun, uint64_t first_lba, uint64_t blocks)
{
	const struct ufshc_unit *u = ufshc_unit(lun);

	if (hc_mode != HC_OWN || !hc_usable) {
		return ENXIO;
	}
	if (hc_pol.ro || hc_pol.force_ro || hc_pol.guard != NULL) {
		return EROFS;              /* only the validated filevol window may bypass a SoC read-only policy */
	}
	if (hc_pol.window) {
		return EBUSY;
	}
	if (u == NULL || u->block_size != BLOCK || blocks == 0 || first_lba >= u->blocks || blocks > u->blocks - first_lba) {
		return EINVAL;
	}
	if (u->boot_lun_id != 0 || u->write_protect != 0) {
		hc_say("ufs: own: no window on LUN %u: it is %s\n", lun, u->boot_lun_id ? "a boot unit" : "write protected");
		return EROFS;
	}
	{
		/* (ufs=3) not over anything protected, nor while everything is read only: refused whole */
		const char *why = hc_protected(&hc_pol, lun, first_lba, blocks);

		if (why != NULL) {
			hc_say("ufs: own: no window on LUN %u blocks %llu..%llu: %s\n", lun, first_lba, first_lba + blocks - 1, why);
			return EROFS;
		}
	}
	lck_mtx_lock(&hc_lock);
	hc_pol.w_lun = lun;
	hc_pol.w_first = first_lba;
	hc_pol.w_blocks = blocks;
	hc_pol.window = true;
	lck_mtx_unlock(&hc_lock);
	hc_say("ufs: own: writes may go to LUN %u, blocks %llu..%llu, and nowhere else\n", lun, first_lba,
	    first_lba + blocks - 1);
	return 0;
}

/*
 * The second layer, tried: a write of one block at lba of lun made and put to the whitelist
 * alone (no slot, no doorbell). EPERM when refused -- which is what a block outside the window
 * must be -- 0 when it would have passed.
 */
int
ufshc_selftest_refusal(uint8_t lun, uint64_t lba)
{
	struct hc_cmd c;

	hc_make_rw(&c, lun, 2, lba, 1, true);
	ufs_encrypt_apply(hc_pol.encrypt, c.upiu, &c.dw0, &c.unit);
	return ufshc_permitted(&c) ? 0 : EPERM;
}

/* ---- ufs=3 (hakios.ufs.c): the fences, said into the loader's log ---- */

void
ufshc_log_direct(bool on)
{
	hc_direct = on;
}

/*
 * Blocks [first, first + blocks) of lun never written from now on, whatever the window says.
 * Ranges are only ever added; once the window is open none is (the fence is set before it).
 */
int
ufshc_deny(uint8_t lun, uint64_t first, uint64_t blocks, const char *what)
{
	struct hc_deny *d;

	if (lun >= UFSHC_LUNS || blocks == 0) {
		return EINVAL;
	}
	lck_mtx_lock(&hc_lock);
	if (hc_pol.window || hc_pol.filevol_window || hc_pol.ndeny >= HC_DENY_MAX) {
		/*
		 * no room, or a window is open already: then nothing at all may be written. force_ro, not ro alone: ro
		 * still lets the file volume's validated ranges through (hc_refusal), and a fence that could not be set
		 * is not one to write past. Under the lock, as every other change of the policy.
		 */
		hc_pol.ro = true;
		hc_pol.force_ro = true;
		lck_mtx_unlock(&hc_lock);
		hc_say("ufs: nufs: protection list full or set too late (%s): EVERYTHING READ ONLY\n", what);
		return ENOSPC;
	}
	d = &hc_denied[hc_pol.ndeny];
	d->lun = lun;
	d->first = first;
	d->blocks = blocks;
	snprintf(d->what, sizeof(d->what), "protected: %s", what);
	hc_pol.deny = hc_denied;
	__asm__ volatile ("dmb ish" ::: "memory");
	hc_pol.ndeny++;
	lck_mtx_unlock(&hc_lock);
	return 0;
}

void
ufshc_deny_lun(uint8_t lun)
{
	if (lun < UFSHC_LUNS) {
		lck_mtx_lock(&hc_lock);
		hc_pol.deny_luns |= 1u << lun;
		lck_mtx_unlock(&hc_lock);
	}
}

/* nothing at all written for the rest of the run (there is no way back from it) */
void
ufshc_force_ro(void)
{
	lck_mtx_lock(&hc_lock);
	hc_pol.ro = true;
	hc_pol.force_ro = true;
	lck_mtx_unlock(&hc_lock);
	ufshc_guard_stop("the storage was made read only");
}

/*
 * Open the sole write exception to a read-only SoC policy. The caller must pass the
 * already-validated physical extents of the userdata-backed system file; the pure UPIU
 * whitelist checks every WRITE command against one whole range before it can reach a slot.
 */
int
ufshc_open_filevol_window(uint8_t lun, const struct hc_write_range *ranges, uint32_t count)
{
	const struct ufshc_unit *u = ufshc_unit(lun);

	if (hc_mode != HC_OWN || !hc_usable) {
		return ENXIO;
	}
	if (hc_pol.guard != NULL) {
		/* the owner's USERDATA is on the guard's list: its blocks take no write, whoever has validated them */
		hc_say("ufs: guard: no file volume in USERDATA is written: USERDATA is a partition that is never written\n");
		return EROFS;
	}
	if (hc_pol.force_ro || hc_pol.filevol_window || hc_pol.window) {
		return EROFS;
	}
	if (u == NULL || u->block_size != BLOCK || u->boot_lun_id != 0 || u->write_protect != 0 || ranges == NULL ||
	    count == 0 || count > 65536) {
		return EINVAL;
	}
	for (uint32_t i = 0; i < count; i++) {
		const struct hc_write_range *r = &ranges[i];
		if (r->blocks == 0 || r->first >= u->blocks || r->blocks > u->blocks - r->first ||
		    (i != 0 && ranges[i - 1].first + ranges[i - 1].blocks > r->first) ||
		    hc_protected(&hc_pol, lun, r->first, r->blocks) != NULL) {
			return EINVAL;
		}
	}
	lck_mtx_lock(&hc_lock);
	if (hc_pol.force_ro || hc_pol.filevol_window || hc_pol.window) {
		lck_mtx_unlock(&hc_lock);
		return EROFS;
	}
	hc_pol.filevol_lun = lun;
	hc_pol.filevol_ranges = ranges;
	hc_pol.filevol_range_count = count;
	hc_pol.filevol_window = true;
	lck_mtx_unlock(&hc_lock);
	hc_say("ufs: own: filevol writes confined to %u userdata extents on LUN %u; all other writes remain refused\n",
	    count, lun);
	return 0;
}

/*
 * What the whitelist would say of a write of blocks at lba of lun: NULL if it would pass, the
 * reason it is refused otherwise. Made and judged only, never placed in a slot, not counted.
 */
const char *
ufshc_write_refusal(uint8_t lun, uint64_t lba, uint32_t blocks)
{
	struct hc_cmd c;

	hc_make_rw(&c, lun, 2, lba, blocks, true);
	ufs_encrypt_apply(hc_pol.encrypt, c.upiu, &c.dw0, &c.unit);
	return hc_command_refusal(&c, &hc_pol);
}
