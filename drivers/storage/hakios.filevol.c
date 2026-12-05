/*
 * A block device over one regular file in Frankel's userdata partition.
 *
 * tools/filevol-extents.py creates /share/system-extents.json in the boot RAM APFS
 * image. We bind its physical extents to the live userdata GPT bounds, verify the
 * manifest digest, and expose only the file's logical byte range as /dev/filevol.
 * Writes, when explicitly requested, are limited to validated file extents by the UFS policy.
 */
#include <kern/kalloc.h>
#include <libkern/crypto/sha2.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <miscfs/devfs/devfs.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <sys/buf.h>
#include <sys/conf.h>
#include <sys/disk.h>
#include <sys/errno.h>
#include <sys/systm.h>
#include "hakios.ufshc.h"

#define FV_LBA_SIZE            4096u
#define FV_SECTOR_SIZE         512u
#define FV_EXTENTS_MAX         65536u
#define FV_MANIFEST_MAX        (16u * 1024u * 1024u)
#define FV_MANIFEST_FORMAT     "scion-filevol-extents-v1"
#define FV_PARTITION_NAME      "userdata"

struct fv_extent {
	uint64_t file_lba;
	uint64_t lba;
	uint64_t blocks;
};

struct fv_range {
	uint64_t first;
	uint64_t end;
};

struct fv_json {
	const uint8_t *p;
	const uint8_t *end;
};

static struct fv_extent *fv_extents;
static struct hc_write_range *fv_write_ranges;
static uint32_t fv_extent_count;
static uint64_t fv_file_size;
static uint64_t fv_partition_start;
static bool fv_ready;
static bool fv_write_requested;
static bool fv_said_refusal;
static uint32_t fv_block_size = FV_LBA_SIZE;
static int fv_bmajor = -1;

extern const uint8_t *hakios_image_file(const char *dir, const char *name, uint64_t *size, int *disk_out);
extern int hakios_ufs_partition_info(const char *name, uint64_t *start_lba, uint64_t *blocks, uint32_t *block_size);
extern int hakios_ufs_read_partition(const char *name, uint64_t offset, uint8_t *dst, uint64_t len, uint64_t *bytes);
extern int hakios_ufs_filevol_write_enable(const struct hc_write_range *ranges, uint32_t count);
extern int hakios_ufs_write_filevol(uint64_t offset, const uint8_t *src, uint64_t len);
extern int hakios_ufs_sync_filevol(void);
extern bool hakios_ufs_filevol_writable(void);
extern int hakios_ufs_filevol_test_refusal(uint64_t lba);

static void
fv_ws(struct fv_json *j)
{
	while (j->p < j->end && (*j->p == ' ' || *j->p == '\t' || *j->p == '\r' || *j->p == '\n')) {
		j->p++;
	}
}

static int
fv_take(struct fv_json *j, uint8_t c)
{
	fv_ws(j);
	if (j->p == j->end || *j->p != c) {
		return EINVAL;
	}
	j->p++;
	return 0;
}

/* The generated schema uses plain ASCII strings; escaped strings are refused. */
static int
fv_string(struct fv_json *j, char *out, size_t cap)
{
	size_t n = 0;

	if (fv_take(j, '"') != 0 || cap == 0) {
		return EINVAL;
	}
	while (j->p < j->end && *j->p != '"') {
		uint8_t c = *j->p++;
		if (c < 0x20 || c > 0x7e || c == '\\' || n + 1 >= cap) {
			return EINVAL;
		}
		out[n++] = (char)c;
	}
	if (j->p == j->end) {
		return EINVAL;
	}
	j->p++;
	out[n] = 0;
	return 0;
}

static int
fv_u64(struct fv_json *j, uint64_t *value)
{
	uint64_t v = 0;
	size_t digits = 0;

	fv_ws(j);
	while (j->p < j->end && *j->p >= '0' && *j->p <= '9') {
		uint32_t d = *j->p++ - '0';
		if (v > (~0ULL - d) / 10) {
			return EOVERFLOW;
		}
		v = v * 10 + d;
		digits++;
	}
	if (digits == 0 || (digits > 1 && j->p[-digits] == '0')) {
		return EINVAL;
	}
	*value = v;
	return 0;
}

static int
fv_hex_digest(const char *s, uint8_t digest[SHA256_DIGEST_LENGTH])
{
	if (strlen(s) != SHA256_DIGEST_LENGTH * 2) {
		return EINVAL;
	}
	for (size_t i = 0; i < SHA256_DIGEST_LENGTH; i++) {
		uint8_t a = s[i * 2], b = s[i * 2 + 1];
		int hi = a >= '0' && a <= '9' ? a - '0' : a >= 'a' && a <= 'f' ? a - 'a' + 10 : -1;
		int lo = b >= '0' && b <= '9' ? b - '0' : b >= 'a' && b <= 'f' ? b - 'a' + 10 : -1;
		if (hi < 0 || lo < 0) {
			return EINVAL;
		}
		digest[i] = (uint8_t)(hi << 4 | lo);
	}
	return 0;
}

static int
fv_extent(struct fv_json *j, struct fv_extent *e)
{
	char key[24];
	uint32_t seen = 0;

	if (fv_take(j, '{') != 0) {
		return EINVAL;
	}
	for (;;) {
		uint64_t v;
		int error;

		if ((error = fv_string(j, key, sizeof(key))) != 0 || (error = fv_take(j, ':')) != 0 ||
		    (error = fv_u64(j, &v)) != 0) {
			return error;
		}
		if (strcmp(key, "blocks") == 0 && !(seen & 1)) {
			e->blocks = v; seen |= 1;
		} else if (strcmp(key, "file_lba") == 0 && !(seen & 2)) {
			e->file_lba = v; seen |= 2;
		} else if (strcmp(key, "lba") == 0 && !(seen & 4)) {
			e->lba = v; seen |= 4;
		} else {
			return EINVAL;
		}
		fv_ws(j);
		if (j->p < j->end && *j->p == '}') {
			j->p++;
			return seen == 7 && e->blocks != 0 ? 0 : EINVAL;
		}
		if (fv_take(j, ',') != 0) {
			return EINVAL;
		}
	}
}

static int
fv_parse_extents(struct fv_json *j, uint32_t *count)
{
	if (fv_take(j, '[') != 0) {
		return EINVAL;
	}
	fv_ws(j);
	if (j->p < j->end && *j->p == ']') {
		j->p++;
		return EINVAL;
	}
	for (;;) {
		if (*count >= FV_EXTENTS_MAX || fv_extent(j, &fv_extents[*count]) != 0) {
			return EINVAL;
		}
		(*count)++;
		fv_ws(j);
		if (j->p < j->end && *j->p == ']') {
			j->p++;
			return 0;
		}
		if (fv_take(j, ',') != 0) {
			return EINVAL;
		}
	}
}

static void
fv_range_sift(struct fv_range *a, size_t root, size_t n)
{
	for (;;) {
		size_t child = root * 2 + 1, largest = root;
		struct fv_range tmp;

		if (child >= n) {
			return;
		}
		if (a[child].first > a[largest].first) {
			largest = child;
		}
		if (child + 1 < n && a[child + 1].first > a[largest].first) {
			largest = child + 1;
		}
		if (largest == root) {
			return;
		}
		tmp = a[root]; a[root] = a[largest]; a[largest] = tmp;
		root = largest;
	}
}

/* In-place heapsort: physical extents can be fragmented in any order. */
static void
fv_range_sort(struct fv_range *a, size_t n)
{
	for (size_t start = n / 2; start > 0;) {
		fv_range_sift(a, --start, n);
	}
	for (size_t end = n; end > 1;) {
		struct fv_range tmp;
		end--;
		tmp = a[0]; a[0] = a[end]; a[end] = tmp;
		fv_range_sift(a, 0, end);
	}
}

static void
fv_hash_add(SHA256_CTX *ctx, const char *s)
{
	SHA256_Update(ctx, s, strlen(s));
}

static int
fv_digest_manifest(uint64_t file_size, uint32_t lba_size, uint64_t part_start, uint64_t part_blocks,
    const struct fv_extent *extents, uint32_t count, const uint8_t expected[SHA256_DIGEST_LENGTH])
{
	SHA256_CTX ctx;
	uint8_t got[SHA256_DIGEST_LENGTH];
	char line[256];

	SHA256_Init(&ctx);
	fv_hash_add(&ctx, "{\"extents\":[");
	for (uint32_t i = 0; i < count; i++) {
		if (i != 0) {
			fv_hash_add(&ctx, ",");
		}
		int n = snprintf(line, sizeof(line), "{\"blocks\":%llu,\"file_lba\":%llu,\"lba\":%llu}",
		    (unsigned long long)extents[i].blocks, (unsigned long long)extents[i].file_lba,
		    (unsigned long long)extents[i].lba);
		if (n < 0 || (size_t)n >= sizeof(line)) {
			return EOVERFLOW;
		}
		fv_hash_add(&ctx, line);
	}
	int n = snprintf(line, sizeof(line), "],\"file_size\":%llu,\"format\":\"%s\",\"lba_size\":%u,"
	    "\"partition_blocks\":%llu,\"partition_name\":\"%s\",\"partition_start_lba\":%llu}",
	    (unsigned long long)file_size, FV_MANIFEST_FORMAT, lba_size, (unsigned long long)part_blocks,
	    FV_PARTITION_NAME, (unsigned long long)part_start);
	if (n < 0 || (size_t)n >= sizeof(line)) {
		return EOVERFLOW;
	}
	fv_hash_add(&ctx, line);
	SHA256_Final(got, &ctx);
	return memcmp(got, expected, sizeof(got)) == 0 ? 0 : EBADMSG;
}

static int
fv_manifest(const uint8_t *data, uint64_t size, uint64_t gpt_start, uint64_t gpt_blocks, uint32_t gpt_bsize)
{
	struct fv_json j = { .p = data, .end = data + size };
	char key[32], str[80];
	uint64_t file_size = 0, part_start = 0, part_blocks = 0, value;
	uint32_t lba_size = 0, count = 0, seen = 0;
	uint8_t digest[SHA256_DIGEST_LENGTH];
	uint64_t logical = 0;
	struct fv_range *ranges = NULL;
	int error = EINVAL;

	if (size == 0 || size > FV_MANIFEST_MAX || fv_take(&j, '{') != 0) {
		return EINVAL;
	}
	fv_extents = kalloc_data(FV_EXTENTS_MAX * sizeof(*fv_extents), Z_WAITOK | Z_ZERO);
	if (fv_extents == NULL) {
		return ENOMEM;
	}
	for (;;) {
		if (fv_string(&j, key, sizeof(key)) != 0 || fv_take(&j, ':') != 0) {
			goto fail;
		}
		if (strcmp(key, "extents") == 0 && !(seen & 1)) {
			if (fv_parse_extents(&j, &count) != 0) {
				goto fail;
			}
			seen |= 1;
		} else if (strcmp(key, "file_size") == 0 && !(seen & 2)) {
			if (fv_u64(&j, &file_size) != 0) goto fail;
			seen |= 2;
		} else if (strcmp(key, "format") == 0 && !(seen & 4)) {
			if (fv_string(&j, str, sizeof(str)) != 0 || strcmp(str, FV_MANIFEST_FORMAT) != 0) goto fail;
			seen |= 4;
		} else if (strcmp(key, "lba_size") == 0 && !(seen & 8)) {
			if (fv_u64(&j, &value) != 0 || value > UINT32_MAX) goto fail;
			lba_size = (uint32_t)value; seen |= 8;
		} else if (strcmp(key, "partition_blocks") == 0 && !(seen & 16)) {
			if (fv_u64(&j, &part_blocks) != 0) goto fail;
			seen |= 16;
		} else if (strcmp(key, "partition_name") == 0 && !(seen & 32)) {
			if (fv_string(&j, str, sizeof(str)) != 0 || strcmp(str, FV_PARTITION_NAME) != 0) goto fail;
			seen |= 32;
		} else if (strcmp(key, "partition_start_lba") == 0 && !(seen & 64)) {
			if (fv_u64(&j, &part_start) != 0) goto fail;
			seen |= 64;
		} else if (strcmp(key, "sha256") == 0 && !(seen & 128)) {
			if (fv_string(&j, str, sizeof(str)) != 0 || fv_hex_digest(str, digest) != 0) goto fail;
			seen |= 128;
		} else {
			goto fail;
		}
		fv_ws(&j);
		if (j.p < j.end && *j.p == '}') {
			j.p++;
			break;
		}
		if (fv_take(&j, ',') != 0) goto fail;
	}
	fv_ws(&j);
	if (j.p != j.end || seen != 255 || lba_size != FV_LBA_SIZE || gpt_bsize != FV_LBA_SIZE ||
	    file_size == 0 || file_size % FV_LBA_SIZE != 0 || part_start != gpt_start ||
	    part_blocks != gpt_blocks || part_start > ~0ULL - part_blocks || count == 0) {
		goto fail;
	}
	for (uint32_t i = 0; i < count; i++) {
		const struct fv_extent *e = &fv_extents[i];
		uint64_t next;

		if (e->file_lba != logical || e->blocks > ~0ULL - logical || e->lba < part_start ||
		    e->lba - part_start > part_blocks || e->blocks > part_blocks - (e->lba - part_start)) {
			goto fail;
		}
		next = logical + e->blocks;
		logical = next;
	}
	if (logical > ~0ULL / FV_LBA_SIZE || logical * FV_LBA_SIZE != file_size) {
		goto fail;
	}
	if ((error = fv_digest_manifest(file_size, lba_size, part_start, part_blocks, fv_extents, count, digest)) != 0) {
		goto fail;
	}
	ranges = kalloc_data(count * sizeof(*ranges), Z_WAITOK);
	if (ranges == NULL) {
		error = ENOMEM;
		goto fail;
	}
	for (uint32_t i = 0; i < count; i++) {
		ranges[i].first = fv_extents[i].lba;
		ranges[i].end = fv_extents[i].lba + fv_extents[i].blocks;
	}
	fv_range_sort(ranges, count);
	for (uint32_t i = 1; i < count; i++) {
		if (ranges[i].first < ranges[i - 1].end) {
			goto fail;
		}
	}
	fv_write_ranges = kalloc_data(count * sizeof(*fv_write_ranges), Z_WAITOK | Z_ZERO);
	if (fv_write_ranges == NULL) {
		error = ENOMEM;
		goto fail;
	}
	for (uint32_t i = 0; i < count; i++) {
		fv_write_ranges[i].first = ranges[i].first;
		fv_write_ranges[i].blocks = ranges[i].end - ranges[i].first;
	}
	kfree_data(ranges, count * sizeof(*ranges));
	fv_extent_count = count;
	fv_file_size = file_size;
	fv_partition_start = part_start;
	return 0;

fail:
	if (ranges != NULL) {
		kfree_data(ranges, count * sizeof(*ranges));
	}
	if (fv_write_ranges != NULL) {
		kfree_data(fv_write_ranges, count * sizeof(*fv_write_ranges));
		fv_write_ranges = NULL;
	}
	if (fv_extents != NULL) {
		kfree_data(fv_extents, FV_EXTENTS_MAX * sizeof(*fv_extents));
		fv_extents = NULL;
	}
	return error;
}

static int
fv_read(uint64_t offset, uint8_t *dst, uint64_t len)
{
	if (offset > fv_file_size || len > fv_file_size - offset) {
		return EINVAL;
	}
	while (len != 0) {
		uint64_t file_lba = offset / FV_LBA_SIZE;
		uint64_t in_block = offset % FV_LBA_SIZE;
		uint32_t lo = 0, hi = fv_extent_count;
		const struct fv_extent *e = NULL;
		uint64_t e_bytes, take, rel_lba, byte_offset;
		int error;

		while (lo < hi) {
			uint32_t mid = lo + (hi - lo) / 2;
			const struct fv_extent *m = &fv_extents[mid];
			if (file_lba < m->file_lba) {
				hi = mid;
			} else if (file_lba >= m->file_lba + m->blocks) {
				lo = mid + 1;
			} else {
				e = m;
				break;
			}
		}
		if (e == NULL) {
			return EIO;
		}
		e_bytes = e->blocks * FV_LBA_SIZE;
		take = e_bytes - (offset - e->file_lba * FV_LBA_SIZE);
		if (take > len) take = len;
		rel_lba = e->lba - fv_partition_start;
		if (rel_lba > ~0ULL / FV_LBA_SIZE) return EOVERFLOW;
		byte_offset = rel_lba * FV_LBA_SIZE + (offset - e->file_lba * FV_LBA_SIZE);
		if (byte_offset < rel_lba * FV_LBA_SIZE) return EOVERFLOW;
		error = hakios_ufs_read_partition(FV_PARTITION_NAME, byte_offset, dst, take, NULL);
		if (error != 0) return error;
		offset += take;
		dst += take;
		len -= take;
		(void)in_block;
	}
	return 0;
}

static int
fv_open(__unused dev_t dev, int flags, __unused int devtype, __unused proc_t p)
{
	if (!fv_ready) return ENXIO;
	return (flags & FWRITE) && !hakios_ufs_filevol_writable() ? EROFS : 0;
}

static int
fv_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused proc_t p)
{
	return hakios_ufs_filevol_writable() ? hakios_ufs_sync_filevol() : 0;
}

static int
fv_write(uint64_t offset, const uint8_t *src, uint64_t len)
{
	if (!hakios_ufs_filevol_writable() || offset % FV_LBA_SIZE != 0 || len == 0 || len % FV_LBA_SIZE != 0 ||
	    offset > fv_file_size || len > fv_file_size - offset) return EINVAL;
	while (len != 0) {
		uint64_t file_lba = offset / FV_LBA_SIZE;
		uint32_t lo = 0, hi = fv_extent_count;
		const struct fv_extent *e = NULL;
		uint64_t in_extent, take, rel_lba, byte_offset;
		int error;
		while (lo < hi) {
			uint32_t mid = lo + (hi - lo) / 2;
			const struct fv_extent *m = &fv_extents[mid];
			if (file_lba < m->file_lba) hi = mid;
			else if (file_lba >= m->file_lba + m->blocks) lo = mid + 1;
			else { e = m; break; }
		}
		if (e == NULL) return EIO;
		in_extent = offset - e->file_lba * FV_LBA_SIZE;
		take = e->blocks * FV_LBA_SIZE - in_extent;
		if (take > len) take = len;
		if (take > (1u << 20)) take = 1u << 20;
		rel_lba = e->lba - fv_partition_start;
		if (rel_lba > ~0ULL / FV_LBA_SIZE) return EOVERFLOW;
		byte_offset = rel_lba * FV_LBA_SIZE;
		if (in_extent > ~0ULL - byte_offset) return EOVERFLOW;
		byte_offset += in_extent;
		error = hakios_ufs_write_filevol(byte_offset, src, take);
		if (error != 0) return error;
		offset += take;
		src += take;
		len -= take;
	}
	return 0;
}

/* Explicit synthetic-QEMU probe: write one mapped block, verify it, then dry-run an
 * otherwise valid WRITE to the first unmapped block in userdata. */
static void
fv_qemu_write_test(void)
{
	char soc[32];
	uint8_t *buffers, *pattern, *original, *back;
	uint64_t part_start, part_blocks, outside, test_offset;
	uint32_t block_size, requested = 0;
	bool write_attempted = false;
	int error;

	/* filevol_qemu_test=1: on lga-qemu, verify a mapped write, restore it, then refuse an unmapped block. */
	if (!PE_parse_boot_argn("filevol_qemu_test", &requested, sizeof(requested)) || requested != 1) {
		return;
	}
	if (!PE_parse_boot_arg_str("ufs_native_soc", soc, sizeof(soc)) || strcmp(soc, "lga-qemu") != 0 ||
	    !fv_write_requested || !hakios_ufs_filevol_writable()) {
		printf("FILEVOL-QEMU-TEST: refused; requires lga-qemu and the explicit writable filevol mode\n");
		return;
	}
	if (fv_file_size < FV_LBA_SIZE) {
		printf("FILEVOL-QEMU-TEST: FAILED file is smaller than one logical block\n");
		return;
	}
	buffers = kalloc_data(3 * FV_LBA_SIZE, Z_WAITOK);
	if (buffers == NULL) {
		printf("FILEVOL-QEMU-TEST: FAILED to allocate test buffers\n");
		return;
	}
	pattern = buffers;
	original = buffers + FV_LBA_SIZE;
	back = buffers + 2 * FV_LBA_SIZE;
	for (uint32_t i = 0; i < FV_LBA_SIZE; i++) {
		pattern[i] = (uint8_t)(i * 7 + 3);
	}
	memcpy(pattern, "SCION-FILEVOL-QEMU-TEST", 23);
	/* Use the final APFS slack block, not its superblock; restore it before APFS is mounted. */
	test_offset = fv_file_size - FV_LBA_SIZE;
	error = fv_read(test_offset, original, FV_LBA_SIZE);
	if (error == 0) {
		write_attempted = true;
		error = fv_write(test_offset, pattern, FV_LBA_SIZE);
	}
	if (error == 0) {
		error = fv_read(test_offset, back, FV_LBA_SIZE);
	}
	if (error != 0 || memcmp(pattern, back, FV_LBA_SIZE) != 0) {
		if (write_attempted && hakios_ufs_filevol_writable()) {
			int restore = fv_write(test_offset, original, FV_LBA_SIZE);
			if (restore == 0) {
				restore = fv_read(test_offset, back, FV_LBA_SIZE);
			}
			if (restore != 0 || memcmp(original, back, FV_LBA_SIZE) != 0) {
				printf("FILEVOL-QEMU-TEST: FAILED to restore APFS slack block after write error (%d)\\n", restore);
			}
		}
		printf("FILEVOL-QEMU-TEST: FAILED in-range write/read-back (%d)\\n", error);
		kfree_data(buffers, 3 * FV_LBA_SIZE);
		return;
	}
	/* The probe must leave the APFS image byte-for-byte as it was before the test. */
	error = fv_write(test_offset, original, FV_LBA_SIZE);
	if (error == 0) {
		error = fv_read(test_offset, back, FV_LBA_SIZE);
	}
	if (error != 0 || memcmp(original, back, FV_LBA_SIZE) != 0) {
		printf("FILEVOL-QEMU-TEST: FAILED to restore the APFS slack block (%d)\n", error);
		kfree_data(buffers, 3 * FV_LBA_SIZE);
		return;
	}
	kfree_data(buffers, 3 * FV_LBA_SIZE);
	if (hakios_ufs_partition_info(FV_PARTITION_NAME, &part_start, &part_blocks, &block_size) != 0 ||
	    block_size != FV_LBA_SIZE || part_start > ~0ULL - part_blocks) {
		printf("FILEVOL-QEMU-TEST: FAILED to recheck userdata bounds\n");
		return;
	}
	outside = part_start;
	for (uint32_t i = 0; i < fv_extent_count; i++) {
		if (outside < fv_write_ranges[i].first) {
			break;
		}
		if (outside - fv_write_ranges[i].first < fv_write_ranges[i].blocks) {
			outside = fv_write_ranges[i].first + fv_write_ranges[i].blocks;
		}
	}
	if (outside < part_start || outside - part_start >= part_blocks) {
		printf("FILEVOL-QEMU-TEST: FAILED no safe unmapped probe block\n");
		return;
	}
	error = hakios_ufs_filevol_test_refusal(outside);
	if (error != EPERM) {
		printf("FILEVOL-QEMU-TEST: FAILED unmapped block policy result %d (expected EPERM)\n", error);
		return;
	}
	printf("FILEVOL-QEMU-TEST: PASS in-range write/read-back, restore, and unmapped LBA %llu refused before issue\n",
	    (unsigned long long)outside);
}

static void
fv_strategy(buf_t bp)
{
	uint64_t offset, len;
	caddr_t dst = (caddr_t)buf_dataptr(bp);
	bool mapped = false;
	int error;

	if (!fv_ready) {
		buf_seterror(bp, ENXIO);
		buf_biodone(bp);
		return;
	}
	if (!(buf_flags(bp) & B_READ) && !hakios_ufs_filevol_writable()) {
		if (!fv_said_refusal) {
			fv_said_refusal = true;
			printf("filevol: write refused; /dev/filevol is read only\n");
		}
		buf_seterror(bp, EROFS);
		buf_biodone(bp);
		return;
	}
	if ((uint64_t)buf_blkno(bp) > ~0ULL / fv_block_size) {
		buf_seterror(bp, EINVAL);
		buf_biodone(bp);
		return;
	}
	offset = (uint64_t)buf_blkno(bp) * fv_block_size;
	len = buf_count(bp);
	if (offset >= fv_file_size) {
		buf_setresid(bp, buf_count(bp));
		buf_seterror(bp, offset == fv_file_size && ((buf_flags(bp) & B_READ) || len == 0) ? 0 : EINVAL);
		buf_biodone(bp);
		return;
	}
	if (len > fv_file_size - offset) len = fv_file_size - offset;
	if (dst == NULL) {
		if (buf_map(bp, &dst) != 0 || dst == NULL) {
			buf_seterror(bp, EIO);
			buf_setresid(bp, buf_count(bp));
			buf_biodone(bp);
			return;
		}
		mapped = true;
	}
	if (buf_flags(bp) & B_READ) {
		error = fv_read(offset, (uint8_t *)dst, len);
	} else if (offset % FV_LBA_SIZE != 0 || len != buf_count(bp) || len % FV_LBA_SIZE != 0) {
		error = EINVAL;
	} else {
		error = fv_write(offset, (const uint8_t *)dst, len);
	}
	if (mapped) (void)buf_unmap(bp);
	buf_setresid(bp, (uint32_t)(buf_count(bp) - (error ? 0 : len)));
	if (error) buf_seterror(bp, error);
	buf_biodone(bp);
}

static int
fv_ioctl(__unused dev_t dev, u_long cmd, caddr_t data, __unused int fflag, __unused proc_t p)
{
	if (!fv_ready) return ENXIO;
	switch (cmd) {
	case DKIOCGETBLOCKSIZE:
		*(uint32_t *)data = fv_block_size;
		return 0;
	case DKIOCSETBLOCKSIZE:
		if (*(uint32_t *)data < FV_SECTOR_SIZE || *(uint32_t *)data > FV_LBA_SIZE ||
		    (*(uint32_t *)data & (*(uint32_t *)data - 1)) != 0) return EINVAL;
		fv_block_size = *(uint32_t *)data;
		return 0;
	case DKIOCGETPHYSICALBLOCKSIZE:
		*(uint32_t *)data = FV_LBA_SIZE;
		return 0;
	case DKIOCGETBLOCKCOUNT:
		*(uint64_t *)data = fv_file_size / fv_block_size;
		return 0;
	case DKIOCISWRITABLE:
		*(uint32_t *)data = hakios_ufs_filevol_writable() ? 1 : 0;
		return 0;
	case DKIOCSYNCHRONIZE:
	case DKIOCSYNCHRONIZECACHE:
		return hakios_ufs_filevol_writable() ? hakios_ufs_sync_filevol() : 0;
	case DKIOCGETMAXBLOCKCOUNTREAD:
		*(uint64_t *)data = (1u << 20) / fv_block_size;
		return 0;
	default:
		return ENOTTY;
	}
}

static int
fv_psize(__unused dev_t dev)
{
	return fv_ready ? (int)fv_block_size : -1;
}

static const struct bdevsw fv_bdevsw = {
	.d_open = fv_open,
	.d_close = fv_close,
	.d_strategy = fv_strategy,
	.d_ioctl = fv_ioctl,
	.d_dump = eno_dump,
	.d_psize = fv_psize,
	.d_type = D_DISK,
};

void
hakios_filevol_init(void)
{
	char selected[32];
	const uint8_t *manifest;
	uint64_t manifest_size = 0, part_start = 0, part_blocks = 0;
	uint32_t part_bsize = 0, ro = 0;
	int error;

	// system_apfs=DEV: filevol selects /dev/filevol, a userdata file with an extent-checked writer.
	if (!PE_parse_boot_arg_str("system_apfs", selected, sizeof(selected)) || strcmp(selected, "filevol") != 0) {
		return;
	}
	fv_write_requested = PE_parse_boot_argn("ufs_native_ro", &ro, sizeof(ro)) && ro == 0;
	if ((error = hakios_ufs_partition_info(FV_PARTITION_NAME, &part_start, &part_blocks, &part_bsize)) != 0 ||
	    part_bsize != FV_LBA_SIZE) {
		printf("filevol: no usable userdata GPT partition (%d, block size %u)\n", error, part_bsize);
		return;
	}
	manifest = hakios_image_file("share", "system-extents.json", &manifest_size, NULL);
	if (manifest == NULL) {
		printf("filevol: /share/system-extents.json is missing from the RAM APFS image\n");
		return;
	}
	if ((error = fv_manifest(manifest, manifest_size, part_start, part_blocks, part_bsize)) != 0) {
		printf("filevol: extent manifest refused (%d); no device exposed\n", error);
		return;
	}
	if (fv_write_requested && hakios_ufs_filevol_write_enable(fv_write_ranges, fv_extent_count) != 0) {
		printf("filevol: ufs_native_ro=0 requested writes but userdata extent whitelist could not be opened; no device exposed\n");
		return;
	}
	fv_bmajor = bdevsw_add(-1, &fv_bdevsw);
	if (fv_bmajor < 0 || devfs_make_node(makedev(fv_bmajor, 0), DEVFS_BLOCK, UID_ROOT, GID_OPERATOR, 0600,
	    "filevol") == NULL) {
		printf("filevol: could not create /dev/filevol\n");
		return;
	}
	fv_ready = true;
	printf("filevol: /dev/filevol is %s: %llu bytes, %u extents in userdata LBA %llu..%llu\n",
	    hakios_ufs_filevol_writable() ? "writable within mapped extents" : "read only", (unsigned long long)fv_file_size, fv_extent_count, (unsigned long long)part_start,
	    (unsigned long long)(part_start + part_blocks - 1));
	fv_qemu_write_test();
}
