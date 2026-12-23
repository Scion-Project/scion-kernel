// SPDX-License-Identifier: MIT-0
/*
 * A read-only reader of one file in the root directory of an f2fs file system, for drivers that need a file of a partition the
 * kernel never mounts; hakios.ext4ro.h is the same for ext4. First user: the Pixel 10's modem driver, which takes the modem's two
 * NV files from the EFS partition and keeps them in RAM.
 *
 * It only ever reads, through the caller's function: there is no write path, and nothing would mark the file system as mounted.
 * A file system that Android did not close is refused (EBUSY), not guessed at: what was written after its last checkpoint is
 * only found by the recovery Android does at its next mount.
 *
 * How it goes, from the on-disk format as published (Linux's Documentation/filesystems/f2fs.rst and the layout its header
 * names, read as facts; no code taken): the superblock at byte 1024; the newer of two checkpoints whose first and last block
 * agree and whose checksums are right; a node's place from the node address table, of which the checkpoint's bitmap says which
 * of two copies counts and its journal which entries are newer still; an inode with its 923 addresses, less what it keeps of
 * itself there, then two blocks of 1018; a directory in blocks of 214 slots, or inside the inode. Blocks of 4096 bytes only.
 * Not: the indirect blocks past those (a file of more than 11 MB), compression, encryption.
 *
 * Header-only, so a driver includes it and a test on a computer builds the same code (tools/modem/f2fsro-test.sh, on images the
 * file system's own tools made).
 */
#ifndef HAKIOS_F2FSRO_H
#define HAKIOS_F2FSRO_H

#define F2FSRO_BLOCK            4096u
#define F2FSRO_SCRATCH          (4u * F2FSRO_BLOCK)
#define F2FSRO_MAGIC            0xF2F52010u
#define F2FSRO_SEGMENT          512u            /* blocks, the only size there is */
#define F2FSRO_NATS             455u            /* entries of 9 bytes in a block */
#define F2FSRO_JOURNAL_NATS     38u
#define F2FSRO_DIRECT           1018u
#define F2FSRO_SLOTS            214u
#define F2FSRO_DIR_BLOCKS       4096u           /* a directory larger than this is not looked through */

#define F2FSRO_CP_CLOSED        0x001u
#define F2FSRO_CP_COMPACT       0x004u
#define F2FSRO_CP_ERROR         0x008u
#define F2FSRO_CP_LARGE_NAT     0x400u
#define F2FSRO_FLEXIBLE_XATTR   0x040u          /* of the superblock's features */

#define F2FSRO_IN_XATTR         0x01u           /* of an inode's i_inline */
#define F2FSRO_IN_DATA          0x02u
#define F2FSRO_IN_DENTRY        0x04u
#define F2FSRO_IN_EXTRA         0x20u
#define F2FSRO_ENCRYPTED        0x04u           /* of i_advise */
#define F2FSRO_COMPRESSED       0x04u           /* of i_flags */

struct f2fsro {
	int (*read)(void *ctx, uint64_t off, void *dst, uint32_t len);  /* 0 or an errno */
	void *ctx;
	uint8_t *scratch;                       /* the caller's, F2FSRO_SCRATCH bytes: the checkpoint, its journal, a node, a block */
	uint32_t blocks, nat, nat_blocks, main, root, features;
	const uint8_t *nat_bits, *journal;      /* in the scratch */
	uint32_t nat_bytes;
};

static inline uint32_t
f2fsro_le16(const uint8_t *p)
{
	return (uint32_t)(p[0] | p[1] << 8);
}

static inline uint32_t
f2fsro_le32(const uint8_t *p)
{
	return f2fsro_le16(p) | f2fsro_le16(p + 2) << 16;
}

static inline uint64_t
f2fsro_le64(const uint8_t *p)
{
	return f2fsro_le32(p) | (uint64_t)f2fsro_le32(p + 4) << 32;
}

static int
f2fsro_block(struct f2fsro *fs, uint32_t block, uint8_t *dst)
{
	return block >= fs->blocks ? EIO : fs->read(fs->ctx, (uint64_t)block * F2FSRO_BLOCK, dst, F2FSRO_BLOCK);
}

/* the file system's own checksum: CRC-32 begun with its magic number and not inverted at the end */
static uint32_t
f2fsro_crc(uint32_t crc, const uint8_t *p, uint32_t n)
{
	while (n-- != 0) {
		crc ^= *p++;
		for (int bit = 0; bit < 8; bit++) {
			crc = (crc >> 1) ^ ((crc & 1) != 0 ? 0xedb88320u : 0);
		}
	}
	return crc;
}

/* one of a checkpoint's two outer blocks; false: its checksum is wrong */
static bool
f2fsro_checkpoint_block(struct f2fsro *fs, uint32_t block, uint8_t *dst)
{
	uint32_t at, crc;

	if (f2fsro_block(fs, block, dst) != 0) {
		return false;
	}
	at = f2fsro_le32(dst + 164);
	if (at < 192 || at > F2FSRO_BLOCK - 4 || (at & 3) != 0) {
		return false;
	}
	crc = f2fsro_crc(F2FSRO_MAGIC, dst, at);
	if (at < F2FSRO_BLOCK - 4) {
		crc = f2fsro_crc(crc, dst + at + 4, F2FSRO_BLOCK - at - 4);
	}
	return crc == f2fsro_le32(dst + at);
}

/* the version of the checkpoint that starts at `block`, 0 if it is not whole; it is in the first block of the scratch then */
static uint64_t
f2fsro_checkpoint(struct f2fsro *fs, uint32_t block)
{
	uint8_t *first = fs->scratch, *last = fs->scratch + F2FSRO_BLOCK;
	uint32_t count;

	if (!f2fsro_checkpoint_block(fs, block, first)) {
		return 0;
	}
	count = f2fsro_le32(first + 136);
	if (count < 2 || count > F2FSRO_SEGMENT || !f2fsro_checkpoint_block(fs, block + count - 1, last) ||
	    f2fsro_le64(first) != f2fsro_le64(last)) {
		return 0;
	}
	return f2fsro_le64(first);
}

/* the file system opened: 0, or EINVAL (not one, or a kind this does not read), EIO, EBUSY (Android did not close it) */
static int
f2fsro_open(struct f2fsro *fs)
{
	uint8_t *s = fs->scratch, *journal = fs->scratch + F2FSRO_BLOCK;
	uint32_t cp, payload, flags, sum, sit_bytes, at;
	uint64_t one, two;
	int e;

	if ((e = fs->read(fs->ctx, 0, s, F2FSRO_BLOCK)) != 0) {
		return e;
	}
	s += 1024;
	if (f2fsro_le32(s) != F2FSRO_MAGIC || f2fsro_le32(s + 16) != 12 || f2fsro_le32(s + 20) != 9 || f2fsro_le64(s + 36) > UINT32_MAX) {
		return EINVAL;
	}
	fs->blocks = (uint32_t)f2fsro_le64(s + 36);
	cp = f2fsro_le32(s + 76);
	fs->nat = f2fsro_le32(s + 84);
	fs->nat_blocks = f2fsro_le32(s + 60);
	fs->main = f2fsro_le32(s + 92);
	fs->root = f2fsro_le32(s + 96);
	payload = f2fsro_le32(s + 1664);
	fs->features = f2fsro_le32(s + 2180);
	if (fs->nat_blocks > fs->blocks / F2FSRO_SEGMENT || fs->main >= fs->blocks || fs->nat >= fs->main || cp >= fs->nat) {
		return EINVAL;
	}
	fs->nat_blocks = fs->nat_blocks / 2 * F2FSRO_SEGMENT;
	s = fs->scratch;
	one = f2fsro_checkpoint(fs, cp);
	two = f2fsro_checkpoint(fs, cp + F2FSRO_SEGMENT);
	if (one == 0 && two == 0) {
		return EIO;
	}
	if (two > one) {
		cp += F2FSRO_SEGMENT;
	} else if (f2fsro_checkpoint(fs, cp) == 0) {
		return EIO;
	}
	flags = f2fsro_le32(s + 132);
	if (!(flags & F2FSRO_CP_CLOSED) || (flags & F2FSRO_CP_ERROR)) {
		return EBUSY;
	}
	sit_bytes = f2fsro_le32(s + 156);
	fs->nat_bytes = f2fsro_le32(s + 160);
	at = 192 + ((flags & F2FSRO_CP_LARGE_NAT) ? 4 : (payload != 0 ? 0 : sit_bytes));
	if (sit_bytes > F2FSRO_BLOCK || fs->nat_bytes > F2FSRO_BLOCK || at + fs->nat_bytes > F2FSRO_BLOCK) {
		return EINVAL;
	}
	fs->nat_bits = s + at;
	sum = f2fsro_le32(s + 140);
	if (sum >= F2FSRO_SEGMENT || (e = f2fsro_block(fs, cp + sum, journal)) != 0) {
		return sum >= F2FSRO_SEGMENT ? EINVAL : e;
	}
	fs->journal = journal + ((flags & F2FSRO_CP_COMPACT) ? 0 : 512 * 7);
	return 0;
}

/* the block of node `nid` of the inode `ino` into dst */
static int
f2fsro_node(struct f2fsro *fs, uint32_t nid, uint32_t ino, uint8_t *dst)
{
	uint32_t n = f2fsro_le16(fs->journal), at = 0, block = nid / F2FSRO_NATS, address;
	int e;

	for (uint32_t i = 0; i < n && i < F2FSRO_JOURNAL_NATS; i++) {
		const uint8_t *entry = fs->journal + 2 + 13 * i;

		if (f2fsro_le32(entry) == nid) {
			at = f2fsro_le32(entry + 9);
		}
	}
	if (at == 0) {
		if (nid == 0 || block >= fs->nat_blocks || block / 8 >= fs->nat_bytes) {
			return EIO;
		}
		address = fs->nat + block / F2FSRO_SEGMENT * 2 * F2FSRO_SEGMENT + block % F2FSRO_SEGMENT;
		if (fs->nat_bits[block / 8] & (0x80u >> (block & 7))) {
			address += F2FSRO_SEGMENT;
		}
		if ((e = f2fsro_block(fs, address, dst)) != 0) {
			return e;
		}
		at = f2fsro_le32(dst + 9 * (nid % F2FSRO_NATS) + 5);
	}
	if (at < fs->main) {
		return EIO;
	}
	if ((e = f2fsro_block(fs, at, dst)) != 0) {
		return e;
	}
	return f2fsro_le32(dst + 4072) == nid && f2fsro_le32(dst + 4076) == ino ? 0 : EIO;
}

/* an inode's address words: where they start, how many are there */
static bool
f2fsro_addresses(const struct f2fsro *fs, const uint8_t *inode, uint32_t *first, uint32_t *count)
{
	bool extra = (inode[3] & F2FSRO_IN_EXTRA) != 0;
	uint32_t skip = extra ? f2fsro_le16(inode + 360) / 4 : 0, xattr = 0;

	if (extra && (fs->features & F2FSRO_FLEXIBLE_XATTR)) {
		xattr = f2fsro_le16(inode + 362);
	} else if (inode[3] & (F2FSRO_IN_XATTR | F2FSRO_IN_DENTRY)) {
		xattr = 50;
	}
	if (skip + xattr + 1 >= 923) {
		return false;
	}
	*first = 360 + 4 * skip;
	*count = 923 - skip - xattr;
	return true;
}

/* the n-th block of the file whose inode is in the scratch's third block, into its fourth */
static int
f2fsro_data(struct f2fsro *fs, uint32_t ino, uint32_t n)
{
	const uint8_t *inode = fs->scratch + 2 * F2FSRO_BLOCK;
	uint8_t *dst = fs->scratch + 3 * F2FSRO_BLOCK;
	uint32_t first, count, at;
	int e;

	if (!f2fsro_addresses(fs, inode, &first, &count)) {
		return EIO;
	}
	if (n < count) {
		at = f2fsro_le32(inode + first + 4 * n);
	} else {
		uint32_t which = (n - count) / F2FSRO_DIRECT, nid;

		if (which > 1) {
			return EFBIG;
		}
		nid = f2fsro_le32(inode + 4052 + 4 * which);
		if (nid == 0) {
			at = 0;
		} else if ((e = f2fsro_node(fs, nid, ino, dst)) != 0) {
			return e;
		} else {
			at = f2fsro_le32(dst + 4 * ((n - count) % F2FSRO_DIRECT));
		}
	}
	if (at == 0 || at == UINT32_MAX) {
		memset(dst, 0, F2FSRO_BLOCK);           /* never written */
		return 0;
	}
	return at < fs->main ? EIO : f2fsro_block(fs, at, dst);
}

/* a name among `slots` directory slots: its inode's number, 0 if it is not there */
static uint32_t
f2fsro_find(const uint8_t *bits, const uint8_t *entries, const uint8_t *names, uint32_t slots, const char *name, uint32_t length)
{
	for (uint32_t i = 0; i < slots; i++) {
		if ((bits[i / 8] >> (i & 7) & 1) && f2fsro_le16(entries + 11 * i + 8) == length && length <= (slots - i) * 8 &&
		    memcmp(names + 8 * i, name, length) == 0) {
			return f2fsro_le32(entries + 11 * i + 4);
		}
	}
	return 0;
}

static int
f2fsro_lookup(struct f2fsro *fs, const char *name, uint32_t *ino)
{
	uint8_t *inode = fs->scratch + 2 * F2FSRO_BLOCK, *block = fs->scratch + 3 * F2FSRO_BLOCK;
	uint32_t first, count, length = (uint32_t)strlen(name);
	uint64_t size;
	int e;

	if ((e = f2fsro_node(fs, fs->root, fs->root, inode)) != 0) {
		return e;
	}
	if ((f2fsro_le16(inode) & 0xf000) != 0x4000 || !f2fsro_addresses(fs, inode, &first, &count)) {
		return EIO;
	}
	if (inode[2] & F2FSRO_ENCRYPTED) {
		return ENOTSUP;
	}
	if (inode[3] & F2FSRO_IN_DENTRY) {
		const uint8_t *at = inode + first + 4;
		uint32_t bytes = (count - 1) * 4, slots = bytes * 8 / (19 * 8 + 1), bitmap = (slots + 7) / 8;
		uint32_t gap = bytes - 19 * slots - bitmap;

		*ino = f2fsro_find(at, at + bitmap + gap, at + bitmap + gap + 11 * slots, slots, name, length);
		return *ino != 0 ? 0 : ENOENT;
	}
	size = f2fsro_le64(inode + 16);
	if (size > (uint64_t)F2FSRO_DIR_BLOCKS * F2FSRO_BLOCK) {
		return EFBIG;
	}
	for (uint32_t n = 0; (uint64_t)n * F2FSRO_BLOCK < size; n++) {
		if ((e = f2fsro_data(fs, fs->root, n)) != 0) {
			return e;
		}
		*ino = f2fsro_find(block, block + 30, block + 30 + 11 * F2FSRO_SLOTS, F2FSRO_SLOTS, name, length);
		if (*ino != 0) {
			return 0;
		}
	}
	return ENOENT;
}

/* the regular file `name` of the root directory into dst, at most cap bytes; *size gets its size. ENOSPC: it is larger than cap */
static int
f2fsro_read_file(struct f2fsro *fs, const char *name, uint8_t *dst, uint64_t cap, uint64_t *size)
{
	uint8_t *inode = fs->scratch + 2 * F2FSRO_BLOCK, *block = fs->scratch + 3 * F2FSRO_BLOCK;
	uint32_t ino, first, count;
	int e;

	*size = 0;
	if ((e = f2fsro_lookup(fs, name, &ino)) != 0 || (e = f2fsro_node(fs, ino, ino, inode)) != 0) {
		return e;
	}
	if ((f2fsro_le16(inode) & 0xf000) != 0x8000) {
		return EISDIR;
	}
	if ((inode[2] & F2FSRO_ENCRYPTED) || (f2fsro_le32(inode + 80) & F2FSRO_COMPRESSED)) {
		return ENOTSUP;
	}
	*size = f2fsro_le64(inode + 16);
	if (*size > cap) {
		return ENOSPC;
	}
	if (inode[3] & F2FSRO_IN_DATA) {
		if (!f2fsro_addresses(fs, inode, &first, &count) || *size > (count - 1) * 4) {
			return EIO;
		}
		memcpy(dst, inode + first + 4, *size);
		return 0;
	}
	for (uint64_t done = 0; done < *size; done += F2FSRO_BLOCK) {
		if ((e = f2fsro_data(fs, ino, (uint32_t)(done / F2FSRO_BLOCK))) != 0) {
			return e;
		}
		memcpy(dst + done, block, *size - done < F2FSRO_BLOCK ? *size - done : F2FSRO_BLOCK);
	}
	return 0;
}

#endif /* HAKIOS_F2FSRO_H */
