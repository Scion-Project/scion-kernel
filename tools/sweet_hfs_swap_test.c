/* SPDX-License-Identifier: MIT-0 */
/*
 * Host test of drivers/storage/hfs/hakios.sweet_hfs_swap.h, the renamex_np(RENAME_SWAP) plan of the HFS+ root: a model
 * catalog (one record per (parent, name), moves that behave as cat_rename: EEXIST on a taken name, EINVAL when a
 * directory would move under itself, nothing changed on a failure) over random trees of files and directories, random
 * pairs (same parent, different parents, ancestors, a pair with itself, file/directory mixes), with every move made to
 * fail in turn, every undo made to fail in turn, and the temporary names already taken. Checked: a swap that succeeds
 * leaves A under B's old name and B under A's and changes nothing else; a swap that fails leaves the catalog exactly as it
 * was unless an undo failed too (SHS_BROKEN, and only then); no temporary name is ever left behind on DONE/UNDONE; the
 * loop check agrees with an independent one; the folder-count changes match a recount; a looped (damaged) tree ends the
 * ancestor walk with ELOOP. Run by tools/sweet-hfs-swap-test.sh under the address and undefined-behaviour sanitizers.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../drivers/storage/hfs/hakios.sweet_hfs_swap.h"

#define NMAX 64
#define NAMELEN 48

struct node {
	uint32_t cnid, parent;
	int isdir, used;
	char name[NAMELEN];
};

struct cat {
	struct node n[NMAX];
	int count;
	/* the swap in progress */
	uint32_t a, b, pa, pb;
	char fname[NAMELEN], tname[NAMELEN];
	/* failure injection */
	int calls, fail_call;           /* the fail_call'th move (1-based) fails with EIO; 0: none */
	int undo_fail;                  /* the undo_fail'th undo fails; 0: none */
	int undos;
	int parent_fail;                /* the parent lookup fails with EIO */
};

static unsigned failures, runs, done_n, undone_n, broken_n, noop_n, refused_n, busy_n;

#define CHECK(c, ...) do { if (!(c)) { failures++; fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__); \
	fprintf(stderr, __VA_ARGS__); fputc('\n', stderr); if (failures > 20) exit(1); } } while (0)

static uint64_t rng;
static uint32_t
rnd(uint32_t n)
{
	rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17;
	return (uint32_t)(rng % n);
}

static struct node *
find_cnid(struct cat *c, uint32_t cnid)
{
	for (int i = 0; i < c->count; i++) {
		if (c->n[i].used && c->n[i].cnid == cnid) {
			return &c->n[i];
		}
	}
	return NULL;
}

static struct node *
find_name(struct cat *c, uint32_t parent, const char *name)
{
	for (int i = 0; i < c->count; i++) {
		if (c->n[i].used && c->n[i].parent == parent && strcmp(c->n[i].name, name) == 0) {
			return &c->n[i];
		}
	}
	return NULL;
}

static int
model_parent(void *ctx, uint32_t cnid, uint32_t *parent)
{
	struct cat *c = ctx;
	struct node *x;

	if (c->parent_fail) {
		return 5;
	}
	x = find_cnid(c, cnid);
	if (x == NULL) {
		return 2;       /* ENOENT */
	}
	*parent = x->parent;
	return 0;
}

/* cat_rename's own rule: a directory moving to another parent may not land under itself. */
static int
oracle_under(struct cat *c, uint32_t dir, uint32_t where)
{
	for (int guard = 0; guard < NMAX + 2; guard++) {
		if (where == dir) {
			return 1;
		}
		if (where == SHS_ROOT_FOLDER || where == SHS_ROOT_PARENT) {
			return 0;
		}
		struct node *x = find_cnid(c, where);
		if (x == NULL) {
			return 0;
		}
		where = x->parent;
	}
	return 1;
}

static int
cat_move(struct cat *c, uint32_t fromp, const char *from, uint32_t top, const char *to)
{
	struct node *x = find_name(c, fromp, from);

	if (x == NULL) {
		return 2;
	}
	if (find_name(c, top, to) != NULL) {
		return 17;
	}
	if (x->isdir && fromp != top && oracle_under(c, x->cnid, top)) {
		return 22;
	}
	x->parent = top;
	snprintf(x->name, sizeof(x->name), "%s", to);
	return 0;
}

static int
model_move(void *ctx, enum shs_move m, unsigned t)
{
	struct cat *c = ctx;
	char tmp[NAMELEN];

	c->calls++;
	if (m == SHS_UNDO_A || m == SHS_UNDO_B) {
		c->undos++;
		if (c->undo_fail == c->undos) {
			return 5;
		}
	} else if (c->fail_call == c->calls) {
		return 5;       /* EIO, before any change */
	}
	shs_tmpname(tmp, sizeof(tmp), c->a, t);
	switch (m) {
	case SHS_A_TO_TMP: return cat_move(c, c->pa, c->fname, c->pb, tmp);
	case SHS_B_TO_A:   return cat_move(c, c->pb, c->tname, c->pa, c->fname);
	case SHS_TMP_TO_B: return cat_move(c, c->pb, tmp, c->pb, c->tname);
	case SHS_UNDO_B:   return cat_move(c, c->pa, c->fname, c->pb, c->tname);
	case SHS_UNDO_A:   return cat_move(c, c->pb, tmp, c->pa, c->fname);
	}
	return 22;
}

static void
build(struct cat *c, int count)
{
	memset(c, 0, sizeof(*c));
	c->n[0] = (struct node){ .cnid = SHS_ROOT_FOLDER, .parent = SHS_ROOT_PARENT, .isdir = 1, .used = 1, .name = "root" };
	c->count = 1;
	for (int i = 1; i < count; i++) {
		struct node *p;
		do {
			p = &c->n[rnd((uint32_t)i)];
		} while (!p->isdir);
		c->n[i].cnid = 16 + (uint32_t)i * 3;
		c->n[i].parent = p->cnid;
		c->n[i].isdir = rnd(2);
		c->n[i].used = 1;
		snprintf(c->n[i].name, NAMELEN, "n%d", i);
		c->count++;
	}
}

static int
same(const struct cat *x, const struct cat *y)
{
	if (x->count != y->count) {
		return 0;
	}
	for (int i = 0; i < x->count; i++) {
		if (x->n[i].cnid != y->n[i].cnid || x->n[i].parent != y->n[i].parent || strcmp(x->n[i].name, y->n[i].name)) {
			return 0;
		}
	}
	return 1;
}

static int
has_tmp(const struct cat *c)
{
	for (int i = 0; i < c->count; i++) {
		if (strncmp(c->n[i].name, ".sweet-hfs-swap.", 16) == 0) {
			return 1;
		}
	}
	return 0;
}

static int
dirs_in(const struct cat *c, uint32_t parent)
{
	int k = 0;
	for (int i = 0; i < c->count; i++) {
		k += c->n[i].used && c->n[i].isdir && c->n[i].parent == parent;
	}
	return k;
}

/* One swap of nodes ia, ib of a fresh copy of base, with the given failure plan and taken temporary names. */
static void
one(const struct cat *base, int ia, int ib, int fail_call, int undo_fail, int taken)
{
	struct cat c = *base, before;
	struct shs_item a, b;
	int error = 0, r, dpa, dpb;
	unsigned t = 0;
	enum shs_result res;

	runs++;
	c.a = c.n[ia].cnid; c.b = c.n[ib].cnid;
	c.pa = c.n[ia].parent; c.pb = c.n[ib].parent;
	snprintf(c.fname, NAMELEN, "%s", c.n[ia].name);
	snprintf(c.tname, NAMELEN, "%s", c.n[ib].name);
	/* someone already holds the first `taken` temporary names in pb */
	for (int k = 0; k < taken && c.count < NMAX; k++) {
		struct node *x = &c.n[c.count++];
		x->cnid = 1000 + (uint32_t)k; x->parent = c.pb; x->isdir = 0; x->used = 1;
		shs_tmpname(x->name, NAMELEN, c.a, (unsigned)k);
	}
	before = c;
	c.fail_call = fail_call;
	c.undo_fail = undo_fail;

	a = (struct shs_item){ .cnid = c.a, .parent = c.pa, .isdir = c.n[ia].isdir };
	b = (struct shs_item){ .cnid = c.b, .parent = c.pb, .isdir = c.n[ib].isdir };

	int expect_loop = c.a == c.pb || c.b == c.pa ||
	    (c.pa != c.pb && ((a.isdir && oracle_under(&c, c.a, c.pb)) || (b.isdir && oracle_under(&c, c.b, c.pa))));

	r = shs_check(&a, &b);
	if (ia == ib) {
		CHECK(r == -1, "a pair with itself: %d", r);
		noop_n++;
		return;
	}
	if (r == 0) {
		r = shs_tree_check(&a, &b, model_parent, &c);
	}
	CHECK((r == 22) == expect_loop, "loop check %d, oracle %d (a %u in %u, b %u in %u)", r, expect_loop, c.a, c.pa, c.b, c.pb);
	if (r) {
		CHECK(same(&c, &before), "a refused swap changed the catalog");
		refused_n++;
		return;
	}
	shs_foldercount(&a, &b, &dpa, &dpb);
	int da0 = dirs_in(&c, c.pa), db0 = dirs_in(&c, c.pb);

	res = shs_run(model_move, &c, &error, &t);
	if (fail_call == 0) {
		CHECK((res == SHS_DONE) == (taken < (int)SHS_TMP_TRIES), "no failure injected, %d names taken: result %d error %d",
		    taken, (int)res, error);
	}
	if (res == SHS_DONE) {
		done_n++;
		CHECK(error == 0, "done with error %d", error);
		CHECK(fail_call == 0 || fail_call > 3 + (int)t, "done though move %d failed", fail_call);
		CHECK(taken < (int)SHS_TMP_TRIES, "done with every temporary name taken");
		struct node *na = find_cnid(&c, c.a), *nb = find_cnid(&c, c.b);
		CHECK(na->parent == c.pb && strcmp(na->name, c.tname) == 0, "A not at B's name");
		CHECK(nb->parent == c.pa && strcmp(nb->name, c.fname) == 0, "B not at A's name");
		for (int i = 0; i < c.count; i++) {
			if (c.n[i].cnid != c.a && c.n[i].cnid != c.b) {
				CHECK(c.n[i].parent == before.n[i].parent && !strcmp(c.n[i].name, before.n[i].name), "a bystander moved");
			}
		}
		CHECK(dirs_in(&c, c.pa) == da0 + dpa + (c.pa == c.pb ? 0 : 0), "pa folder count");
		CHECK(dirs_in(&c, c.pb) == db0 + dpb, "pb folder count");
		CHECK(!has_tmp(&c) || taken, "a temporary name left behind");
	} else if (res == SHS_UNDONE) {
		undone_n++;
		CHECK(error != 0, "undone with no error");
		CHECK(same(&c, &before), "an undone swap changed the catalog (fail %d undo %d)", fail_call, undo_fail);
		if (taken >= (int)SHS_TMP_TRIES && (fail_call == 0 || fail_call > (int)SHS_TMP_TRIES)) {
			CHECK(error == 16, "every temporary name taken: %d, want EBUSY", error);
			busy_n++;
		}
	} else {
		broken_n++;
		CHECK(undo_fail != 0, "broken with no failed undo");
		CHECK(error == 5, "broken: first error %d", error);
	}
	if (undo_fail == 0) {
		CHECK(res != SHS_BROKEN, "broken without an undo failing");
	}
}

static void
test_tmpname(void)
{
	char x[NAMELEN], y[NAMELEN], small[8];
	size_t n = shs_tmpname(x, sizeof(x), 0xffffffffu, SHS_TMP_TRIES - 1);
	CHECK(n == strlen(x) && n < 64 && n > 16, "tmpname length %zu", n);
	CHECK(strcmp(x, ".sweet-hfs-swap.4294967295.7") == 0, "tmpname %s", x);
	shs_tmpname(y, sizeof(y), 0xffffffffu, SHS_TMP_TRIES - 2);
	CHECK(strcmp(x, y) != 0, "tries share a name");
	CHECK(shs_tmpname(small, sizeof(small), 5, 0) == 0 && small[0] == 0, "short buffer");
}

static void
test_loop(void)
{
	struct cat c;
	memset(&c, 0, sizeof(c));
	/* 20 -> 21 -> 20: a damaged catalog */
	c.n[0] = (struct node){ .cnid = 20, .parent = 21, .isdir = 1, .used = 1 };
	c.n[1] = (struct node){ .cnid = 21, .parent = 20, .isdir = 1, .used = 1 };
	c.count = 2;
	CHECK(shs_is_ancestor(model_parent, &c, 99, 20) == -62, "a looped tree must give ELOOP");
	c.parent_fail = 1;
	CHECK(shs_is_ancestor(model_parent, &c, 99, 20) == -5, "a lookup error must come back");
	struct shs_item a = { .cnid = 99, .parent = 20, .isdir = 1 }, b = { .cnid = 98, .parent = 30, .isdir = 0 };
	CHECK(shs_tree_check(&a, &b, model_parent, &c) == 5, "tree check passes the lookup error");
}

static void
test_rules(void)
{
	struct shs_item a = { .cnid = 30, .parent = 2, .isdir = 1 }, b = { .cnid = 31, .parent = 40, .isdir = 1 };
	CHECK(shs_check(&a, &b) == 0, "plain pair");
	b.dirlink = 1;
	CHECK(shs_check(&a, &b) == 1, "a directory hard link changing parents");
	b.parent = 2;
	CHECK(shs_check(&a, &b) == 0, "a directory hard link in the same parent");
	b.dirlink = 0; a.immutable = 1;
	CHECK(shs_check(&a, &b) == 1, "immutable");
	a.immutable = 0; b.parent_append = 1;
	CHECK(shs_check(&a, &b) == 1, "append-only parent");
	b.parent_append = 0; b.cnid = 2;
	CHECK(shs_check(&a, &b) == 22, "the root folder");
	b.cnid = 31; b.parent = 30;
	CHECK(shs_check(&a, &b) == 22, "B in A");
	int dpa, dpb;
	a.isdir = 1; b.isdir = 0; b.parent = 50;
	shs_foldercount(&a, &b, &dpa, &dpb);
	CHECK(dpa == -1 && dpb == 1, "dir/file folder counts %d %d", dpa, dpb);
	b.parent = a.parent;
	shs_foldercount(&a, &b, &dpa, &dpb);
	CHECK(dpa == 0 && dpb == 0, "same parent folder counts");
}

int
main(int argc, char **argv)
{
	unsigned seeds = argc > 1 ? (unsigned)atoi(argv[1]) : 400;

	test_tmpname();
	test_loop();
	test_rules();
	for (unsigned s = 1; s <= seeds; s++) {
		struct cat base;
		rng = 0x9e3779b97f4a7c15ull * s + 1;
		build(&base, 6 + (int)rnd(30));
		for (int pair = 0; pair < 12; pair++) {
			int ia = 1 + (int)rnd((uint32_t)base.count - 1), ib = 1 + (int)rnd((uint32_t)base.count - 1);
			if (pair == 0) {
				ib = ia;
			}
			for (int fail = 0; fail <= 4 + (int)SHS_TMP_TRIES; fail++) {
				for (int undo = 0; undo <= 2; undo++) {
					one(&base, ia, ib, fail, undo, 0);
				}
			}
			one(&base, ia, ib, 0, 0, 1 + (int)rnd(SHS_TMP_TRIES - 1));
			one(&base, ia, ib, 0, 0, (int)SHS_TMP_TRIES);
			one(&base, ia, ib, 3, 1, 2);
		}
	}
	printf("sweet_hfs_swap: %u runs: %u swapped, %u undone (%u EBUSY), %u broken (an undo failed), %u refused, %u no-op; %u failures\n",
	    runs, done_n, undone_n, busy_n, broken_n, refused_n, noop_n, failures);
	if (done_n == 0 || undone_n == 0 || broken_n == 0 || refused_n == 0 || busy_n == 0) {
		printf("sweet_hfs_swap: a class of outcome never happened: the test is not testing\n");
		return 1;
	}
	return failures ? 1 : 0;
}
