/* SPDX-License-Identifier: MIT-0 */
/*
 * renamex_np(RENAME_SWAP) on the HFS+ root (bsd/sweet_hfs/core/hfs_vnops.c, hfs_vnop_renamex_swap): the checks and the
 * order of catalog moves, as plain C over integers and two callbacks, so that tools/sweet_hfs_swap_test.c can run it on a
 * host against a model catalog with every move made to fail in turn. The kernel takes it through profiles/ios-27.copy.
 *
 * A is the item at fdvp/fname (parent pa), B the item at tdvp/tname (parent pb). The catalog has one record per name, so
 * the swap is three moves of cat_rename(), all inside ONE journal transaction with the catalog lock held exclusively:
 *
 *   1. A_TO_TMP  A: pa/fname -> pb/tmp      (tmp from shs_tmpname(); EEXIST there means "take the next name")
 *   2. B_TO_A    B: pb/tname -> pa/fname
 *   3. TMP_TO_B  A: pb/tmp   -> pb/tname
 *
 * Crash consistency is the journal's: a transaction reaches the disk whole or not at all, so after a crash the volume
 * shows the two names as before or swapped, never the temporary name. A move that fails returns before changing the
 * catalog (cat_rename undoes its own half-done insert/delete), and shs_run() then undoes the moves already made, in
 * reverse (UNDO_B, UNDO_A), so a failed swap leaves the catalog as it found it: SHS_UNDONE. Only if an undo fails as well
 * is the result SHS_BROKEN, and the kernel marks the volume inconsistent (fsck repairs it), as cat_rename does when its
 * own rollback fails. The B-tree space for the three moves is reserved first (cat_preflight), so in practice only an
 * I/O error can fail one.
 *
 * Contract: shs_check() first (with A and B's facts, under the four cnode locks), then shs_tree_check() for the
 * directory loops, then shs_run(); shs_foldercount() gives the parents' folder-count changes. No locks, no allocation.
 */
#ifndef HAKIOS_SWEET_HFS_SWAP_H
#define HAKIOS_SWEET_HFS_SWAP_H

#include <stdint.h>
#include <stddef.h>

#define SHS_ROOT_PARENT 1u      /* kHFSRootParentID: the parent of the root folder */
#define SHS_ROOT_FOLDER 2u      /* kHFSRootFolderID */
#define SHS_TMP_TRIES   8u      /* temporary names tried before giving up with EBUSY */
#define SHS_DEPTH_MAX   4096u   /* parent links walked before a tree is called looped (a damaged catalog) */

enum shs_move {
	SHS_A_TO_TMP,
	SHS_B_TO_A,
	SHS_TMP_TO_B,
	SHS_UNDO_B,             /* B: pa/fname -> pb/tname (the reverse of B_TO_A) */
	SHS_UNDO_A,             /* A: pb/tmp -> pa/fname (the reverse of A_TO_TMP) */
};

enum shs_result {
	SHS_DONE,               /* swapped */
	SHS_UNDONE,             /* failed; the catalog is as it was */
	SHS_BROKEN,             /* failed, and so did an undo: mark the volume inconsistent */
};

/* One catalog move: 0, or an errno with nothing changed. tmp_try selects the temporary name (shs_tmpname). */
typedef int (*shs_move_fn)(void *ctx, enum shs_move move, unsigned tmp_try);
/* The parent of directory cnid: 0, or an errno. */
typedef int (*shs_parent_fn)(void *ctx, uint32_t cnid, uint32_t *parent);

struct shs_item {
	uint32_t cnid;          /* the catalog record's id (a hard link's own link id) */
	uint32_t parent;        /* the parent directory's id */
	int isdir;
	int dirlink;            /* a directory hard link */
	int immutable;          /* UF/SF_IMMUTABLE or UF/SF_APPEND on the item */
	int parent_append;      /* UF/SF_APPEND on its parent */
};

/*
 * The checks that need no catalog walk. Returns 0 to go on, -1 when there is nothing to do (the two names are one item:
 * the swap is a no-op), or an errno.
 */
static inline int
shs_check(const struct shs_item *a, const struct shs_item *b)
{
	if (a->cnid == b->cnid) {
		return -1;
	}
	/* an item cannot become a child of itself: A into pb == A, B into pa == B */
	if (a->cnid == b->parent || b->cnid == a->parent) {
		return 22;      /* EINVAL */
	}
	if (a->cnid == SHS_ROOT_FOLDER || b->cnid == SHS_ROOT_FOLDER) {
		return 22;
	}
	if (a->immutable || b->immutable || a->parent_append || b->parent_append) {
		return 1;       /* EPERM */
	}
	/* as rename(2) on HFS: a directory hard link does not change parents */
	if (a->parent != b->parent && (a->dirlink || b->dirlink)) {
		return 1;
	}
	return 0;
}

/* Is anc the directory cnid or one of its ancestors? 1 yes, 0 no, or a negative errno (-62 ELOOP on a looped tree). */
static inline int
shs_is_ancestor(shs_parent_fn parent, void *ctx, uint32_t anc, uint32_t cnid)
{
	unsigned depth;

	for (depth = 0; depth < SHS_DEPTH_MAX; depth++) {
		uint32_t up = 0;
		int error;

		if (cnid == anc) {
			return 1;
		}
		if (cnid == SHS_ROOT_FOLDER || cnid == SHS_ROOT_PARENT || cnid == 0) {
			return 0;
		}
		error = parent(ctx, cnid, &up);
		if (error) {
			return -error;
		}
		cnid = up;
	}
	return -62;
}

/*
 * Directory loops: when the parents differ, a directory may not move under itself. A goes to pb, so A must not be pb or
 * an ancestor of it; B goes to pa likewise. Returns 0 or an errno (EINVAL for a loop).
 */
static inline int
shs_tree_check(const struct shs_item *a, const struct shs_item *b, shs_parent_fn parent, void *ctx)
{
	int r;

	if (a->parent == b->parent) {
		return 0;
	}
	if (a->isdir) {
		r = shs_is_ancestor(parent, ctx, a->cnid, b->parent);
		if (r != 0) {
			return r > 0 ? 22 : -r;
		}
	}
	if (b->isdir) {
		r = shs_is_ancestor(parent, ctx, b->cnid, a->parent);
		if (r != 0) {
			return r > 0 ? 22 : -r;
		}
	}
	return 0;
}

/* The temporary name of try t for item cnid: ".sweet-hfs-swap.<cnid>.<t>", NUL-terminated. Returns its length. */
static inline size_t
shs_tmpname(char *buf, size_t size, uint32_t cnid, unsigned t)
{
	static const char pfx[] = ".sweet-hfs-swap.";
	char digits[24];
	size_t n = 0, i, k;

	if (size < sizeof(pfx) + 24) {
		if (size) {
			buf[0] = '\0';
		}
		return 0;
	}
	for (i = 0; pfx[i]; i++) {
		buf[n++] = pfx[i];
	}
	k = 0;
	do {
		digits[k++] = (char)('0' + cnid % 10);
		cnid /= 10;
	} while (cnid);
	while (k) {
		buf[n++] = digits[--k];
	}
	buf[n++] = '.';
	k = 0;
	do {
		digits[k++] = (char)('0' + t % 10);
		t /= 10;
	} while (t);
	while (k) {
		buf[n++] = digits[--k];
	}
	buf[n] = '\0';
	return n;
}

/*
 * The three moves, undone in reverse on a failure. *error gets the first failure (EBUSY when every temporary name was
 * taken). *tmp_try_out gets the temporary name's try used (for the caller's bookkeeping).
 */
static inline enum shs_result
shs_run(shs_move_fn move, void *ctx, int *error, unsigned *tmp_try_out)
{
	unsigned t;
	int e = 17;     /* EEXIST */

	*error = 0;
	for (t = 0; t < SHS_TMP_TRIES; t++) {
		e = move(ctx, SHS_A_TO_TMP, t);
		if (e != 17) {
			break;
		}
	}
	if (tmp_try_out) {
		*tmp_try_out = t;
	}
	if (e) {
		*error = e == 17 ? 16 /* EBUSY */ : e;
		return SHS_UNDONE;
	}
	e = move(ctx, SHS_B_TO_A, t);
	if (e) {
		*error = e;
		return move(ctx, SHS_UNDO_A, t) ? SHS_BROKEN : SHS_UNDONE;
	}
	e = move(ctx, SHS_TMP_TO_B, t);
	if (e) {
		*error = e;
		if (move(ctx, SHS_UNDO_B, t)) {
			return SHS_BROKEN;
		}
		return move(ctx, SHS_UNDO_A, t) ? SHS_BROKEN : SHS_UNDONE;
	}
	return SHS_DONE;
}

/*
 * The folder-count changes of the parents (HFS+ kHFSHasFolderCountMask): pa loses A and gains B, pb the reverse. The
 * entry counts do not change.
 */
static inline void
shs_foldercount(const struct shs_item *a, const struct shs_item *b, int *dpa, int *dpb)
{
	*dpa = 0;
	*dpb = 0;
	if (a->parent == b->parent) {
		return;
	}
	*dpa = (b->isdir ? 1 : 0) - (a->isdir ? 1 : 0);
	*dpb = (a->isdir ? 1 : 0) - (b->isdir ? 1 : 0);
}

#endif /* HAKIOS_SWEET_HFS_SWAP_H */
