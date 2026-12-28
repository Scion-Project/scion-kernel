/* SPDX-License-Identifier: MIT-0 */
/* tools/ipazip_test.c: ipazip.h on an archive: "FILE DEST"; prints the bundle's name, or why not (exit 1) */
#include "../userland/src/ipazip.h"
int main(int argc, char **argv)
{
	struct ipazip z;
	int fd = argc == 3 ? open(argv[1], O_RDONLY) : -1;
	if (fd < 0) return 2;
	if (ipazip_open(&z, fd) != 0) { printf("open: %s\n", z.error); return 1; }
	int r = ipazip_unpack(&z, argv[2]);
	if (r == 0) printf("%s %llu\n", z.app, (unsigned long long)ipazip_total(&z)); else printf("unpack: %s\n", z.error);
	ipazip_close(&z);
	return r != 0;
}
