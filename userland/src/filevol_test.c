/*
 * End-to-end write test for the bounded APFS file volume.
 *
 * This runs only when init receives filevol_qemu_test=1 on a writable
 * file-backed APFS root. The kernel's UFS policy still confines writes to
 * the validated extents of the system image.
 */
#include "mini.h"

void
filevol_test_progress(const char *stage)
{
	static const char path[] = "/etc/.scion-filevol-progress";
	int fd = open(path, O_WRONLY | O_CREAT | O_APPEND, 0600);
	int console = open("/dev/console", O_WRONLY, 0);

	if (console >= 0) {
		(void)write(console, "FILEVOL-TRACE: ", 15);
		(void)write(console, stage, strlen(stage));
		close(console);
	}
	if (fd < 0) {
		return;
	}
	(void)write(fd, stage, strlen(stage));
	(void)fsync(fd);
	close(fd);
	if (strcmp(stage, "INIT:TEST_FILES_DONE\n") == 0) {
		(void)unlink(path);
	}
}

int
filevol_test_write(void)
{
	static const char payload[] = "SCION-FILEVOL-APFS-WRITE-READ-UNLINK";
	static const char path[] = "/etc/.scion-filevol-selftest";
	char back[sizeof(payload)];
	int fd, good = 1, created = 0, create_error = 0;
	ssize_t n;

	filevol_test_progress("APFS_TEST:BEGIN\n");
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0) {
		create_error = errno;
		printf("filevol-test: create %s: %s (%d)\n", path, strerror(create_error), create_error);
		filevol_test_progress("APFS_TEST:CREATE_OPEN_FAIL\n");
		good = 0;
	} else {
		filevol_test_progress("APFS_TEST:CREATE_OPEN_OK\n");
		created = 1;
		if (write(fd, payload, sizeof(payload)) != (ssize_t)sizeof(payload) || fsync(fd) != 0) {
			filevol_test_progress("APFS_TEST:WRITE_FSYNC_FAIL\n");
			good = 0;
		} else {
			filevol_test_progress("APFS_TEST:WRITE_FSYNC_OK\n");
		}
		if (close(fd) != 0) {
			good = 0;
		}
	}
	filevol_test_progress("APFS_TEST:CREATE_CLOSE_DONE\n");
	fd = good ? open(path, O_RDONLY, 0) : -1;
	n = fd >= 0 ? read(fd, back, sizeof(back)) : -1;
	if (fd >= 0 && close(fd) != 0) {
		good = 0;
	}
	filevol_test_progress(n == (ssize_t)sizeof(payload) ? "APFS_TEST:READ_DONE\n" : "APFS_TEST:READ_FAIL\n");
	if (n != (ssize_t)sizeof(payload)) {
		good = 0;
	} else if (memcmp(back, payload, sizeof(payload)) != 0) {
		good = 0;
	}
	if (created && unlink(path) != 0) {
		filevol_test_progress("APFS_TEST:UNLINK_FAIL\n");
		good = 0;
	} else if (created) {
		filevol_test_progress("APFS_TEST:UNLINK_OK\n");
	}
	if (good) {
		printf("FILEVOL-APFS-TEST: PASS write/read/unlink through the file-backed APFS root\n");
	} else {
		printf("FILEVOL-APFS-TEST: FAIL write/read/unlink through the file-backed APFS root\n");
	}
	return good;
}
