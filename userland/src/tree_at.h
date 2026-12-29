/* SPDX-License-Identifier: MIT-0 */
/*
 * tree_at.h: rm -rf of one name in a directory that is held open, for usbdropd (as root) and sideload_uninstall.h (in
 * SpringBoard). Every step is taken from an open directory and no link is followed, so somebody who swaps a directory for a
 * link meanwhile cannot lead it out of the tree. tools/usbdrop_test.py checks it (tools/usbdrop_share_test.c's "remove").
 */
#ifndef _TREE_AT_H_
#define _TREE_AT_H_

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define TREE_DEPTH      100     /* a directory stays open for each level */

static inline int
tree_remove_level(int dir, const char *name, uint64_t inode, int depth)
{
	struct stat st;
	struct dirent *de;
	DIR *d;
	int fd, removed, failed;

	if (fstatat(dir, name, &st, AT_SYMLINK_NOFOLLOW) != 0) {
		return errno == ENOENT ? 0 : -1;
	}
	if (inode != 0 && st.st_ino != inode) {
		errno = ESTALE;
		return -1;
	}
	if (!S_ISDIR(st.st_mode)) {
		return unlinkat(dir, name, 0);
	}
	if (depth >= TREE_DEPTH) {
		errno = ELOOP;
		return -1;
	}
	if ((fd = openat(dir, name, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)) < 0) {
		return -1;
	}
	if ((inode != 0 && (fstat(fd, &st) != 0 || st.st_ino != inode)) || (d = fdopendir(fd)) == NULL) {
		close(fd);
		errno = ESTALE;
		return -1;
	}
	do {                    /* again while something went: a listing may leave out entries when others are deleted under it */
		removed = failed = 0;
		rewinddir(d);
		while ((de = readdir(d)) != NULL) {
			if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) {
				continue;
			}
			if (tree_remove_level(fd, de->d_name, 0, depth + 1) == 0) {
				removed++;
			} else {
				failed = errno;
			}
		}
	} while (removed != 0);
	closedir(d);
	if (failed != 0) {
		errno = failed;
		return -1;
	}
	return unlinkat(dir, name, AT_REMOVEDIR);
}

/* name in dir and all below it; inode: only if it still is that one, 0: whatever it is. 0: gone, or there was none; -1: errno */
static inline int
tree_remove_at(int dir, const char *name, uint64_t inode)
{
	return tree_remove_level(dir, name, inode, 0);
}

#endif /* _TREE_AT_H_ */
