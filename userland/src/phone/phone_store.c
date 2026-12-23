/* SPDX-License-Identifier: MIT-0 */
/* phone_store.c: see phone_store.h */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include "phone_store.h"

static void
path_of(const struct phone_store *s, uint32_t id, const char *end, char out[240])
{
	snprintf(out, 240, "%s/%010u.%s", s->dir, id, end);
}

/* "0000000012.pdu": 12; anything else: 0 */
static uint32_t
id_of(const char *name)
{
	unsigned long long v;

	if (strlen(name) != 14 || strspn(name, "0123456789") != 10 || strcmp(name + 10, ".pdu") != 0) {
		return 0;
	}
	v = strtoull(name, NULL, 10);
	return v < UINT32_MAX ? (uint32_t)v : 0;
}

/* out to the storage itself: on Apple's systems fsync() leaves it in the drive's own memory */
static bool
force_out(int fd)
{
#ifdef F_FULLFSYNC
	if (fcntl(fd, F_FULLFSYNC) == 0) {
		return true;
	}
#endif
	return fsync(fd) == 0;
}

static bool
force_dir(const struct phone_store *s)
{
	int fd = open(s->dir, O_RDONLY | O_CLOEXEC);
	bool ok = fd >= 0 && force_out(fd);

	if (fd >= 0) {
		close(fd);
	}
	return ok;
}

bool
phone_store_open(struct phone_store *s, const char *dir)
{
	struct dirent *e;
	struct stat st;
	DIR *d;

	memset(s, 0, sizeof(*s));
	if (snprintf(s->dir, sizeof(s->dir), "%s", dir) >= (int)sizeof(s->dir) || (mkdir(dir, 0700) != 0 && errno != EEXIST) ||
	    lstat(dir, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() || chmod(dir, 0700) != 0 || (d = opendir(dir)) == NULL) {
		return false;
	}
	while ((e = readdir(d)) != NULL) {
		uint32_t id = id_of(e->d_name);

		s->last = id > s->last ? id : s->last;
		if (strlen(e->d_name) == 14 && strcmp(e->d_name + 10, ".new") == 0) {
			(void)unlinkat(dirfd(d), e->d_name, 0);         /* (never finished, and never acknowledged) */
		}
	}
	closedir(d);
	return true;
}

uint32_t
phone_store_put(struct phone_store *s, const uint8_t *pdu, uint32_t n)
{
	char new[240], name[240];
	uint32_t id = s->last + 1;
	bool ok;
	int fd;

	if (id == 0 || id == UINT32_MAX || n == 0) {
		return 0;
	}
	path_of(s, id, "new", new);
	path_of(s, id, "pdu", name);
	if ((fd = open(new, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600)) < 0) {
		(void)unlink(new);
		return 0;
	}
	ok = write(fd, pdu, n) == (ssize_t)n && force_out(fd);
	ok = close(fd) == 0 && ok;
	if (!ok || rename(new, name) != 0) {
		(void)unlink(new);
		return 0;
	}
	s->last = id;
	if (!force_dir(s)) {
		(void)unlink(name);
		return 0;
	}
	return id;
}

uint32_t
phone_store_next(const struct phone_store *s, uint32_t after, uint8_t *pdu, uint32_t *n, int64_t *arrived)
{
	uint32_t room = *n;

	for (;;) {
		uint32_t id = 0;
		struct dirent *e;
		struct stat st;
		char name[240];
		ssize_t got = -1;
		DIR *d = opendir(s->dir);
		int fd;

		if (d == NULL) {
			return 0;
		}
		while ((e = readdir(d)) != NULL) {
			uint32_t this = id_of(e->d_name);

			id = this > after && (id == 0 || this < id) ? this : id;
		}
		closedir(d);
		if (id == 0) {
			return 0;
		}
		path_of(s, id, "pdu", name);
		if ((fd = open(name, O_RDONLY | O_CLOEXEC | O_NOFOLLOW)) >= 0) {
			if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size <= (off_t)room) {
				got = read(fd, pdu, room);
			}
			close(fd);
		}
		if (got > 0) {
			*n = (uint32_t)got;
			*arrived = (int64_t)st.st_mtime;
			return id;
		}
		after = id;                             /* (not one of ours, or not to be read: left where it is) */
	}
}

bool
phone_store_drop(struct phone_store *s, uint32_t id)
{
	char name[240];

	path_of(s, id, "pdu", name);
	return unlink(name) == 0 && force_dir(s);
}
