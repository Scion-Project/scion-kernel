/*
 * The USB mass storage drop volume (drivers/usb/function/hakios.usb_msc.h, with the branches in hakios.usb_acm.h that
 * serve it) checked on this machine: tools/usb-msc-test.sh builds this under the address and undefined-behaviour
 * sanitizers, against the same headers, and runs it. No controller, no kernel, no hardware -- the computer is played
 * by hand, the way tools/usb_acm_test.c plays the serial port's host.
 *
 * What is checked:
 *   - what a computer is answered when usb_msc=1 and it enumerates: the device descriptor's identity (class per
 *     interface, the storage's PID), the configuration at both speeds walked descriptor by descriptor -- the
 *     association of the two serial interfaces, the storage interface's class 08/06/50, its bulk endpoints at the
 *     right addresses and sizes, the serial port left exactly as it was -- and the qualifier;
 *   - Bulk-Only's two class requests (GET MAX LUN, BULK RESET) and that malformed ones stall;
 *   - the SCSI command set: INQUIRY, TEST UNIT READY, READ CAPACITY, MODE SENSE 6, READ(10)/WRITE(10) including
 *     their data stages, the no-ops taken and done, and the failures -- medium not present, LBA out of range,
 *     write-protected, invalid command -- each with the sense it must report;
 *   - the unit attention cycle: one attention is reported by the next command, collected by REQUEST SENSE, and gone
 *     after that; a failing command's sense survives for REQUEST SENSE to hand back;
 *   - the Command Block Wrapper's parsing (signature, LUN, CDB length, short CDBs zero-filled) and the Command
 *     Status Wrapper's bytes;
 *   - that with usb_msc=0 nothing changed: the old configuration's length, the old device class, no storage
 *     endpoints, the class requests stalling.
 *
 * Sources: the USB Mass Storage Class Bulk-Only Transport specification (rev 1.0); the SCSI command sets named in
 * hakios.usb_msc.h. No code of any other implementation was used.
 */
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../drivers/usb/function/hakios.usb_acm.h"   /* which includes hakios.usb_msc.h */

static int checks, failures;

#define CHECK(cond, ...) do { \
	checks++; \
	if (!(cond)) { \
		failures++; \
		printf("FAIL %s:%d: ", __FILE__, __LINE__); \
		printf(__VA_ARGS__); \
		printf("\n"); \
	} \
} while (0)

static struct usbacm s;
static struct usbacm_reply r;
static uint8_t ans[256];

#define MSC_CONFIG_LEN (USBACM_CONFIG_LEN + USBMSC_IAD_LEN + USBMSC_IFACE_LEN)

static int
setup(uint8_t type, uint8_t req, uint16_t value, uint16_t index, uint16_t length)
{
	uint8_t p[8] = { type, req, (uint8_t)value, (uint8_t)(value >> 8), (uint8_t)index, (uint8_t)(index >> 8),
		         (uint8_t)length, (uint8_t)(length >> 8) };
	int a = usbacm_setup(&s, p, &r);

	if (a == USBACM_IN) {
		CHECK(r.len <= length, "IN answer %u longer than wLength %u", r.len, length);
		CHECK(!(r.len < length && r.len % USBACM_EP0_MPS == 0), "IN answer of %u to %u would need a zero-length packet",
		    r.len, length);
	}
	return a;
}

/* ---- enumeration with the storage interface ---- */

static void
check_msc_config(const uint8_t *d, size_t n, bool hs, uint8_t type)
{
	size_t at = 9;                 /* past the configuration header, checked just above */
	int interfaces = 0, endpoints = 0, cur = -1, want_eps = 0;
	bool iad = false, msc = false, notify = false, acm_bulk = false;
	uint16_t bulk = hs ? USBMSC_HS_BULK : USBMSC_FS_BULK;

	CHECK(n == MSC_CONFIG_LEN, "configuration length %zu, wanted %d", n, MSC_CONFIG_LEN);
	if (n != MSC_CONFIG_LEN) {
		return;
	}
	CHECK(d[0] == 9 && d[1] == type, "configuration header %u %u", d[0], d[1]);
	CHECK((size_t)(d[2] | d[3] << 8) == n, "wTotalLength %u", d[2] | d[3] << 8);
	CHECK(d[4] == 3 && d[5] == 1, "bNumInterfaces %u, value %u", d[4], d[5]);
	while (at < n) {
		uint8_t len = d[at], t = d[at + 1];

		CHECK(len >= 2 && at + len <= n, "descriptor at %zu runs past the end (%u)", at, len);
		if (len < 2 || at + len > n) {
			return;
		}
		if (t == 11) {
			/* the interface association: interfaces 0 and 1 together are the CDC ACM function */
			CHECK(!iad && at == 9, "the association at %zu", at);
			CHECK(len == 8 && d[at + 2] == 0 && d[at + 3] == 2, "association covers %u..%u", d[at + 2], d[at + 3] + d[at + 2] - 1);
			CHECK(d[at + 4] == 0x02 && d[at + 5] == 0x02 && d[at + 6] == 0x00, "association is not CDC ACM (%u/%u/%u)",
			    d[at + 4], d[at + 5], d[at + 6]);
			iad = true;
		} else if (t == 4) {
			CHECK(endpoints == want_eps, "interface %d had %d endpoints, said %d", cur, endpoints, want_eps);
			cur = d[at + 2];
			CHECK(cur == interfaces, "interface number %d, expected %d", cur, interfaces);
			want_eps = d[at + 4];
			endpoints = 0;
			interfaces++;
			if (cur == 0) {
				CHECK(d[at + 5] == 0x02 && d[at + 6] == 0x02, "interface 0 is not CDC ACM (%u/%u)", d[at + 5], d[at + 6]);
			} else if (cur == 1) {
				CHECK(d[at + 5] == 0x0a && d[at + 6] == 0x00, "interface 1 is not CDC data (%u/%u)", d[at + 5], d[at + 6]);
			} else if (cur == 2) {
				msc = true;
				CHECK(d[at + 5] == 0x08 && d[at + 6] == 0x06 && d[at + 7] == 0x50, "interface 2 is not MSC/BOT (%u/%u/%u)",
				    d[at + 5], d[at + 6], d[at + 7]);
				CHECK(want_eps == 2, "the storage interface has %d endpoints", want_eps);
			}
		} else if (t == 5) {
			uint8_t ep = d[at + 2], attr = d[at + 3];
			uint16_t mps = (uint16_t)(d[at + 4] | d[at + 5] << 8);

			CHECK(len == 7, "endpoint length %u", len);
			endpoints++;
			if (cur == 0) {
				CHECK(ep == USBACM_EP_NOTIFY && attr == 3 && mps == 16, "notify endpoint %02x %u %u", ep, attr, mps);
				notify = true;
			} else if (cur == 1) {
				CHECK((ep == USBACM_EP_OUT || ep == USBACM_EP_IN) && attr == 2 && mps == bulk, "serial bulk %02x %u %u",
				    ep, attr, mps);
				if (ep == USBACM_EP_OUT) acm_bulk = true; else CHECK(acm_bulk, "bulk IN before OUT");
			} else if (cur == 2) {
				CHECK((ep == USBMSC_EP_OUT || ep == USBMSC_EP_IN) && attr == 2 && mps == bulk, "storage bulk %02x %u %u",
				    ep, attr, mps);
			}
		} else if (t == 0x24) {
			CHECK(cur == 0, "a functional descriptor outside interface 0");
		} else {
			CHECK(false, "unexpected descriptor type %u at %zu", t, at);
		}
		at += len;
	}
	CHECK(interfaces == 3 && iad && msc && notify, "%d interfaces, association %d, storage %d, notify %d",
	    interfaces, iad, msc, notify);
	CHECK(endpoints == 0 || cur == 2, "the last interface's endpoints counted");
}

static void
enumerate_msc(bool hs)
{
	usbacm_init(&s);
	s.msc = true;
	s.high_speed = hs;

	CHECK(setup(0x80, 0x06, 0x0100, 0, 64) == USBACM_IN && r.len == 18, "the device descriptor");
	CHECK(r.data[4] == 0x00 && r.data[5] == 0x00 && r.data[6] == 0x00, "the class is not per-interface (%02x %02x %02x)",
	    r.data[4], r.data[5], r.data[6]);
	CHECK(r.data[8] == (USBACM_VID & 0xff) && r.data[9] == (USBACM_VID >> 8), "the VID changed");
	CHECK(r.data[10] == (USBMSC_PID & 0xff) && r.data[11] == (USBMSC_PID >> 8), "the PID is not the storage's");

	/* the configuration, first short then whole -- both speeds, type 2 here and type 7 for the other */
	CHECK(setup(0x80, 0x06, 0x0200, 0, 9) == USBACM_IN && r.len == 9, "the configuration's first 9 bytes");
	CHECK(setup(0x80, 0x06, 0x0200, 0, MSC_CONFIG_LEN) == USBACM_IN, "the configuration at full length");
	check_msc_config(r.data, r.len, hs, 2);
	CHECK(setup(0x80, 0x06, 0x0700, 0, MSC_CONFIG_LEN) == USBACM_IN, "the configuration at the other speed");
	check_msc_config(r.data, r.len, !hs, 7);

	/* the qualifier carries the same identity */
	CHECK(setup(0x80, 0x06, 0x0600, 0, 10) == USBACM_IN && r.len == 10, "the qualifier");
	CHECK(r.data[4] == 0 && r.data[5] == 0 && r.data[6] == 0, "the qualifier's class (%02x %02x %02x)", r.data[4], r.data[5], r.data[6]);
	CHECK(r.data[10] == (USBMSC_PID & 0xff) && r.data[11] == (USBMSC_PID >> 8), "the qualifier's PID");

	/* address, configure, then Bulk-Only's requests */
	CHECK(setup(0x00, 0x05, 37, 0, 0) == USBACM_STATUS, "SET_ADDRESS");
	CHECK(setup(0x00, 0x09, 1, 0, 0) == USBACM_STATUS, "SET_CONFIGURATION");
	CHECK(s.config == 1, "configured");

	uint8_t lun = 0xff;

	CHECK(usbmsc_class_setup((const uint8_t[]){ 0xa1, 0xfe, 0, 0, 2, 0, 1, 0 }, &lun) == MSC_CLASS_IN && lun == 0,
	    "GET MAX LUN answers one LUN");
	CHECK(setup(0xa1, 0xfe, 0, 2, 1) == USBACM_IN && r.len == 1 && r.data[0] == 0, "GET MAX LUN over ep0");
	CHECK(setup(0x21, 0xff, 0, 2, 0) == USBACM_STATUS, "BULK RESET over ep0");
	CHECK(setup(0xa1, 0xfe, 0, 2, 2) == USBACM_STALL, "a GET MAX LUN of the wrong length stalls");
	CHECK(setup(0xa1, 0xff, 0, 2, 0) == USBACM_STALL, "a BULK RESET that asks for data stalls");
	CHECK(setup(0xc2, 0x30, 0, 2, 0) == USBACM_STALL, "a vendor request to interface 2 stalls");

	/* the storage's endpoints behave like any other for halts, and interface 2 exists */
	CHECK(setup(0x02, 0x01, 0, USBMSC_EP_OUT, 0) == USBACM_STATUS && (r.effects & USBACM_EFF_CLEAR_HALT), "clearing OUT's halt");
	CHECK(setup(0x02, 0x03, 0, USBMSC_EP_IN, 0) == USBACM_STATUS && (r.effects & USBACM_EFF_HALT), "halting IN");
	CHECK(setup(0x81, 0x0a, 0, 2, 1) == USBACM_IN && r.data[0] == 0, "GET_INTERFACE 2");
	CHECK(setup(0x81, 0x0a, 0, 3, 1) == USBACM_STALL, "there is no interface 3");
	CHECK(setup(0x01, 0x0b, 0, 2, 0) == USBACM_STATUS, "SET_INTERFACE 2");

	/* the serial port still works beside it */
	CHECK(setup(0xa1, 0x21, 0, 0, 7) == USBACM_IN && r.len == 7, "GET_LINE_CODING beside the storage");
	CHECK(setup(0x80, 0x06, 0x0300, 1, 64) == USBACM_IN, "the product string beside the storage");
}

/* nothing changed when usb_msc=0 */
static void
enumerate_plain(void)
{
	usbacm_init(&s);
	s.high_speed = true;

	CHECK(setup(0x80, 0x06, 0x0100, 0, 18) == USBACM_IN && r.data[4] == 0x02, "the plain device class");
	CHECK(setup(0x80, 0x06, 0x0200, 0, 300) == USBACM_IN && r.len == USBACM_CONFIG_LEN, "the plain configuration's length %u",
	    (unsigned)r.len);
	CHECK(usbacm_has_ep(&s, USBMSC_EP_OUT) == 0 && usbacm_has_ep(&s, USBMSC_EP_IN) == 0, "no storage endpoints");
	CHECK(setup(0xa1, 0xfe, 0, 2, 1) == USBACM_STALL, "GET MAX LUN stalls without the storage");
	CHECK(setup(0x02, 0x01, 0, USBMSC_EP_OUT, 0) == USBACM_STALL, "a halt of an endpoint there is not stalls");
}

/* ---- the SCSI command set ---- */

static struct msc_volume vol;

static void
vol_init(bool present, uint64_t blocks)
{
	memset(&vol, 0, sizeof(vol));
	vol.blocks = blocks;
	vol.present = present;
}

static void
cdb10(uint8_t cdb[16], uint8_t opcode, uint32_t lba, uint16_t blocks)
{
	memset(cdb, 0, 16);
	cdb[0] = opcode;
	cdb[2] = (uint8_t)(lba >> 24);
	cdb[3] = (uint8_t)(lba >> 16);
	cdb[4] = (uint8_t)(lba >> 8);
	cdb[5] = (uint8_t)lba;
	cdb[7] = (uint8_t)(blocks >> 8);
	cdb[8] = (uint8_t)blocks;
}

static void
run(const uint8_t cdb[16], size_t cap, struct msc_result *res)
{
	usb_msc_scsi(&vol, cdb, ans, cap, res);
}

/* one command with no operands */
static void
run_op(uint8_t opcode, size_t cap, struct msc_result *res)
{
	uint8_t cdb[16] = { 0 };

	cdb[0] = opcode;
	run(cdb, cap, res);
}

static void
scsi_matrix(void)
{
	struct msc_result res;
	uint8_t cdb[16];

	/* INQUIRY: a removable direct-access block device */
	vol_init(true, 2048);
	memset(cdb, 0, sizeof(cdb));
	cdb[0] = MSC_INQUIRY;
	cdb[4] = 36;                            /* Windows' own: the allocation length in bytes three and four */
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_GOOD && res.phase == MSC_DATA_IN && res.data_len == 36, "INQUIRY: %d %d %u", res.status, res.phase,
	    res.data_len);
	CHECK(res.data[4] == 31 && res.data[3] == 2, "INQUIRY's additional length and format");
	CHECK(res.data[0] == 0x00, "INQUIRY type %02x", res.data[0]);
	CHECK((res.data[1] & 0x80) != 0, "INQUIRY says not removable");
	CHECK(memcmp(res.data + 8, "HakiOS  ", 8) == 0, "INQUIRY vendor \"%.*s\"", 8, res.data + 8);
	CHECK(memcmp(res.data + 16, "HakiOS Files    ", 16) == 0, "INQUIRY product");
	CHECK(memcmp(res.data + 32, "1.00", 4) == 0, "INQUIRY revision");

	/* never more than there is, never more than was asked for */
	cdb[4] = 255;
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_GOOD && res.data_len == 36, "INQUIRY for 255: %u", res.data_len);
	cdb[4] = 5;
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_GOOD && res.data_len == 5, "INQUIRY for 5: %u", res.data_len);
	cdb[1] = 1; cdb[2] = 0x80; cdb[4] = 255;
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_CHECK_CONDITION && res.sense[2] == MSC_SK_ILLEGAL_REQUEST && res.sense[12] == 0x24, "a VPD page");
	memset(cdb, 0, sizeof(cdb));
	cdb[0] = MSC_REQUEST_SENSE;
	cdb[4] = 18;
	run(cdb, sizeof(ans), &res);
	CHECK(res.data_len == 18 && res.data[0] == 0x70 && res.data[7] == 10 && res.data[2] == MSC_SK_ILLEGAL_REQUEST && res.data[12] == 0x24,
	    "REQUEST SENSE hands back the last failure");
	run(cdb, sizeof(ans), &res);
	CHECK(res.data[2] == MSC_SK_NO_SENSE && res.data[12] == 0, "and only once");
	cdb[0] = MSC_MODE_SENSE_6;
	cdb[4] = 192;
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_GOOD && res.data_len == 4 && res.data[0] == 3 && res.data[2] == 0, "MODE SENSE(6): %u", res.data_len);
	memset(cdb, 0, sizeof(cdb));
	cdb[0] = MSC_READ_FORMAT_CAP;
	cdb[8] = 252;
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_GOOD && res.data_len == 12 && res.data[3] == 8 && msc_be32(res.data + 4) == 2048 && res.data[8] == 2 &&
	    res.data[10] == 2 && res.data[11] == 0, "READ FORMAT CAPACITIES");
	memset(cdb, 0, sizeof(cdb));
	cdb[0] = MSC_START_STOP;
	cdb[4] = 1;
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_GOOD && !vol.ejected, "a start is no eject");
	cdb[4] = 2;
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_GOOD && vol.ejected, "an eject is seen");
	vol.ejected = false;

	/* TEST UNIT READY, both ways */
	run_op(MSC_TEST_UNIT_READY, sizeof(ans), &res);
	CHECK(res.status == MSC_GOOD && res.phase == MSC_NO_DATA && res.data_len == 0, "TUR with media");
	vol.present = false;
	run_op(MSC_TEST_UNIT_READY, sizeof(ans), &res);
	CHECK(res.status == MSC_CHECK_CONDITION && res.sense[2] == MSC_SK_NOT_READY && res.sense[12] == 0x3a, "TUR without media");
	CHECK(memcmp(vol.last_sense, res.sense, 18) == 0, "the failure's sense was kept for REQUEST SENSE");
	vol.present = true;

	/* READ CAPACITY */
	memset(cdb, 0, sizeof(cdb));
	cdb[0] = MSC_READ_CAPACITY;
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_GOOD && res.phase == MSC_DATA_IN && res.data_len == 8, "READ CAPACITY's shape");
	CHECK(msc_be32(res.data) == 2047 && msc_be32(res.data + 4) == 512, "READ CAPACITY says %u x %u", msc_be32(res.data),
	    msc_be32(res.data + 4));

	/* MODE SENSE 6: a header and nothing else */
	memset(cdb, 0, sizeof(cdb));
	cdb[0] = MSC_MODE_SENSE_6;
	cdb[4] = 4;
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_GOOD && res.phase == MSC_DATA_IN && res.data_len == 4, "MODE SENSE 6");
	CHECK(res.data[0] == 3 && res.data[3] == 0, "MODE SENSE 6's empty body");

	/* READ(10) and WRITE(10): the data stage's direction and size, and nothing more */
	cdb10(cdb, MSC_READ_10, 5, 4);
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_GOOD && res.phase == MSC_DATA_IN && res.data_len == 4 * 512, "READ(10): %d %u", res.phase, res.data_len);
	cdb10(cdb, MSC_WRITE_10, 0, 1);
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_GOOD && res.phase == MSC_DATA_OUT && res.data_len == 512, "WRITE(10): %d %u", res.phase, res.data_len);
	cdb10(cdb, MSC_WRITE_10, 0, 0);
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_GOOD && res.phase == MSC_NO_DATA, "a write of nothing is done");
	cdb10(cdb, MSC_READ_10, 2048, 1);   /* the first LBA past the end */
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_CHECK_CONDITION && res.sense[2] == MSC_SK_ILLEGAL_REQUEST && res.sense[12] == 0x21,
	    "a read past the end: key %02x asc %02x", res.sense[2], res.sense[12]);
	cdb10(cdb, MSC_READ_10, 0xffffffffu, 16);   /* an offset that would wrap */
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_CHECK_CONDITION, "a wrapped read is refused");
	vol.readonly = true;
	cdb10(cdb, MSC_WRITE_10, 0, 1);
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_CHECK_CONDITION && res.sense[2] == MSC_SK_DATA_PROTECT && res.sense[12] == 0x27, "a write refused");
	cdb10(cdb, MSC_READ_10, 0, 1);
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_GOOD && res.phase == MSC_DATA_IN, "reads still work write-protected");
	vol.readonly = false;

	/* the no-ops: taken and done */
	static const uint8_t noop[][16] = {
		{ MSC_MODE_SELECT_6 }, { MSC_START_STOP }, { MSC_PREVENT_ALLOW }, { MSC_SYNC_CACHE }, { MSC_VERIFY_10 },
	};

	for (size_t i = 0; i < sizeof(noop) / sizeof(noop[0]); i++) {
		run(noop[i], sizeof(ans), &res);
		CHECK(res.status == MSC_GOOD && res.phase == MSC_NO_DATA, "the no-op %02x was not taken", noop[i][0]);
	}

	/* an opcode nobody promised: invalid command */
	memset(cdb, 0, sizeof(cdb));
	cdb[0] = 0x9e;
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_CHECK_CONDITION && res.sense[2] == MSC_SK_ILLEGAL_REQUEST && res.sense[12] == 0x20,
	    "an unknown command: key %02x asc %02x", res.sense[2], res.sense[12]);

	/* with no media, the questions about the drive itself still get answered (TUR's own not-ready is checked above) */
	vol_init(false, 2048);
	static const uint8_t allowed[][16] = {
		{ MSC_INQUIRY }, { MSC_REQUEST_SENSE }, { MSC_START_STOP }, { MSC_PREVENT_ALLOW }, { MSC_MODE_SENSE_6 },
	};

	for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); i++) {
		run(allowed[i], sizeof(ans), &res);
		CHECK(res.status != MSC_CHECK_CONDITION || res.sense[12] != 0x3a, "the allowed %02x was blocked", allowed[i][0]);
	}
	cdb10(cdb, MSC_READ_10, 0, 1);
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_CHECK_CONDITION && res.sense[12] == 0x3a, "a read without media says medium not present");
	cdb[0] = MSC_READ_CAPACITY;
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_CHECK_CONDITION && res.sense[12] == 0x3a, "READ CAPACITY without media");

	/* answers too small for what is asked of them */
	vol_init(true, 2048);
	memset(cdb, 0, sizeof(cdb));
	cdb[0] = MSC_INQUIRY;
	cdb[4] = 96;
	run(cdb, 8, &res);
	CHECK(res.status == MSC_PHASE_ERROR, "INQUIRY into an 8-byte buffer");
	cdb[0] = MSC_REQUEST_SENSE;
	run(cdb, 8, &res);
	CHECK(res.status == MSC_PHASE_ERROR, "REQUEST SENSE into an 8-byte buffer");
	cdb[0] = MSC_READ_CAPACITY;
	run(cdb, 4, &res);
	CHECK(res.status == MSC_PHASE_ERROR, "READ CAPACITY into a 4-byte buffer");
}

/* ---- the unit attention cycle ---- */

static void
unit_attention(void)
{
	struct msc_result res;
	uint8_t cdb[16] = { MSC_TEST_UNIT_READY };

	vol_init(true, 2048);
	msc_attention(&vol, MSC_SK_UNIT_ATTENTION, 0x28, 0x00);   /* the media changed to what is being switched to */

	/* whatever comes next reports it once... */
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_CHECK_CONDITION && res.sense[2] == MSC_SK_UNIT_ATTENTION && res.sense[12] == 0x28,
	    "the attention was not reported: key %02x asc %02x", res.sense[2], res.sense[12]);

	/* ...REQUEST SENSE collects it... */
	memset(cdb, 0, sizeof(cdb));
	cdb[0] = MSC_REQUEST_SENSE;
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_GOOD && res.phase == MSC_DATA_IN && res.data_len == 18, "REQUEST SENSE's shape");
	CHECK(res.data[2] == MSC_SK_UNIT_ATTENTION && res.data[12] == 0x28, "REQUEST SENSE did not hand back the attention");

	/* ...and after that the device is simply itself again */
	run_op(MSC_TEST_UNIT_READY, sizeof(ans), &res);
	CHECK(res.status == MSC_GOOD, "the attention did not clear");

	/* REQUEST SENSE with none waiting: a clean NO SENSE */
	memset(cdb, 0, sizeof(cdb));
	cdb[0] = MSC_REQUEST_SENSE;
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_GOOD && res.data[2] == MSC_SK_NO_SENSE, "REQUEST SENSE without an attention");

	/* an attention outranks even the no-media refusal */
	vol.present = false;
	msc_attention(&vol, MSC_SK_UNIT_ATTENTION, 0x29, 0x00);   /* power on, or the mode was switched */
	cdb10(cdb, MSC_READ_10, 0, 1);
	run(cdb, sizeof(ans), &res);
	CHECK(res.status == MSC_CHECK_CONDITION && res.sense[2] == MSC_SK_UNIT_ATTENTION, "the attention lost its turn");
	vol.ua_key = 0;
	vol.present = true;
}

/* ---- the wrappers ---- */

static void
wrappers(void)
{
	struct msc_cbw cbw;
	uint8_t p[31], csw[13];

	memset(p, 0, sizeof(p));
	msc_put_be32(p + 0, MSC_CBW_SIG);
	usbmsc_put_le32(p + 4, 0x11223344u);   /* BOT §5.1: the wrappers' own fields are little endian */
	usbmsc_put_le32(p + 8, 512);
	p[12] = 0x00;                 /* Data-Out: the host writes; bit 7 would mean Data-In */
	p[14] = 10;
	cdb10(p + 15, MSC_WRITE_10, 3, 1);
	CHECK(msc_cbw_parse(p, &cbw), "a good CBW was refused");
	CHECK(cbw.tag == 0x11223344u && cbw.data_len == 512 && cbw.flags == 0x00 && cbw.lun == 0 && cbw.cdb_len == 10,
	    "the CBW's fields: %08x %u %u %u %u", cbw.tag, cbw.data_len, cbw.flags, cbw.lun, cbw.cdb_len);
	CHECK(cbw.cdb[0] == MSC_WRITE_10 && cbw.cdb[2] == 0 && cbw.cdb[3] == 0 && cbw.cdb[4] == 0 && cbw.cdb[5] == 3,
	    "the CBW's CDB");

	/* the direction is bmCBWFlags' bit 7 -- and nothing else (this is what a computer's INQUIRY arrives with) */
	p[12] = 0x80;
	CHECK(msc_cbw_parse(p, &cbw) && msc_cbw_in(&cbw), "Data-In was not seen");
	p[12] = 0x01;
	CHECK(msc_cbw_parse(p, &cbw) && !msc_cbw_in(&cbw), "a reserved bit was taken for Data-In");
	p[12] = 0x00;

	/* a six byte command arrives whole, the rest of the wrapper's CDB field zero */
	memset(p, 0, sizeof(p));
	msc_put_be32(p + 0, MSC_CBW_SIG);
	p[14] = 6;
	p[15] = MSC_INQUIRY;
	p[19] = 96;
	CHECK(msc_cbw_parse(p, &cbw) && cbw.cdb_len == 6 && cbw.cdb[0] == MSC_INQUIRY && cbw.cdb[4] == 96 && cbw.cdb[5] == 0,
	    "a short CDB");

	p[0] = 'X';
	CHECK(!msc_cbw_parse(p, &cbw), "a wrong signature was taken");
	msc_put_be32(p + 0, MSC_CBW_SIG);
	p[13] = 1;
	CHECK(!msc_cbw_parse(p, &cbw), "a second LUN was taken");
	p[13] = 0;
	p[14] = 0;
	CHECK(!msc_cbw_parse(p, &cbw), "an empty CDB was taken");
	p[14] = 17;
	CHECK(!msc_cbw_parse(p, &cbw), "an overlong CDB was taken");

	msc_csw_build(csw, 0x11223344u, 0, MSC_CSW_GOOD);
	CHECK(csw[0] == 'U' && csw[1] == 'S' && csw[2] == 'B' && csw[3] == 'S', "the CSW's signature");
	CHECK(msc_le32(csw + 4) == 0x11223344u && msc_le32(csw + 8) == 0 && csw[12] == MSC_CSW_GOOD, "a good CSW");
	msc_csw_build(csw, 7, 512, MSC_CSW_FAILED);
	CHECK(msc_le32(csw + 8) == 512 && csw[12] == MSC_CSW_FAILED, "a failed CSW with a residue");
}

/* ---- the FAT32's built from nothing: what a computer's own eyes would check ---- */

static int
fat_read(void *ctx, uint64_t offset, uint8_t *to, uint64_t len)
{

	memcpy(to, (const uint8_t *)ctx + offset, (size_t)len);
	return 0;
}

static void
fat32_shape(void)
{
	const uint64_t size = 64ull * 1024 * 1024;
	static uint8_t img[64 * 1024 * 1024];
	struct msc_volume vol = { .ctx = img, .read = fat_read, .write = NULL };
	struct msc_result res;
	uint8_t cdb[16], sense[64];
	uint64_t total, fat, clusters;
	const uint8_t *bpb;

	CHECK(usbmsc_fat32_format(img, size), "64 MB was refused as a FAT32");
	CHECK(!usbmsc_fat32_format(img, 8ull * 1024 * 1024), "8 MB passed FAT32's cluster floor");
	CHECK(!usbmsc_fat32_format(img, size + 1), "a size that is not whole sectors was taken");
	usbmsc_fat32_format(img, size);            /* the two refusals above wrote nothing they keep; rebuild */

	bpb = img;
	CHECK(bpb[0] == 0xEB && bpb[1] == 0x58 && bpb[2] == 0x90, "the boot sector's jump");
	CHECK(memcmp(bpb + 3, "MSDOS5.0", 8) == 0, "the OEM name");
	CHECK(bpb[11] == 0x00 && bpb[12] == 0x02, "bytes per sector is not 512");
	CHECK(bpb[13] == 1, "sectors per cluster is not 1");
	CHECK(bpb[14] == 32 && bpb[15] == 0, "the reserved sector count is not 32");
	CHECK(bpb[16] == 2, "there are not two FATs");
	CHECK(bpb[21] == 0xf8 && bpb[22] == 0 && bpb[23] == 0, "the media descriptor, or a 16-bit FAT size");
	CHECK(bpb[17] == 0 && bpb[18] == 0 && bpb[19] == 0 && bpb[20] == 0, "FAT12/16 fields that must be zero");
	CHECK(memcmp(img + 6 * 512, bpb, 512) == 0, "the backup boot sector differs from the first");

	total = (uint64_t)bpb[32] | (uint64_t)bpb[33] << 8 | (uint64_t)bpb[34] << 16 | (uint64_t)bpb[35] << 24;
	fat = (uint64_t)bpb[36] | (uint64_t)bpb[37] << 8 | (uint64_t)bpb[38] << 16 | (uint64_t)bpb[39] << 24;
	clusters = total - 32 - 2 * fat;
	CHECK(total == size / 512, "the total sector count: %llu", (unsigned long long)total);
	CHECK(fat != 0 && fat * 2 + 32 < total, "the FATs' size: %llu sectors", (unsigned long long)fat);
	CHECK(clusters >= 65525, "the cluster count is below FAT32's floor: %llu", (unsigned long long)clusters);
	CHECK(fat * 512 >= (clusters + 2) * 4, "the FATs do not hold every cluster: %llu vs %llu",
	    (unsigned long long)fat, (unsigned long long)((clusters * 4 + 511) / 512));

	CHECK(bpb[44] == 2 && bpb[45] == 0 && bpb[46] == 0 && bpb[47] == 0, "the root directory is not in cluster 2");
	CHECK(bpb[48] == 1 && bpb[49] == 0, "the FSInfo sector is not the second");
	CHECK(bpb[50] == 6 && bpb[51] == 0, "the backup boot sector is not the seventh");
	CHECK(bpb[64] == 0x80 && bpb[66] == 0x29, "the drive number or its signature");
	CHECK(memcmp(bpb + 71, "HAKIOS     ", 11) == 0 && memcmp(bpb + 82, "FAT32   ", 8) == 0, "the volume's name or file system");
	CHECK(bpb[510] == 0x55 && bpb[511] == 0xAA, "the boot sector's end signature");

	{
		const uint8_t *fi = img + 512;
		uint32_t lead = (uint32_t)fi[0] | (uint32_t)fi[1] << 8 | (uint32_t)fi[2] << 16 | (uint32_t)fi[3] << 24;
		uint32_t tail_sig = (uint32_t)fi[484] | (uint32_t)fi[485] << 8 | (uint32_t)fi[486] << 16 | (uint32_t)fi[487] << 24;
		uint32_t free_count = (uint32_t)fi[488] | (uint32_t)fi[489] << 8 | (uint32_t)fi[490] << 16 | (uint32_t)fi[491] << 24;
		uint32_t next_free = (uint32_t)fi[492] | (uint32_t)fi[493] << 8 | (uint32_t)fi[494] << 16 | (uint32_t)fi[495] << 24;
		uint32_t tail = (uint32_t)fi[508] | (uint32_t)fi[509] << 8 | (uint32_t)fi[510] << 16 | (uint32_t)fi[511] << 24;

		CHECK(lead == 0x41615252u && tail_sig == 0x61417272u, "the FSInfo's signatures");
		CHECK(free_count == (uint32_t)(clusters - 1), "the FSInfo's free count: %u of %llu", free_count,
		    (unsigned long long)(clusters - 1));
		CHECK(next_free == 3, "the FSInfo's next free cluster");
		CHECK(tail == 0xaa550000u, "the FSInfo's tail");
	}

	for (int f = 0; f < 2; f++) {
		const uint8_t *fatp = img + (32 + (uint64_t)f * fat) * 512;

		CHECK(fatp[0] == 0xf8 && fatp[1] == 0xff && fatp[2] == 0xff && fatp[3] == 0x0f, "FAT %d's entry 0", f);
		CHECK(msc_le32(fatp + 8) == 0x0fffffffu, "FAT %d: the root directory's cluster is free", f);
		CHECK(fatp[4] == 0xff && fatp[5] == 0xff && fatp[6] == 0xff && fatp[7] == 0x0f, "FAT %d's entry 1", f);
		CHECK(fatp[100] == 0 && fatp[4 * (clusters - 1)] == 0, "FAT %d marks a cluster used that is free", f);
	}

	/* cluster 2's first sector is the root directory: zero is an empty one */
	{
		const uint8_t *root = img + (32 + 2 * fat) * 512;
		bool zero = true;

		CHECK(memcmp(root, "HAKIOS     ", 11) == 0 && root[11] == 8, "the volume label");
		for (uint32_t i = 32; i < 512; i++) {
			zero = zero && root[i] == 0;
		}
		CHECK(zero, "the root directory is not empty");
	}

	/* and the whole thing reads back through the SCSI path the kernel itself uses */
	vol.present = true;
	vol.blocks = size / 512;
	memset(cdb, 0, sizeof(cdb));
	cdb[0] = MSC_READ_CAPACITY;
	usb_msc_scsi(&vol, cdb, sense, sizeof(sense), &res);
	CHECK(res.status == MSC_GOOD && res.phase == MSC_DATA_IN && res.data_len == 8, "READ CAPACITY on the built volume");
	CHECK(msc_be32(res.data) == (uint32_t)(total - 1) && msc_be32(res.data + 4) == 512, "READ CAPACITY's numbers");

	cdb[0] = MSC_READ_10;
	cdb[1] = 0;                                /* LUN 0 */
	cdb[2] = 0; cdb[3] = 0; cdb[4] = 0; cdb[5] = 0;     /* LBA 0: the boot sector */
	cdb[7] = 0; cdb[8] = 1;                    /* one sector */
	usb_msc_scsi(&vol, cdb, sense, sizeof(sense), &res);
	CHECK(res.status == MSC_GOOD && res.phase == MSC_DATA_IN && res.data_len == 512, "READ(10) of sector 0");
	{
		uint8_t got[512];

		CHECK(vol.read(vol.ctx, 0, got, 512) == 0 && memcmp(got, img, 512) == 0, "sector 0 reads back whole");
		CHECK(got[510] == 0x55 && got[511] == 0xAA, "the read-back sector ends as it should");
	}

	cdb[2] = 0; cdb[3] = 0; cdb[4] = 0; cdb[5] = 1;     /* LBA 1: the FSInfo */
	usb_msc_scsi(&vol, cdb, sense, sizeof(sense), &res);
	CHECK(res.status == MSC_GOOD && res.phase == MSC_DATA_IN, "READ(10) of the FSInfo's sector");
	{
		uint8_t got[512];

		(void)vol.read(vol.ctx, 512, got, 512);
		CHECK(got[0] == 0x52 && got[1] == 0x52 && got[2] == 0x61 && got[3] == 0x41, "the FSInfo reads back with its lead signature");
	}
}

/* ---- what the wire carries for each outcome (BOT 6.7) ---- */

static struct msc_plan
plan_of(uint8_t flags, uint32_t len, const uint8_t cdb[16])
{
	struct msc_cbw cbw = { .data_len = len, .flags = flags };
	struct msc_result res;
	struct msc_plan p;

	memcpy(cbw.cdb, cdb, 16);
	run(cdb, sizeof(ans), &res);
	msc_plan(&cbw, &res, &p);
	return p;
}

static void
plans(void)
{
	struct msc_plan p;
	uint8_t cdb[16] = { MSC_INQUIRY, 0, 0, 0, 255 };

	vol_init(true, 2048);
	p = plan_of(0x80, 255, cdb);
	CHECK(p.in && p.move == 36 && p.residue == 219 && p.status == MSC_CSW_GOOD, "a short INQUIRY");
	p = plan_of(0, 0, (const uint8_t[16]){ MSC_TEST_UNIT_READY });
	CHECK(!p.in && !p.out && p.status == MSC_CSW_GOOD && p.residue == 0, "TUR");
	cdb10(cdb, MSC_READ_10, 0, 8);
	p = plan_of(0x80, 4096, cdb);
	CHECK(p.in && p.move == 4096 && p.residue == 0 && p.status == MSC_CSW_GOOD, "a read");
	p = plan_of(0x80, 512, cdb);
	CHECK(p.in && p.move == 0 && p.status == MSC_CSW_PHASE, "a read longer than its wrapper");
	p = plan_of(0x00, 4096, cdb);
	CHECK(p.out && !p.keep && p.move == 4096 && p.status == MSC_CSW_PHASE, "a read said to be a write");
	p = plan_of(0, 0, cdb);
	CHECK(!p.in && !p.out && p.status == MSC_CSW_PHASE, "a read without a data stage");
	cdb10(cdb, MSC_WRITE_10, 0, 8);
	p = plan_of(0x00, 4096, cdb);
	CHECK(p.out && p.keep && p.move == 4096 && p.residue == 0 && p.status == MSC_CSW_GOOD, "a write");
	vol.present = false;
	p = plan_of(0x00, 4096, cdb);
	CHECK(p.out && !p.keep && p.move == 4096 && p.residue == 4096 && p.status == MSC_CSW_FAILED, "a write without media is taken in and dropped");
	p = plan_of(0x80, 8, (const uint8_t[16]){ MSC_READ_CAPACITY });
	CHECK(p.in && p.move == 0 && p.residue == 8 && p.status == MSC_CSW_FAILED, "a refused read ends with an empty packet");
	CHECK(vol.last_sense[2] == MSC_SK_NOT_READY && vol.last_sense[12] == 0x3a, "and its reason waits");
}

/* an image for the FAT reader's test and for fsck: usb_msc_test --image FILE MB */
static int
write_image(const char *path, unsigned mb)
{
	uint64_t size = (uint64_t)mb << 20;
	uint8_t *img = calloc(1, size);
	FILE *f = fopen(path, "wb");
	int ok = img != NULL && f != NULL && usbmsc_fat32_format(img, size) && fwrite(img, 1, size, f) == size;

	if (f != NULL) {
		ok = fclose(f) == 0 && ok;
	}
	free(img);
	return ok ? 0 : 1;
}

int
main(int argc, char **argv)
{
	if (argc == 4 && strcmp(argv[1], "--image") == 0) {
		return write_image(argv[2], (unsigned)atoi(argv[3]));
	}
	plans();
	enumerate_msc(true);
	enumerate_msc(false);
	enumerate_plain();
	scsi_matrix();
	unit_attention();
	wrappers();
	fat32_shape();
	printf("usb_msc_test: %d checks, %d failures\n", checks, failures);
	return failures != 0;
}