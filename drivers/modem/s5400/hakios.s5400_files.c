// SPDX-License-Identifier: MIT-0
/*
 * hakios.s5400_files.c: what the phone itself has for its modem, read at run time from the phone this kernel runs on: the
 * image and the radio's configuration from the modem partition of the half Android runs from, the two NV files from EFS, the
 * PCIe port's PHY corrections and the GPS chip's firmware from /vendor, its hardware number and its own fields from the boot
 * loader's tree. Nothing of it is in an image or in this repository.
 *
 * READ ONLY. A partition is reached through one function, `partition` below, over hakios_ufs_read_partition(), which has no
 * writing half; the two file systems' readers (hakios.ext4ro.h, hakios.f2fsro.h) have none either. What the modem writes later
 * goes to hakios.modem_store.h's copies in memory.
 *
 * NOTHING OF IT IS SAID: a file's name and whether it is there, no more. Of the phone's own two NV files, its two fields and
 * the boot loader's signature not even the length.
 *
 *   s5400_hwid=0x...   the phone's hardware number (ro.boot.cdt_hwid: which parts it has, the same for every phone of a build),
 *                      for a boot loader's tree that does not say it. Never instead of one that does
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <libkern/zlib.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <sys/systm.h>
#include "hakios.ext4ro.h"
#include "hakios.f2fsro.h"
#include "hakios.lga_abl.h"
#include "hakios.lga_pcie_phy_table.h"
#include "hakios.s5400_internal.h"
#include "hakios.vendor_file.h"

#define STORAGE_WAIT_S          60
#define FOLDER                  "/images/default/"      /* a link in it to the folder with the version's name: followed */
#define LIST_MOST               (1u << 20)
#define PACKED_MOST             (4u << 20)
#define BLOCK_MOST              65536u                  /* an ext4 block, at most */
#define PHY_FILE                "/firmware/laguna_pcie_phy_fw.bin"
#define GNSS_FILE               "/firmware/kepler.bin"
#define GNSS_LEAST              0x1000u

/* the only words the partitions are named by: a partition, for the reader below */
static char modem_partition[] = "modem_a";
static const char efs_partition[] = "efs";

int hakios_ufs_read_partition(const char *name, uint64_t offset, uint8_t *dst, uint64_t len, uint64_t *bytes);

static struct ext4ro images;
static uint8_t image_inode[256];                /* modem.bin's */
static bool image_open;

/* ctx: the partition's name */
static int
partition(void *ctx, uint64_t at, void *dst, uint32_t n)
{
	return hakios_ufs_read_partition(ctx, at, dst, n, NULL);
}

static int
storage_is_there(void)
{
	int error;

	for (unsigned waited = 0; (error = hakios_ufs_read_partition(modem_partition, 0, NULL, 0, NULL)) == ENXIO && waited < STORAGE_WAIT_S;
	    waited++) {
		s5400_wait(1000);
	}
	return error;
}

/* ---- the boot loader's tree ---- */

/* the phone's own fields: found and pointed at, and that is all; hakios.s5400_board.h's s5400_handover() copies them */
static const char *
own_fields(struct s5400_opaque *o)
{
	bool there = hakios_lga_abl_property("/chosen/config", "imei1", &o->id[0], &o->id_length[0]) &&
	    hakios_lga_abl_property("/chosen/config", "imei2", &o->id[1], &o->id_length[1]) &&
	    s5400_given(o->id[0], o->id_length[0]) && s5400_given(o->id[1], o->id_length[1]);
	bool signed_ = hakios_lga_abl_property("/chosen/plat", "cpsha", &o->signature, &o->signature_length) &&
	    s5400_given(o->signature, o->signature_length);

	say("s5400: the boot loader's tree: the phone's own fields %s, its signature %s\n", there ? "present" : "missing",
	    signed_ ? "present" : "missing");
	return there && signed_ ? NULL : "a field of the phone's own is missing: the modem is not started without it, and nothing is put in its place";
}

static const char *
board(struct s5400_files *f)
{
	char given[40] = "";
	const uint8_t *text;
	uint32_t length;
	size_t n;

	if (hakios_lga_abl_word("androidboot.cdt_hwid=", &text, &n)) {
		if (!s5400_board_of((const char *)text, n, &f->board)) {
			return "the boot loader's hardware number is not one this knows";
		}
	} else if (!PE_parse_boot_arg_str("s5400_hwid", given, sizeof(given)) || !s5400_board_of(given, strlen(given), &f->board)) {
		return "the boot loader's tree has no hardware number (s5400_hwid=, from getprop ro.boot.cdt_hwid)";
	}
	/* as text, a hexadecimal number; a phone without one has 0 there, as in Android */
	f->modem_flag = 0;
	if (hakios_lga_abl_property("/chosen/config", "modem_flag", &text, &length)) {
		size_t at = length > 1 && text[0] == '0' && (text[1] | 0x20) == 'x' ? 2 : 0;
		uint32_t digit;

		for (uint32_t i = 0; i < 8 && s5400_hex((const char *)text, length, 1, &at, &digit); i++) {
			f->modem_flag = f->modem_flag << 4 | digit;
		}
	}
	say("s5400: a board of platform %u, product %u, stage %u, revision %u.%u, radio %u/%u\n", f->board.platform, f->board.product,
	    f->board.stage, f->board.major, f->board.minor, f->board.rf_sku, f->board.rf_sub);
	return NULL;
}

/* ---- the modem partition ---- */

/* a file of its folder, whole, in memory that is the caller's; NULL: said why */
static uint8_t *
image_file(const char *name, uint32_t most, uint32_t *size)
{
	char path[sizeof(FOLDER) + S5400_ROW_FILE + 4];
	uint8_t inode[256], *data;
	uint64_t n;
	int error;

	snprintf(path, sizeof(path), "%s%s", FOLDER, name);
	error = ext4ro_find(&images, path, inode);
	n = error == 0 ? ext4ro_size(inode) : 0;
	if (error != 0 || n == 0 || n > most) {
		say("s5400: %s: %s (%d)\n", name, error != 0 ? "not there" : "not of a size this knows", error);
		return NULL;
	}
	data = kalloc_data((vm_size_t)n, Z_WAITOK);
	error = data == NULL ? ENOMEM : ext4ro_read_at(&images, inode, 0, data, n);
	if (error != 0) {
		say("s5400: %s cannot be read (%d)\n", name, error);
		if (data != NULL) {
			kfree_data(data, (vm_size_t)n);
		}
		return NULL;
	}
	*size = (uint32_t)n;
	return data;
}

const char *
s5400_image_bytes(uint32_t at, uint8_t *data, uint32_t n)
{
	return image_open && ext4ro_read_at(&images, image_inode, at, data, n) == 0 ? NULL : "modem.bin cannot be read";
}

static const char *
image(struct s5400_files *f)
{
	uint8_t head[S5400_TABLE_READ], *boot;
	const char *why;
	int error;

	modem_partition[sizeof(modem_partition) - 2] = hakios_lga_abl_slot() == 'b' ? 'b' : 'a';
	if ((error = storage_is_there()) != 0) {
		say("s5400: partition %s: error %d%s\n", modem_partition, error, error == ENXIO ? ": no storage; the root has to be on the phone's UFS" :
		    "");
		return "the phone's modem partition is not there";
	}
	images = (struct ext4ro){ .read = partition, .ctx = modem_partition, .blk = kalloc_data(BLOCK_MOST, Z_WAITOK),
		.blk2 = kalloc_data(BLOCK_MOST, Z_WAITOK) };
	if (images.blk == NULL || images.blk2 == NULL) {
		return "no memory";
	}
	if ((error = ext4ro_open(&images)) != 0 || (error = ext4ro_find(&images, FOLDER "modem.bin", image_inode)) != 0) {
		say("s5400: %s: error %d\n", modem_partition, error);
		return "the phone's modem partition has no modem.bin";
	}
	image_open = true;
	if ((why = s5400_image_bytes(0, head, sizeof(head))) != NULL || (why = s5400_image_read(head, ext4ro_size(image_inode), &f->image)) != NULL) {
		return why;
	}
	boot = kalloc_data(f->image.boot_size, Z_WAITOK);
	if (boot == NULL) {
		return "no memory";
	}
	f->boot = boot;
	say("s5400: modem.bin of %s: %u parts, a boot loader of %u bytes\n", modem_partition, f->image.last, f->image.boot_size);
	return s5400_image_bytes(f->image.boot_at, boot, f->image.boot_size);
}

/* zlib's memory: kfree_data() wants the size back, so it lies in front */
#define ZLIB_HEAD       16u

static void *
zlib_gets(__unused void *o, unsigned int items, unsigned int size)
{
	uint64_t n = (uint64_t)items * size + ZLIB_HEAD;
	uint8_t *p = n > 1u << 20 ? NULL : kalloc_data((vm_size_t)n, Z_WAITOK | Z_ZERO);

	if (p == NULL) {
		return NULL;
	}
	memcpy(p, &n, sizeof(n));
	return p + ZLIB_HEAD;
}

static void
zlib_gives(__unused void *o, void *at)
{
	uint8_t *p = (uint8_t *)at - ZLIB_HEAD;
	uint64_t n;

	memcpy(&n, p, sizeof(n));
	kfree_data(p, (vm_size_t)n);
}

/* a gzip file unpacked: exactly `size` bytes, its own checksum right */
static bool
unpack(const uint8_t *packed, uint32_t n, uint8_t *dst, uint32_t size)
{
	z_stream z = { .zalloc = zlib_gets, .zfree = zlib_gives };
	int e;

	z.next_in = (Bytef *)(uintptr_t)packed;
	z.avail_in = n;
	z.next_out = dst;
	z.avail_out = size;
	if (inflateInit2(&z, 16 + MAX_WBITS) != Z_OK) {
		return false;
	}
	e = inflate(&z, Z_FINISH);
	(void)inflateEnd(&z);
	return e == Z_STREAM_END && z.avail_out == 0;
}

/* the radio's configuration: the list says which file is this phone's, and it comes packed */
static const char *
radio_configuration(struct s5400_files *f)
{
	const struct toc_entry *place = sipc_toc_find(f->image.toc, f->image.entries, "RF_CFG");
	char name[S5400_ROW_FILE + 4];
	uint32_t size;
	uint8_t *data = image_file("hardware_config.json", LIST_MOST, &size), *rf;
	const char *why;

	if (data == NULL) {
		return "the list of radio configurations is not there";
	}
	why = s5400_row_find((const char *)data, size, &f->board, &f->row);
	kfree_data(data, size);
	if (why != NULL) {
		return why;
	}
	snprintf(name, sizeof(name), "%s.gz", f->row.file);
	say("s5400: this board's radio configuration is %s (numbers %u and %u)\n", f->row.file, f->row.rfid, f->row.hwinfo);
	data = image_file(name, PACKED_MOST, &size);
	rf = kalloc_data(place->size, Z_WAITOK);
	why = data != NULL && rf != NULL && unpack(data, size, rf, place->size) ? NULL : "this board's radio configuration cannot be unpacked";
	if (data != NULL) {
		kfree_data(data, size);
	}
	f->rf = rf;
	return why;
}

/* ---- EFS: the phone's own ---- */

/*
 * Both files as Android left them. An EFS that was not closed is not read (it may be older than what the phone last wrote), and
 * a missing or a short file is not replaced: a modem started with blank ones would run without this phone's calibration
 */
static const char *
nv_files(struct s5400_files *f)
{
	static const char *const names[2] = { "nv_normal.bin", "nv_protected.bin" }, *const parts[2] = { "NV_NORM", "NV_PROT" };
	struct f2fsro efs = { .read = partition, .ctx = (void *)(uintptr_t)efs_partition, .scratch = kalloc_data(F2FSRO_SCRATCH, Z_WAITOK) };
	const char *why = NULL;
	int error = efs.scratch == NULL ? ENOMEM : f2fsro_open(&efs);

	if (error != 0) {
		say("s5400: the phone's EFS partition: error %d%s\n", error, error == EBUSY ? ": Android did not close it (switch the phone off from "
		    "Android, not by a reset, and start this kernel then)" : "");
		why = "the phone's EFS partition cannot be read";
	}
	for (uint32_t i = 0; i < 2 && why == NULL; i++) {
		const struct toc_entry *place = sipc_toc_find(f->image.toc, f->image.entries, parts[i]);
		uint64_t size = 0;

		if (place == NULL) {
			why = "the image has no place for the phone's NV files";
			break;
		}
		f->nv[i] = kalloc_data(place->size, Z_WAITOK);
		error = f->nv[i] == NULL ? ENOMEM : f2fsro_read_file(&efs, names[i], f->nv[i], place->size, &size);
		f->nv_size[i] = place->size;
		say("s5400: %s: %s\n", names[i], error == 0 && size == place->size ? "present" : "missing, or not whole");
		if (error != 0 || size != place->size) {
			why = "an NV file of the phone's is not there: the modem is not started without it, and nothing is put in its place";
		}
	}
	if (efs.scratch != NULL) {
		kfree_data(efs.scratch, F2FSRO_SCRATCH);
	}
	return why;
}

/* ---- /vendor ---- */

static const char *
vendor_files(struct s5400_files *f)
{
	struct hakios_vendor *vendor = NULL;
	uint64_t size = 0;

	if (hakios_vendor_open(hakios_lga_abl_slot(), &vendor) != 0) {
		return s5400.plan.gnss ? "the phone's /vendor cannot be read" : NULL;
	}
	if (hakios_vendor_file(vendor, PHY_FILE, LGA_PCIE_PHY_FILE, &f->phy, &size) == 0 && size == LGA_PCIE_PHY_FILE) {
		f->phy_size = (uint32_t)size;
	} else {
		f->phy = NULL;
		say("s5400: without the phone's corrections the PHY runs on its ROM's firmware alone\n");
	}
	if (s5400.plan.gnss && hakios_vendor_file(vendor, GNSS_FILE, S5400_GNSS_SIZE, &f->gnss, &size) == 0 && size >= GNSS_LEAST) {
		f->gnss_size = (uint32_t)size;
	}
	hakios_vendor_close(vendor);
	return s5400.plan.gnss && f->gnss_size == 0 ? "the GPS chip's firmware is not in the phone's /vendor" : NULL;
}

const char *
s5400_files_read(void)
{
	static const char *(*const all[])(struct s5400_files *) = { board, image, radio_configuration, nv_files, vendor_files };
	const char *why = own_fields(&s5400.files.opaque);

	for (size_t i = 0; i < sizeof(all) / sizeof(all[0]) && why == NULL; i++) {
		why = all[i](&s5400.files);
	}
	return why;
}
