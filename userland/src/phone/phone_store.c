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

#define UNFINISHED      "unfinished"
#define LAST            "last"
#define LOST            (1u << 24)              /* (as many texts as a phone will not see) */

static void
path_of(const struct phone_store *s, uint32_t id, char out[240])
{
	snprintf(out, 240, "%s/%010u.pdu", s->dir, id);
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

/* a file of the folder, whole or not at all: beside, out, then its name. The folder itself is still to be forced out */
static bool
put_file(const struct phone_store *s, const char *name, const void *bytes, uint32_t n)
{
	char new[240], whole[240];
	bool ok;
	int fd;

	snprintf(new, sizeof(new), "%s/" UNFINISHED, s->dir);
	snprintf(whole, sizeof(whole), "%s/%s", s->dir, name);
	(void)unlink(new);
	if ((fd = open(new, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC | O_NOFOLLOW, 0600)) < 0) {
		return false;
	}
	ok = write(fd, bytes, n) == (ssize_t)n && force_out(fd);
	ok = close(fd) == 0 && ok;
	if (!ok || rename(new, whole) != 0) {
		(void)unlink(new);
		return false;
	}
	return true;
}

/* the highest number ever given. None written yet: 0. Not to be read: far over any that can have been given */
static uint32_t
last_given(int dir)
{
	char digits[12] = "";
	int fd = openat(dir, LAST, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	ssize_t n;

	if (fd < 0) {
		return errno == ENOENT ? 0 : LOST;
	}
	n = read(fd, digits, sizeof(digits) - 1);
	close(fd);
	return n == 10 && strspn(digits, "0123456789") == 10 ? (uint32_t)strtoull(digits, NULL, 10) : LOST;
}

bool
phone_store_open(struct phone_store *s, const char *dir)
{
	uint32_t given;
	struct dirent *e;
	struct stat st;
	DIR *d;

	memset(s, 0, sizeof(*s));
	if (snprintf(s->dir, sizeof(s->dir), "%s", dir) >= (int)sizeof(s->dir) || (mkdir(dir, 0700) != 0 && errno != EEXIST) ||
	    lstat(dir, &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != geteuid() || chmod(dir, 0700) != 0 || (d = opendir(dir)) == NULL) {
		return false;
	}
	(void)unlinkat(dirfd(d), UNFINISHED, 0);        /* (never finished, and never acknowledged) */
	while ((e = readdir(d)) != NULL) {
		uint32_t id = id_of(e->d_name);

		s->last = id > s->last ? id : s->last;
	}
	given = last_given(dirfd(d));
	s->last = given == LOST ? s->last + LOST : given > s->last ? given : s->last;
	closedir(d);
	s->ready = true;
	return true;
}

uint32_t
phone_store_put(struct phone_store *s, const uint8_t *pdu, uint32_t n)
{
	char name[20], digits[12];
	uint32_t id = s->last + 1;

	if (!s->ready || id == 0 || id == UINT32_MAX || n == 0) {
		return 0;
	}
	snprintf(digits, sizeof(digits), "%010u", id);
	snprintf(name, sizeof(name), "%010u.pdu", id);
	if (!put_file(s, LAST, digits, 10)) {
		return 0;
	}
	s->last = id;
	if (!put_file(s, name, pdu, n)) {
		return 0;
	}
	if (!force_dir(s)) {
		(void)phone_store_drop(s, id);
		return 0;
	}
	return id;
}

uint32_t
phone_store_next(const struct phone_store *s, uint32_t after, uint8_t *pdu, uint32_t *n, int64_t *arrived)
{
	uint32_t room = *n;

	while (s->ready) {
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
		path_of(s, id, name);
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
	return 0;
}

bool
phone_store_drop(struct phone_store *s, uint32_t id)
{
	char name[240];

	if (!s->ready) {
		return false;
	}
	path_of(s, id, name);
	return unlink(name) == 0 && force_dir(s);
}
