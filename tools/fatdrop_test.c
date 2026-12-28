/* SPDX-License-Identifier: MIT-0 */
/* tools/fatdrop_test.c: fatdrop.h on a volume image. "IMAGE list", "IMAGE cat NAME" (to stdout), "IMAGE fuzz N": N runs with bytes
 * of the metadata changed at random, which must end, without a sanitizer's complaint. */
#include <stdio.h>
#include <stdlib.h>
#include "../userland/src/fatdrop.h"

static uint8_t *img;
static uint64_t size;
static uint64_t sunk;
static const char *want;
static struct fatdrop_file found;

static int rd(void *c, uint64_t o, void *t, size_t n) { (void)c; if (o > size || n > size - o) return -1; memcpy(t, img + o, n); return 0; }
static int list(void *c, const struct fatdrop_file *f) { (void)c; printf("%u\t%s\n", f->size, f->name); return 0; }
static int find(void *c, const struct fatdrop_file *f) { (void)c; if (strcmp(f->name, want) != 0) return 0; found = *f; return 1; }
static int out(void *c, const void *d, size_t n) { return fwrite(d, 1, n, (FILE *)c) != n; }
static int count(void *c, const void *d, size_t n) { (void)c; (void)d; sunk += n; return 0; }
static int list0(void *c, const struct fatdrop_file *f) { (void)c; (void)f; return 0; }
static uint8_t buf[256 * 1024];
static int each(void *c, const struct fatdrop_file *f)
{
	sunk = 0;
	if (f->attr & 0x10) { (void)fatdrop_list(c, f->first_cluster, list0, NULL); return 0; }
	int r = fatdrop_extract(c, f, count, NULL, buf, sizeof(buf));
	if (sunk > f->size || (r == 0 && sunk != f->size)) abort();
	return 0;
}

int main(int argc, char **argv)
{
	struct fatdrop v;
	FILE *f = fopen(argv[1], "rb");

	if (argc < 3 || f == NULL) return 2;
	fseek(f, 0, SEEK_END); size = (uint64_t)ftell(f); rewind(f);
	img = malloc(size);
	if (fread(img, 1, size, f) != size) return 2;
	if (strcmp(argv[2], "fuzz") == 0) {
		int ok = 0;
		srand(1);
		for (int i = 0; i < atoi(argv[3]); i++) {
			uint64_t at[6]; uint8_t old[6];
			uint64_t meta = (32 + 2 * (uint64_t)fatdrop_le32(img + 36)) * 512;
			for (int k = 0; k < 6; k++) {
				uint64_t o = k == 0 ? (uint64_t)rand() % 64 : k < 3 ? 32 * 512 + (uint64_t)rand() % 4096 : meta + (uint64_t)rand() % 1024;
				if (i % 4 != 0 && k == 0) o = meta + 11;
				at[k] = o; old[k] = img[o]; img[o] = (uint8_t)rand();
			}
			if (fatdrop_open(&v, rd, NULL, size) == 0) { ok++; (void)fatdrop_list(&v, 0, each, &v); }
			for (int k = 5; k >= 0; k--) img[at[k]] = old[k];
		}
		printf("fuzz: %s runs, %d opened\n", argv[3], ok);
		return 0;
	}
	if (fatdrop_open(&v, rd, NULL, size) != 0) return 3;
	if (strcmp(argv[2], "list") == 0) return fatdrop_list(&v, 0, list, NULL) != 0;
	want = argv[3];
	if (fatdrop_list(&v, 0, find, NULL) != 1) return 4;
	return fatdrop_extract(&v, &found, out, stdout, buf, sizeof(buf)) != 0;
}
