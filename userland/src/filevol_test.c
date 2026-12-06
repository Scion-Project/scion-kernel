/*
 * End-to-end write test for the bounded APFS file volume.
 *
 * This runs only when init receives filevol_selftest=1 on a writable
 * file-backed APFS root. The kernel's UFS policy still confines writes to
 * the validated extents of the system image.
 */
#include "mini.h"

int
filevol_test_write(const char *base)
{
	static const char payload[] = "SCION-FILEVOL-APFS-WRITE-READ-UNLINK";
	static const char suffix[] = "/share/.scion-filevol-selftest";
	char path[256], back[sizeof(payload)];
	size_t nbase = strlen(base);
	int fd, good = 1, created = 0;
	ssize_t n;

	if (nbase + sizeof(suffix) > sizeof(path)) {
		good = 0;
	} else {
		strcpy(path, base);
		strcpy(path + nbase, suffix);
	}
	fd = good ? open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600) : -1;
	if (fd < 0) {
		good = 0;
	} else {
		created = 1;
		if (write(fd, payload, sizeof(payload)) != (ssize_t)sizeof(payload) || fsync(fd) != 0) {
			good = 0;
		}
		if (close(fd) != 0) {
			good = 0;
		}
	}
	fd = good ? open(path, O_RDONLY, 0) : -1;
	n = fd >= 0 ? read(fd, back, sizeof(back)) : -1;
	if (fd >= 0 && close(fd) != 0) {
		good = 0;
	}
	if (n != (ssize_t)sizeof(payload) || memcmp(back, payload, sizeof(payload)) != 0) {
		good = 0;
	}
	if (created && unlink(path) != 0) {
		good = 0;
	}
	if (good) {
		printf("FILEVOL-APFS-TEST: PASS write/read/unlink through the file-backed APFS root\\n");
	} else {
		printf("FILEVOL-APFS-TEST: FAIL write/read/unlink through the file-backed APFS root\\n");
	}
	return good;
}
