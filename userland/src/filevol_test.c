/*
 * Read-only APFS root test for the bounded file volume.
 *
 * The UFS file-volume device can perform extent-confined block writes when explicitly
 * enabled, but the APFS VFS in this XNU port deliberately mounts read-only. This test
 * verifies that a create request is refused with EROFS and never changes the APFS image.
 */
#include "mini.h"

enum { SCION_EROFS = 30 };

void
filevol_test_progress(const char *stage)
{
	int console = open("/dev/console", O_WRONLY, 0);

	if (console >= 0) {
		(void)write(console, "FILEVOL-TRACE: ", 15);
		(void)write(console, stage, strlen(stage));
		close(console);
	}
}

int
filevol_test_readonly(void)
{
	static const char path[] = "/.scion-filevol-selftest";
	int fd, error;

	filevol_test_progress("APFS_TEST:BEGIN\n");
	fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (fd < 0) {
		error = errno;
		printf("filevol-test: create %s refused: %s (%d)\n", path, strerror(error), error);
		if (error == SCION_EROFS) {
			filevol_test_progress("APFS_TEST:READONLY_REFUSAL\n");
			return 1;
		}
		filevol_test_progress("APFS_TEST:UNEXPECTED_ERRNO\n");
		return 0;
	}
	(void)close(fd);
	if (unlink(path) != 0) {
		printf("filevol-test: unexpected writable root; cleanup of %s failed: %s (%d)\n",
		    path, strerror(errno), errno);
	} else {
		printf("filevol-test: unexpected writable APFS root; removed %s\n", path);
	}
	filevol_test_progress("APFS_TEST:WRITE_WAS_ALLOWED\n");
	return 0;
}
