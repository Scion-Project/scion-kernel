/* SPDX-License-Identifier: MIT-0 */
/* tools/usbdrop_share_test.c: usbdrop_share.h over an image file: "IMAGE FOLDER build", then lines on stdin: "sync" after each change
 * somebody else made to the image; "q" ends */
#include "../userland/src/usbdrop_share.h"
static int fd;
static int rd(void *c, uint64_t o, void *t, size_t n) { (void)c; return pread(fd, t, n, (off_t)o) == (ssize_t)n ? 0 : -1; }
static int wr(void *c, uint64_t o, const void *t, size_t n) { (void)c; return pwrite(fd, t, n, (off_t)o) == (ssize_t)n ? 0 : -1; }
static void ch(void *c, const char *p) { (void)c; printf("changed %s\n", strrchr(p, '/') + 1); }
int main(int argc, char **argv)
{
	static struct share s;
	struct stat st;
	char line[64];
	if (argc != 3 || (fd = open(argv[1], O_RDWR)) < 0 || fstat(fd, &st) != 0) return 2;
	s = (struct share){ .read = rd, .write = wr, .volume_bytes = (uint64_t)st.st_size, .budget = (uint64_t)st.st_size / 2, .folder = argv[2],
	    .uid = getuid(), .gid = getgid(), .changed = ch };
	printf("build %d", share_build(&s)); printf(" items %zu skipped %u\n", s.n_items, s.skipped); fflush(stdout);
	while (fgets(line, sizeof(line), stdin) != NULL && line[0] != 'q') {
		int r = share_sync(&s, NULL);
		printf("sync %d items %zu\n", r, s.n_items); fflush(stdout);
	}
	share_forget(&s);
	return 0;
}
