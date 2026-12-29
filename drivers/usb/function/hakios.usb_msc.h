/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.usb_msc.h: the USB Mass Storage Bulk-Only Transport function's descriptors, its command/status wrappers, the
 * SCSI command set, and the pure logic that answers them. drivers/usb/function/hakios.usb_msc.c runs this on the
 * controller's bulk endpoints; tools/usb_msc_test.c checks it on the build machine by playing the computer, with no
 * controller in sight.
 *
 * The device takes a third interface beside the serial port (hakios.usb_acm.h): class 08 (mass storage), subclass 06
 * (SCSI transparent command set), protocol 50 (Bulk-Only). Interface 2's bulk OUT 0x03 and bulk IN 0x83 are the same
 * physical endpoints the boot disk uses (hakios.usb_disk.c), which only takes them with usb_disk=1; this one is
 * usb_msc=1, and the two are never on together. Windows binds its own usbstor.sys to the interface: nothing to install
 * on the computer, it is just a removable disk.
 *
 * The backing store is a FAT volume's sectors, served from a buffer hakios.usb_msc.c keeps. This header moves bytes and
 * speaks SCSI only, so every branch of it can be tried without hardware.
 *
 * Sources: the USB Mass Storage Class Bulk-Only Transport specification (rev 1.0); the SCSI Primary Commands and SCSI
 * Block Commands command sets. No code of any other implementation was used.
 */
#ifndef _HAKIOS_USB_MSC_H_
#define _HAKIOS_USB_MSC_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#if defined(KERNEL)
#include <libkern/libkern.h>
#else
#include <string.h>
#endif

#define USBMSC_VID        0x1209   /* pid.codes' test VID, the same one the console wears */
#define USBMSC_PID        0x0003   /* a third identity: the serial port, the boot disk, the file drop */
#define USBMSC_EP_OUT     0x03     /* interface 2's bulk endpoints, where the boot disk's were */
#define USBMSC_EP_IN      0x83
#define USBMSC_HS_BULK    512
#define USBMSC_FS_BULK    64

#define USBMSC_BLOCK      512u     /* the volume's sector size, FAT32's own */

/* the SCSI operation codes answered */
enum {
	MSC_TEST_UNIT_READY = 0x00,
	MSC_REQUEST_SENSE   = 0x03,
	MSC_INQUIRY         = 0x12,
	MSC_MODE_SELECT_6   = 0x15,
	MSC_START_STOP      = 0x1b,
	MSC_PREVENT_ALLOW   = 0x1e,
	MSC_MODE_SENSE_6    = 0x1a,
	MSC_READ_FORMAT_CAP = 0x23,
	MSC_READ_CAPACITY   = 0x25,
	MSC_READ_10         = 0x28,
	MSC_WRITE_10        = 0x2a,
	MSC_VERIFY_10       = 0x2f,
	MSC_SYNC_CACHE      = 0x35,
};

/* sense keys: the low nibble of byte 2 of the fixed-format sense data */
enum {
	MSC_SK_NO_SENSE        = 0x0,
	MSC_SK_NOT_READY       = 0x2,
	MSC_SK_ILLEGAL_REQUEST = 0x5,
	MSC_SK_UNIT_ATTENTION  = 0x6,
	MSC_SK_DATA_PROTECT    = 0x7,
};

/*
 * Command Block Wrapper: thirty-one bytes, its numbers little endian on the wire. flags bit 7: 1 the data goes to the
 * computer (a read), 0 it comes from it (a write).
 */
struct msc_cbw {
	uint32_t signature;            /* MSC_CBW_SIG */
	uint32_t tag;
	uint32_t data_len;             /* bytes of the data stage; 0 for the commands that have none */
	uint8_t  flags;
	uint8_t  lun;
	uint8_t  cdb_len;
	uint8_t  cdb[16];
};

/* Command Status Wrapper: thirteen bytes, the same endianness. */
struct msc_csw {
	uint32_t signature;            /* MSC_CSW_SIG */
	uint32_t tag;
	uint32_t data_residue;         /* bytes of the data stage that were not moved */
	uint8_t  status;
};

#define MSC_CBW_SIG       0x55534243u   /* "USBC", big-endian exactly as it lies on the wire */
#define MSC_CSW_SIG       0x55534253u   /* "USBS" */
#define MSC_CSW_GOOD      0
#define MSC_CSW_FAILED    1
#define MSC_CSW_PHASE     2

/* the volume's sectors. read and write len bytes at offset, 0 when they moved; hakios.usb_msc.c provides them. */
typedef int (*msc_read_fn)(void *ctx, uint64_t offset, uint8_t *to, uint64_t len);
typedef int (*msc_write_fn)(void *ctx, uint64_t offset, const uint8_t *from, uint64_t len);

struct msc_volume {
	void        *ctx;
	msc_read_fn  read;
	msc_write_fn write;
	uint64_t     blocks;           /* how many USBMSC_BLOCK-byte blocks the volume holds */
	bool         present;          /* media present: false while charging, true while files are being sent */
	bool         readonly;         /* never for the drop volume; kept for write-protect and START STOP */
	/* a unit attention waiting to be reported once (power-on, or the media came or went): the next command gives it */
	uint8_t      ua_key;           /* 0: none waiting */
	uint8_t      ua_asc, ua_ascq;
	uint8_t      last_sense[18];   /* the last failure's sense, until REQUEST SENSE collects it; all zero: none */
	bool         ejected;          /* the computer ejected the volume (START STOP UNIT, LoEj): hakios.usb_msc.c acts on it */
};

/* what one command's answer asks of the controller next */
enum msc_phase {
	MSC_NO_DATA,                   /* no data stage: the status goes at once */
	MSC_DATA_IN,                   /* send res.data_len bytes from res.data, then the status */
	MSC_DATA_OUT,                  /* take res.data_len bytes into the volume, then the status */
};

enum msc_status {
	MSC_GOOD,                      /* completed */
	MSC_CHECK_CONDITION,           /* failed: res.sense holds why */
	MSC_PHASE_ERROR,               /* the data stage did not match the command */
};

struct msc_result {
	enum msc_status  status;
	enum msc_phase   phase;
	uint32_t         data_len;     /* bytes to send (DATA_IN) or to expect (DATA_OUT) */
	const uint8_t    *data;        /* DATA_IN's bytes */
	uint8_t          sense[18];    /* valid when status is MSC_CHECK_CONDITION */
};

/*
 * Big-endian readers and writers: the SCSI side's own order -- a command's LBA and a READ CAPACITY's answer lie in
 * this order. The wrappers' fields (BOT §5.1, §5.2: "LSB (byte 0) first") are the other kind, below.
 */
static inline uint32_t
msc_be32(const uint8_t *p)
{
	return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static inline void
msc_put_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

/* little-endian readers and writers: BOT's wrappers AND the volume's own structures both lie in this order */
static inline uint32_t
msc_le32(const uint8_t *p)
{
	return ((uint32_t)p[3] << 24) | ((uint32_t)p[2] << 16) | ((uint32_t)p[1] << 8) | p[0];
}

static inline void
usbmsc_put_le16(uint8_t *p, uint16_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
}

static inline void
usbmsc_put_le32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(uint32_t)(v >> 24);
}

/* a fixed-format sense (SPC): the key in byte 2's low nibble, ASC in 12, ASCQ in 13, eighteen bytes whole */
static inline void
msc_sense_set(uint8_t out[18], uint8_t key, uint8_t asc, uint8_t ascq)
{
	memset(out, 0, 18);
	out[0] = 0x70;                  /* current errors, fixed format */
	out[2] = (uint8_t)(key & 0x0f);
	out[7] = 10;                    /* additional sense length: ten more bytes follow */
	out[12] = asc;
	out[13] = ascq;
}

/* a unit attention to be reported by the next command: 0x29/0 power on, 0x28/0 the media changed */
static inline void
msc_attention(struct msc_volume *vol, uint8_t key, uint8_t asc, uint8_t ascq)
{
	vol->ua_key = key;
	vol->ua_asc = asc;
	vol->ua_ascq = ascq;
}

/* fail a command: the sense goes out with it and is kept for REQUEST SENSE to hand back afterwards */
static inline void
msc_fail(struct msc_volume *vol, struct msc_result *res, uint8_t key, uint8_t asc, uint8_t ascq)
{
	msc_sense_set(res->sense, key, asc, ascq);
	memcpy(vol->last_sense, res->sense, sizeof(res->sense));
	res->status = MSC_CHECK_CONDITION;
}

/*
 * One SCSI command. res says what the controller does next -- a data stage's direction and length, or none -- and on
 * failure the sense to report. Only the CDB is looked at; the tag and the wrapper's length are hakios.usb_msc.c's.
 * buf is where an INQUIRY/MODE SENSE/READ CAPACITY answer is built, at least cap bytes; res.data points into it.
 */
static inline void
usb_msc_scsi(struct msc_volume *vol, const uint8_t cdb[16], uint8_t *buf, size_t cap, struct msc_result *res)
{
	uint8_t opcode = cdb[0];

	memset(res, 0, sizeof(*res));
	res->status = MSC_GOOD;

	/* a unit attention fails the next command, once; INQUIRY never reports it, REQUEST SENSE hands it over itself */
	if (vol->ua_key != 0 && opcode != MSC_REQUEST_SENSE && opcode != MSC_INQUIRY) {
		msc_fail(vol, res, vol->ua_key, vol->ua_asc, vol->ua_ascq);
		vol->ua_key = 0;
		return;
	}

	if (!vol->present && opcode != MSC_INQUIRY && opcode != MSC_REQUEST_SENSE && opcode != MSC_TEST_UNIT_READY &&
	    opcode != MSC_START_STOP && opcode != MSC_PREVENT_ALLOW && opcode != MSC_MODE_SENSE_6) {
		/* no media while charging: anything that would touch the volume says so */
		msc_fail(vol, res, MSC_SK_NOT_READY, 0x3a, 0x00);   /* medium not present */
		return;
	}

	switch (opcode) {
	case MSC_TEST_UNIT_READY:
		if (!vol->present) {
			msc_fail(vol, res, MSC_SK_NOT_READY, 0x3a, 0x00);
		}
		break;

	case MSC_REQUEST_SENSE: {
		uint32_t want = cdb[4];                       /* the allocation length; zero means the standard eighteen */

		if (cap < 18) {
			res->status = MSC_PHASE_ERROR;
			break;
		}
		if (vol->ua_key != 0) {
			msc_sense_set(buf, vol->ua_key, vol->ua_asc, vol->ua_ascq);
			vol->ua_key = 0;
		} else if (vol->last_sense[0] != 0) {
			memcpy(buf, vol->last_sense, 18);
		} else {
			msc_sense_set(buf, MSC_SK_NO_SENSE, 0, 0);
		}
		memset(vol->last_sense, 0, sizeof(vol->last_sense));      /* collected */
		res->phase = MSC_DATA_IN;
		res->data = buf;
		res->data_len = want == 0 || want > 18 ? 18 : want;
		break;
	}

	case MSC_INQUIRY: {
		/* a removable direct-access block device; thirty-six bytes, or fewer when the allocation length (the CDB's
		 * bytes three and four, big endian) says so */
		static const char ident[] = "HakiOS  HakiOS Files    1.00";
		uint32_t want = (uint32_t)cdb[3] << 8 | cdb[4];

		if ((cdb[1] & 1) != 0 || cdb[2] != 0) {
			msc_fail(vol, res, MSC_SK_ILLEGAL_REQUEST, 0x24, 0x00);   /* no vital product data pages here */
			break;
		}
		if (cap < 36) {
			res->status = MSC_PHASE_ERROR;
			break;
		}
		memset(buf, 0, 36);
		buf[1] = 0x80;                            /* removable media */
		buf[2] = 0x04;                            /* SPC-2 */
		buf[3] = 0x02;                            /* the response's data format */
		buf[4] = 31;                              /* the bytes that follow this one */
		memcpy(buf + 8, ident, 28);
		res->phase = MSC_DATA_IN;
		res->data = buf;
		res->data_len = want == 0 || want > 36 ? 36 : want;
		break;
	}

	case MSC_MODE_SENSE_6: {
		/* a mode parameter header and nothing else: no pages, no block descriptor */
		uint32_t want = cdb[4];

		if (cap < 4) {
			res->status = MSC_PHASE_ERROR;
			break;
		}
		memset(buf, 0, 4);
		buf[0] = 3;                               /* the bytes that follow this one */
		buf[2] = vol->readonly ? 0x80 : 0;
		res->phase = MSC_DATA_IN;
		res->data = buf;
		res->data_len = want == 0 || want > 4 ? 4 : want;
		break;
	}

	case MSC_READ_FORMAT_CAP: {
		/* one descriptor: formatted media of so many blocks (Windows asks this of every removable disk) */
		uint32_t want = (uint32_t)cdb[7] << 8 | cdb[8];

		if (cap < 12) {
			res->status = MSC_PHASE_ERROR;
			break;
		}
		memset(buf, 0, 12);
		buf[3] = 8;
		msc_put_be32(buf + 4, (uint32_t)vol->blocks);
		msc_put_be32(buf + 8, USBMSC_BLOCK);
		buf[8] = 2;                               /* formatted media */
		res->phase = MSC_DATA_IN;
		res->data = buf;
		res->data_len = want < 12 ? want : 12;
		break;
	}

	case MSC_START_STOP:
		if ((cdb[4] & 3) == 2) {
			vol->ejected = true;              /* LoEj without Start: the computer is done with the volume */
		}
		break;

	case MSC_MODE_SELECT_6:
	case MSC_PREVENT_ALLOW:
	case MSC_SYNC_CACHE:
	case MSC_VERIFY_10:
		/* taken and done: the media lock, cache flush and verify are all no-ops for a drop volume */
		break;

	case MSC_READ_CAPACITY: {
		uint64_t last = vol->blocks != 0 ? vol->blocks - 1 : 0;

		if (cap < 8) {
			res->status = MSC_PHASE_ERROR;
			break;
		}
		msc_put_be32(buf + 0, (uint32_t)last);
		msc_put_be32(buf + 4, USBMSC_BLOCK);
		res->phase = MSC_DATA_IN;
		res->data = buf;
		res->data_len = 8;
		break;
	}

	case MSC_READ_10:
	case MSC_WRITE_10: {
		uint32_t lba = msc_be32(cdb + 2);
		uint32_t blocks = (uint32_t)(((uint32_t)cdb[7] << 8) | cdb[8]);
		uint64_t at = (uint64_t)lba * USBMSC_BLOCK;
		uint64_t len = (uint64_t)blocks * USBMSC_BLOCK;

		if (blocks == 0) {
			break;                      /* nothing to move */
		}
		if (at + len > vol->blocks * USBMSC_BLOCK) {
			msc_fail(vol, res, MSC_SK_ILLEGAL_REQUEST, 0x21, 0x00);   /* LBA out of range */
			break;
		}
		if (opcode == MSC_WRITE_10 && vol->readonly) {
			msc_fail(vol, res, MSC_SK_DATA_PROTECT, 0x27, 0x00);   /* write-protected */
			break;
		}
		res->phase = opcode == MSC_READ_10 ? MSC_DATA_IN : MSC_DATA_OUT;
		res->data_len = (uint32_t)len;
		/* where the bytes go for a read, and what hakios.usb_msc.c writes for a write, is its business */
		break;
	}

	default:
		msc_fail(vol, res, MSC_SK_ILLEGAL_REQUEST, 0x20, 0x00);   /* invalid command */
		break;
	}
}

/* ---- descriptors: what a computer sees with usb_msc=1 ---- */

#define USBMSC_IAD_LEN      8    /* the two serial interfaces bound as one CDC function */
#define USBMSC_IFACE_LEN    23   /* interface 2 plus its two bulk endpoints */

/* interface 2 (mass storage, SCSI transparent command set, Bulk-Only) and its bulk endpoints; USBMSC_IFACE_LEN bytes into out */
static inline size_t
usbmsc_iface_desc(uint8_t *out, bool high_speed)
{
	uint16_t bulk = high_speed ? USBMSC_HS_BULK : USBMSC_FS_BULK;
	const uint8_t d[USBMSC_IFACE_LEN] = {
		9, 4, 2, 0, 2, 0x08, 0x06, 0x50, 0,                    /* interface 2: MSC / SCSI / BOT */
		7, 5, USBMSC_EP_OUT, 2, (uint8_t)(bulk & 0xff), (uint8_t)(bulk >> 8), 0,
		7, 5, USBMSC_EP_IN, 2, (uint8_t)(bulk & 0xff), (uint8_t)(bulk >> 8), 0,
	};

	memcpy(out, d, sizeof(d));
	return sizeof(d);
}

/*
 * The whole configuration with the storage interface added: the ACM base (usbacm_config_desc()'s bytes, base_len of
 * them) gets an interface association descriptor for its two serial interfaces -- needed once the device descriptor
 * says each interface carries its own class -- and the storage interface follows. total is base_len + 31.
 */
static inline size_t
usbmsc_config_desc(uint8_t *out, const uint8_t *acm, size_t base_len, bool high_speed, uint8_t type)
{
	const uint8_t iad[USBMSC_IAD_LEN] = { 8, 11, 0, 2, 0x02, 0x02, 0x00, 0 };   /* interfaces 0 and 1: CDC, ACM */
	uint8_t iface[USBMSC_IFACE_LEN];
	uint16_t total = (uint16_t)(base_len + USBMSC_IAD_LEN + USBMSC_IFACE_LEN);

	(void)usbmsc_iface_desc(iface, high_speed);
	memcpy(out, acm, 9);
	out[1] = type;                                   /* 2 here, 7 for "other speed" */
	out[2] = (uint8_t)(total & 0xff);
	out[3] = (uint8_t)(total >> 8);
	out[4] = 3;                                      /* bNumInterfaces: 0, 1, 2 */
	memcpy(out + 9, iad, sizeof(iad));
	memcpy(out + 9 + sizeof(iad), acm + 9, base_len - 9);
	memcpy(out + base_len + sizeof(iad), iface, sizeof(iface));
	return total;
}

/* a served device or qualifier descriptor patched for storage mode: the class is each interface's (0), the storage identity */
static inline void
usbmsc_identity_patch(uint8_t *desc, uint16_t pid)
{
	desc[4] = 0x00;                                  /* bDeviceClass */
	desc[5] = 0x00;                                  /* bDeviceSubClass */
	desc[6] = 0x00;                                  /* bDeviceProtocol */
	desc[10] = (uint8_t)(pid & 0xff);                /* idVendor stays the same */
	desc[11] = (uint8_t)(pid >> 8);                  /* idProduct: this function's own */
}

/* ---- Bulk-Only Transport's two class requests, addressed to interface 2 ---- */

enum msc_class_action {
	MSC_CLASS_IGNORE = 0,     /* not one of these: leave the answer to whoever else would */
	MSC_CLASS_STATUS,         /* taken, no data stage: the status goes at once */
	MSC_CLASS_IN,             /* send *lun (one byte), then the status */
	MSC_CLASS_STALL,
};

/*
 * GET MAX LUN answers with the number of the highest LUN: one LUN, number 0. BULK-ONLY RESET is sent by the computer
 * after enumeration and before the first command; there is nothing to reset but the toggle state, which
 * hakios.usb_msc.c does. Standard requests to interface 2 are ignored here: the gadget's generic path answers them.
 */
static inline enum msc_class_action
usbmsc_class_setup(const uint8_t p[8], uint8_t *lun)
{
	uint8_t type = p[0], req = p[1];
	uint16_t index = (uint16_t)(p[4] | p[5] << 8), length = (uint16_t)(p[6] | p[7] << 8);

	/* class requests travel to an interface (recipient 001b); wIndex says which one: always interface 2 here */
	if ((type & 0x60) == 0x00 || (type & 0x1f) != 0x01 || index != 2) {
		return MSC_CLASS_IGNORE;
	}
	if (req == 0xfe && (type & 0x80) != 0 && length == 1) {   /* GET MAX LUN */
		*lun = 0;
		return MSC_CLASS_IN;
	}
	if (req == 0xff && (type & 0x80) == 0 && length == 0) {   /* BULK-ONLY MASS STORAGE RESET */
		return MSC_CLASS_STATUS;
	}
	return MSC_CLASS_STALL;
}

/* ---- the wrappers around the commands ---- */

/* parse a thirty-one byte Command Block Wrapper; false when it is not one: wrong signature, a LUN, or an impossible CDB length */
static inline bool
msc_cbw_parse(const uint8_t p[31], struct msc_cbw *cbw)
{
	if (msc_be32(p) != MSC_CBW_SIG) {
		return false;
	}
	cbw->signature = MSC_CBW_SIG;
	cbw->tag = msc_le32(p + 4);            /* BOT §5.1: the wrappers' own fields are little endian */
	cbw->data_len = msc_le32(p + 8);
	cbw->flags = p[12];
	cbw->lun = p[13];
	cbw->cdb_len = p[14];
	if (cbw->lun != 0 || cbw->cdb_len < 1 || cbw->cdb_len > 16) {
		return false;
	}
	memset(cbw->cdb, 0, sizeof(cbw->cdb));
	memcpy(cbw->cdb, p + 15, cbw->cdb_len);
	return true;
}

/* BOT §5.1: bmCBWFlags' bit 7 is the direction -- 1 = Data-In (the device answers), 0 = Data-Out (the host writes) */
static inline bool
msc_cbw_in(const struct msc_cbw *cbw)
{
	return (cbw->flags & 0x80) != 0;
}

/* build a thirteen byte Command Status Wrapper into out; BOT §5.2: the wrapper's fields are little endian */
static inline void
msc_csw_build(uint8_t out[13], uint32_t tag, uint32_t residue, uint8_t status)
{
	msc_put_be32(out + 0, MSC_CSW_SIG);
	usbmsc_put_le32(out + 4, tag);
	usbmsc_put_le32(out + 8, residue);
	out[12] = status;
}


/*
 * What the wire has to carry for one command. The computer has said in the wrapper how many bytes the data stage has and
 * which way they go, and it waits for exactly that stage whatever the command came to: a failed or shorter read still
 * ends with a short packet (an empty one when nothing is sent), a refused write is still taken in and dropped, and only
 * then comes the status, with the residue (BOT 6.7). Without that the computer's transfer never ends.
 */
struct msc_plan {
	bool     in, out;              /* the data stage's direction; neither: the status at once */
	bool     keep;                 /* out: the bytes go to the volume, not to nowhere */
	uint32_t move;                 /* in: bytes to send (0: an empty packet); out: bytes to take in */
	uint32_t residue;
	uint8_t  status;               /* the CSW's */
};

static inline void
msc_plan(const struct msc_cbw *cbw, const struct msc_result *res, struct msc_plan *p)
{
	bool to_host = msc_cbw_in(cbw), good = res->status == MSC_GOOD;
	bool block = cbw->cdb[0] == MSC_READ_10 || cbw->cdb[0] == MSC_WRITE_10;

	memset(p, 0, sizeof(*p));
	p->residue = cbw->data_len;
	p->status = res->status == MSC_CHECK_CONDITION ? MSC_CSW_FAILED : good ? MSC_CSW_GOOD : MSC_CSW_PHASE;
	p->in = cbw->data_len != 0 && to_host;
	p->out = cbw->data_len != 0 && !to_host;
	if (good && res->phase != MSC_NO_DATA && ((res->phase == MSC_DATA_IN) != to_host ||
	    (block && res->data_len != cbw->data_len))) {
		if (block || cbw->data_len != 0) {
			p->status = MSC_CSW_PHASE;        /* the wrapper and the command disagree */
			good = false;
		}
	}
	if (p->in && good && res->phase == MSC_DATA_IN) {
		p->move = res->data_len < cbw->data_len ? res->data_len : cbw->data_len;
		p->residue = cbw->data_len - p->move;
	} else if (p->out) {
		p->move = cbw->data_len;
		p->keep = good && res->phase == MSC_DATA_OUT;
		p->residue = good ? 0 : cbw->data_len;
	}
}

/* ---- the backing store's shape: an empty FAT32 volume built from nothing ---- */

/*
 * usbmsc_fat32_format makes img (size bytes, a multiple of USBMSC_BLOCK) an empty FAT32 volume a computer mounts without
 * being asked to format one: the boot sector and its backup, an FSInfo, two FATs, and an empty root directory in cluster
 * 2. Clusters are as large as FAT32's floor of 65525 of them allows, 4 KB at most. Only the metadata is written -- what
 * lies in the data clusters stays, and with it the memory behind clusters never used stays untouched. False when size
 * cannot hold a FAT32. The fields' places: Microsoft's FAT specification (fatgen103), sections 3 to 5.
 */
static inline bool
usbmsc_fat32_format(uint8_t *img, uint64_t size)
{
	const uint64_t total = size / USBMSC_BLOCK, reserved = 32, nfats = 2;
	uint64_t fat = 0, clusters = 0;
	uint32_t spc;
	uint8_t bpb[USBMSC_BLOCK];

	if (size == 0 || (size % USBMSC_BLOCK) != 0 || total > 0xffffffffull || total < 66000) {
		return false;
	}
	for (spc = 8; spc != 0; spc /= 2) {
		/* the largest FAT ever needed at this cluster size: one entry a cluster and the two reserved ones */
		fat = (((total - reserved) / spc + 2) * 4 + USBMSC_BLOCK - 1) / USBMSC_BLOCK;
		if (total <= reserved + nfats * fat) {
			continue;
		}
		clusters = (total - reserved - nfats * fat) / spc;
		if (clusters >= 65525) {
			break;
		}
	}
	if (spc == 0) {
		return false;
	}

	/* the reserved sectors, the FATs and the root directory's cluster */
	memset(img, 0, (size_t)((reserved + nfats * fat + spc) * USBMSC_BLOCK));
	memset(bpb, 0, sizeof(bpb));
	bpb[0] = 0xeb; bpb[1] = 0x58; bpb[2] = 0x90;      /* a jump past the parameters: no boot code is run here */
	memcpy(bpb + 3, "MSDOS5.0", 8);
	usbmsc_put_le16(bpb + 11, USBMSC_BLOCK);
	bpb[13] = (uint8_t)spc;
	usbmsc_put_le16(bpb + 14, (uint16_t)reserved);
	bpb[16] = (uint8_t)nfats;
	/* 17 root entries, 19 the 16-bit total, 22 the 16-bit FAT size: zero, which is what says FAT32 */
	bpb[21] = 0xf8;                                   /* the media descriptor */
	usbmsc_put_le16(bpb + 24, 63);                    /* a geometry nobody uses */
	usbmsc_put_le16(bpb + 26, 255);
	usbmsc_put_le32(bpb + 32, (uint32_t)total);
	usbmsc_put_le32(bpb + 36, (uint32_t)fat);
	usbmsc_put_le32(bpb + 44, 2);                     /* the root directory's first cluster */
	usbmsc_put_le16(bpb + 48, 1);                     /* the FSInfo sector */
	usbmsc_put_le16(bpb + 50, 6);                     /* the boot sector's backup */
	bpb[64] = 0x80;
	bpb[66] = 0x29;
	usbmsc_put_le32(bpb + 67, 0x484b4f53);
	memcpy(bpb + 71, "HAKIOS     ", 11);
	memcpy(bpb + 82, "FAT32   ", 8);
	bpb[510] = 0x55; bpb[511] = 0xaa;
	memcpy(img, bpb, sizeof(bpb));
	memcpy(img + 6 * USBMSC_BLOCK, bpb, sizeof(bpb));

	uint8_t *fi = img + USBMSC_BLOCK;
	usbmsc_put_le32(fi + 0, 0x41615252);
	usbmsc_put_le32(fi + 484, 0x61417272);
	usbmsc_put_le32(fi + 488, (uint32_t)(clusters - 1));   /* every cluster free but the root's own */
	usbmsc_put_le32(fi + 492, 3);
	usbmsc_put_le32(fi + 508, 0xaa550000);
	memcpy(img + 7 * USBMSC_BLOCK, fi, USBMSC_BLOCK);

	for (uint64_t f = 0; f < nfats; f++) {
		uint8_t *fatp = img + (reserved + f * fat) * USBMSC_BLOCK;

		usbmsc_put_le32(fatp + 0, 0x0ffffff8);    /* the media */
		usbmsc_put_le32(fatp + 4, 0x0fffffff);    /* clean, no errors */
		usbmsc_put_le32(fatp + 8, 0x0fffffff);    /* the root directory: one cluster, the last of its chain */
	}
	/* the root directory: the volume's name, then nothing */
	uint8_t *root = img + (reserved + nfats * fat) * USBMSC_BLOCK;
	memcpy(root, "HAKIOS     ", 11);
	root[11] = 0x08;
	return true;
}

#endif /* _HAKIOS_USB_MSC_H_ */
