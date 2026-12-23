// SPDX-License-Identifier: MIT-0
/*
 * hakios.cell_dev.c: /dev/scion-modem (hakios.cell_dev.h). The program's reads and writes on one side, the modem driver's thread
 * on the other, and between them the two rings of hakios.cell_talk.h under one lock. Host test: tools/modem/s5400-test.sh.
 * Compiled; NOT RUN ON A PHONE.
 */
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <miscfs/devfs/devfs.h>
#include <sys/conf.h>
#include <sys/errno.h>
#include <sys/filio.h>
#include <sys/param.h>
#include <sys/proc.h>
#include <sys/select.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <sys/vnode.h>          /* IO_NDELAY */
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.cell_dev.h"
#include "hakios.cell_talk.h"

#define NODE            "scion-modem"

static LCK_GRP_DECLARE(cell_dev_group, NODE);
static LCK_MTX_DECLARE(cell_dev_lock, &cell_dev_group);

static struct cell_talk talk;
static struct selinfo readers;
static bool made;
static bool (*lets)(const uint8_t *m, uint32_t n);

/* something new to read (the lock is held) */
static void
tell(void)
{
	wakeup(&talk);
	selwakeup(&readers);
}

static int
cell_dev_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	bool opened;

	lck_mtx_lock(&cell_dev_lock);
	opened = cell_talk_open(&talk);
	lck_mtx_unlock(&cell_dev_lock);
	return opened ? 0 : EBUSY;
}

static int
cell_dev_close(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	uint32_t lost;

	lck_mtx_lock(&cell_dev_lock);
	cell_talk_close(&talk);
	selthreadclear(&readers);
	lost = talk.lost;
	talk.lost = 0;
	lck_mtx_unlock(&cell_dev_lock);
	if (lost != 0) {
		say("cell_dev: closed; %u messages were not read in time, or were too long\n", lost);
	}
	return 0;
}

static int
cell_dev_read(__unused dev_t dev, struct uio *uio, int ioflag)
{
	uint8_t *m = kalloc_data(CELL_TALK_MOST, Z_WAITOK | Z_ZERO);
	uint32_t n = 0;
	int error = 0;

	if (m == NULL) {
		return ENOMEM;
	}
	lck_mtx_lock(&cell_dev_lock);
	while (error == 0 && cell_ring_next(&talk.from) == 0) {
		error = (ioflag & IO_NDELAY) != 0 ? EWOULDBLOCK : msleep(&talk, &cell_dev_lock, PZERO | PCATCH, NODE, NULL);
	}
	if (error == 0 && uio_resid(uio) < (user_ssize_t)cell_ring_next(&talk.from)) {
		error = EMSGSIZE;
	}
	if (error == 0) {
		n = cell_ring_take(&talk.from, m, CELL_TALK_MOST);
	}
	lck_mtx_unlock(&cell_dev_lock);
	if (error == 0) {
		error = uiomove((caddr_t)m, (int)n, uio);
	}
	bzero(m, CELL_TALK_MOST);
	kfree_data(m, CELL_TALK_MOST);
	return error;
}

static int
cell_dev_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	user_ssize_t n = uio_resid(uio);
	uint8_t *m;
	int error;

	if (n < 1 || n > (user_ssize_t)CELL_TALK_MOST) {
		return EINVAL;
	}
	if ((m = kalloc_data(CELL_TALK_MOST, Z_WAITOK | Z_ZERO)) == NULL) {
		return ENOMEM;
	}
	error = uiomove((caddr_t)m, (int)n, uio);
	if (error == 0 && !lets(m, (uint32_t)n)) {
		error = EPERM;
	}
	if (error == 0) {
		lck_mtx_lock(&cell_dev_lock);
		error = !talk.here ? ENOTCONN : cell_ring_put(&talk.to, m, (uint32_t)n) ? 0 : EAGAIN;
		lck_mtx_unlock(&cell_dev_lock);
	}
	bzero(m, CELL_TALK_MOST);
	kfree_data(m, CELL_TALK_MOST);
	return error;
}

/* open()'s and fcntl()'s "do not wait" comes here too: each read is told of it by itself */
static int
cell_dev_ioctl(__unused dev_t dev, u_long command, __unused caddr_t data, __unused int flags, __unused struct proc *p)
{
	return command == FIONBIO || command == FIOASYNC ? 0 : ENOTTY;
}

static int
cell_dev_select(__unused dev_t dev, int which, void *wql, struct proc *p)
{
	int ready = 1;

	if (which == FREAD) {
		lck_mtx_lock(&cell_dev_lock);
		ready = cell_ring_next(&talk.from) != 0;
		if (!ready) {
			selrecord(p, &readers, wql);
		}
		lck_mtx_unlock(&cell_dev_lock);
	}
	return ready;
}

static const struct cdevsw cell_dev_cdevsw = {
	.d_open = cell_dev_open, .d_close = cell_dev_close, .d_read = cell_dev_read, .d_write = cell_dev_write,
	.d_ioctl = cell_dev_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = cell_dev_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

bool
hakios_cell_dev_make(const char *who, bool (*may)(const uint8_t *m, uint32_t n))
{
	int major;

	if (made) {
		return true;
	}
	talk.from = (struct cell_ring){ .bytes = kalloc_data(CELL_TALK_FROM, Z_WAITOK | Z_ZERO), .size = CELL_TALK_FROM };
	talk.to = (struct cell_ring){ .bytes = kalloc_data(CELL_TALK_TO, Z_WAITOK | Z_ZERO), .size = CELL_TALK_TO };
	lets = may;
	if (talk.from.bytes == NULL || talk.to.bytes == NULL || (major = cdevsw_add(-1, &cell_dev_cdevsw)) < 0) {
		say("%s: no memory or no number for /dev/" NODE "\n", who);
		return false;
	}
	/* (without this poll() refuses a device that is not a terminal: specfs, filt_specattach) */
	(void)cdevsw_setkqueueok(major, &cell_dev_cdevsw, 0);
	made = devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0600, NODE) != NULL;
	say("%s: /dev/" NODE " %s\n", who, made ? "is there, for one program of root's" : "cannot be created");
	return made;
}

void
hakios_cell_dev_here(bool here)
{
	if (made) {
		lck_mtx_lock(&cell_dev_lock);
		if (cell_talk_here(&talk, here)) {
			tell();
		}
		lck_mtx_unlock(&cell_dev_lock);
	}
}

void
hakios_cell_dev_heard(const uint8_t *m, uint32_t n)
{
	if (made) {
		lck_mtx_lock(&cell_dev_lock);
		if (cell_talk_heard(&talk, m, n)) {
			tell();
		}
		lck_mtx_unlock(&cell_dev_lock);
	}
}

uint32_t
hakios_cell_dev_next(uint8_t *out, uint32_t most)
{
	uint32_t n = 0;

	if (made) {
		lck_mtx_lock(&cell_dev_lock);
		n = cell_ring_take(&talk.to, out, most);
		lck_mtx_unlock(&cell_dev_lock);
	}
	return n;
}
