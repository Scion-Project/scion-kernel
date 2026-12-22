/*
 * hakios.ufs_part.c: partitions for other drivers: a partition found by name, read by name, and the filevol window (validated system-file extents in USERDATA).
 */
#include "hakios.ufs_internal.h"

static bool ufs_filevol_write_ready;
static int ufs_filevol_part = -1;

uint32_t
ufs_entry(const char *name)
{
	for (uint32_t i = 0; i < ufs_parts; i++) {
		if (strcmp((const char *)ufs_page->part[i].name, name) == 0) {
			return i;
		}
	}
	return BLOCK_MAX_PARTS;
}

/*
 * Exact GPT bounds for a named partition. File-backed volumes use this to bind a
 * boot-payload extent map to the live partition table before translating its LU LBAs
 * into partition-relative reads. Whole-LU pseudo-entries are never accepted.
 */
int
hakios_ufs_partition_info(const char *name, uint64_t *start_lba, uint64_t *blocks, uint32_t *block_size)
{
	uint32_t part;

	if (ufs_page == NULL) {
		return ENXIO;
	}
	if (name == NULL || start_lba == NULL || blocks == NULL || block_size == NULL) {
		return EINVAL;
	}
	part = ufs_entry(name);
	if (part == BLOCK_MAX_PARTS) {
		return ENOENT;
	}
	if (ufs_page->part[part].flags & BLOCK_PART_UNIT) {
		return EINVAL;
	}
	*start_lba = ufs_page->part[part].start_lba;
	*blocks = ufs_page->part[part].blocks;
	*block_size = ufs_page->part[part].block_size;
	return 0;
}

/* Open only the validated userdata extents for the file-backed APFS device. */
int
hakios_ufs_filevol_write_enable(const struct hc_write_range *ranges, uint32_t count)
{
	char soc[32] = "";
	uint32_t part;

	if (!ufs_ready || !ufs_own || !ufs_filevol_selected || !ufs_native_ro_present || ufs_native_ro_value != 0 ||
	    ranges == NULL || count == 0) {
		return EROFS;
	}
	(void)PE_parse_boot_arg_str("ufs_native_soc", soc, sizeof(soc));
	if (strcmp(soc, "lga") != 0 && strcmp(soc, "lga-qemu") != 0) {
		return EROFS;
	}
	part = ufs_entry("userdata");
	if (part == BLOCK_MAX_PARTS || (ufs_page->part[part].flags & BLOCK_PART_UNIT) != 0 ||
	    ufs_page->part[part].block_size != 4096 || ufs_lun[part] == 0xff || ufs_filevol_write_ready) {
		return ENXIO;
	}
	if (ufshc_open_filevol_window(ufs_lun[part], ranges, count) != 0) {
		return EROFS;
	}
	ufs_filevol_part = (int)part;
	ufs_filevol_write_ready = true;
	printf("ufs: filevol: writes enabled only for the validated userdata file extents on LUN %u\n", ufs_lun[part]);
	return 0;
}

bool
hakios_ufs_filevol_writable(void)
{
	return ufs_filevol_write_ready;
}

int
hakios_ufs_filevol_test_refusal(uint64_t lba)
{
	if (!ufs_filevol_write_ready || ufs_filevol_part < 0 || lba < ufs_page->part[ufs_filevol_part].start_lba ||
	    lba - ufs_page->part[ufs_filevol_part].start_lba >= ufs_page->part[ufs_filevol_part].blocks) {
		return EINVAL;
	}
	return ufshc_selftest_refusal(ufs_lun[ufs_filevol_part], lba);
}

/* Write one aligned request, flush it, and compare it with a controller read-back. */
int
hakios_ufs_write_filevol(uint64_t offset, const uint8_t *src, uint64_t len)
{
	uint8_t *back;
	uint64_t size;
	int error = 0;

	if (!ufs_filevol_write_ready || ufs_filevol_part < 0 || src == NULL || len == 0 || len > ufs_buffer_size ||
	    offset % 4096 != 0 || len % 4096 != 0) {
		return EROFS;
	}
	size = ufs_part_bytes((uint32_t)ufs_filevol_part);
	if (offset > size || len > size - offset) return EINVAL;
	back = kalloc_data((vm_size_t)len, Z_WAITOK);
	if (back == NULL) return ENOMEM;
	lck_mtx_lock(&ufs_write_mtx);
	if (!ufs_filevol_write_ready) {
		error = EROFS;
	} else if (ufshc_write(ufs_lun[ufs_filevol_part], ufs_lun_offset[ufs_filevol_part] + offset, src, len) != 0 ||
	    ufshc_sync() != 0 || ufshc_read(ufs_lun[ufs_filevol_part], ufs_lun_offset[ufs_filevol_part] + offset, back, len) != 0 ||
	    memcmp(back, src, (size_t)len) != 0) {
		error = EIO;
		ufs_filevol_write_ready = false;
		ufshc_force_ro();
		printf("ufs: filevol: write/flush/read-back failed; controller latched read-only\n");
	}
	lck_mtx_unlock(&ufs_write_mtx);
	kfree_data(back, (vm_size_t)len);
	return error;
}

int
hakios_ufs_sync_filevol(void)
{
	int error;
	if (!ufs_filevol_write_ready) return EROFS;
	lck_mtx_lock(&ufs_write_mtx);
	error = ufs_filevol_write_ready ? ufshc_sync() : EROFS;
	if (error != 0 && error != EROFS) {
		ufs_filevol_write_ready = false;
		ufshc_force_ro();
	}
	lck_mtx_unlock(&ufs_write_mtx);
	return error;
}

/*
 * For the kernel's own drivers (the modem's file systems, drivers/modem/hakios.mpss.c): bytes
 * [offset, offset + len) of the partition of that name (or of its _a or _b slot), and how big it
 * is. ENXIO without the storage, ENOENT without the partition; nothing is written.
 */
int
hakios_ufs_read_partition(const char *name, uint64_t offset, uint8_t *dst, uint64_t len, uint64_t *bytes)
{
	uint32_t part;

	if (ufs_page == NULL) {
		return ENXIO;
	}
	part = ufs_entry(name);
	for (const char *slot = "_a"; part == BLOCK_MAX_PARTS && slot[0] != 0; slot = slot[1] == 'a' ? "_b" : "") {
		char slotted[48];

		snprintf(slotted, sizeof(slotted), "%s%s", name, slot);
		part = ufs_entry(slotted);
	}
	if (part == BLOCK_MAX_PARTS) {
		return ENOENT;
	}
	if (bytes != NULL) {
		*bytes = ufs_part_bytes(part);
	}
	if (len == 0) {
		return 0;
	}
	/* (written without a sum: offset + len wraps for an offset near 2^64) */
	if (offset > ufs_part_bytes(part) || len > ufs_part_bytes(part) - offset) {
		return EINVAL;
	}
	return ufs_read(part, offset, dst, len);
}
