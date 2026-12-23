// SPDX-License-Identifier: MIT-0
/*
 * /dev/scion-modem on a computer: the few functions of the kernel hakios.cell_dev.c is made of, and a made-up program behind it that
 * does what scion-phoned does, in small: it waits to be woken, reads whole messages, asks one thing after the other, and tries
 * what it may not. The numbers, names and addresses are the ones kept for examples. Part of tools/modem/s5400-test.sh.
 */
#include "phone.h"

struct program_seen program;

static const struct cdevsw *device;
static bool node, polls, locked, recorded, woken, is_open;
static uint32_t token = 0x40000000, at;
static uint32_t last_token;

/* ---- the kernel ---- */

int
cdevsw_add(int index, const struct cdevsw *csw)
{
	if (index != -1 || device != NULL) {
		wrong("the device made twice");
	}
	device = csw;
	return 7;
}

int
cdevsw_setkqueueok(int major, const struct cdevsw *csw, __unused int flags)
{
	polls = major == 7 && csw == device;
	return 0;
}

void *
devfs_make_node(int dev, __unused int kind, int uid, int gid, int mode, const char *name)
{
	if (dev != 7 << 24 || uid != 0 || gid != 0 || mode != 0600 || strcmp(name, "scion-modem") != 0) {
		wrong("the node for others than root, or with another name");
	}
	node = true;
	return &node;
}

void
lck_mtx_lock(__unused lck_mtx_t *m)
{
	if (locked) {
		wrong("a lock taken twice");
	}
	locked = true;
}

void
lck_mtx_unlock(__unused lck_mtx_t *m)
{
	if (!locked) {
		wrong("a lock given back that was not taken");
	}
	locked = false;
}

int
msleep(__unused void *on, __unused lck_mtx_t *m, __unused int how, __unused const char *what, __unused void *until)
{
	return EINTR;                           /* (nobody else runs while this would wait: as if a signal came) */
}

void
wakeup(__unused void *on)
{
}

void
selrecord(__unused struct proc *p, __unused struct selinfo *s, __unused void *wql)
{
	if (!locked) {
		wrong("somebody waits, noted without the lock");
	}
	recorded = true;
}

void
selwakeup(__unused struct selinfo *s)
{
	woken = woken || recorded;
	recorded = false;
}

void
selthreadclear(__unused struct selinfo *s)
{
	recorded = false;
}

int
uiomove(caddr_t bytes, int n, struct uio *uio)
{
	if (locked) {
		wrong("user memory touched under the lock: the modem's thread would wait for it");
	}
	if (n < 0 || n > uio->left) {
		wrong("more than there is room for");
		return EFAULT;
	}
	memcpy(uio->out ? uio->at : (uint8_t *)bytes, uio->out ? (uint8_t *)bytes : uio->at, (size_t)n);
	uio->at += n;
	uio->left -= n;
	return 0;
}

/* ---- the program ---- */

int
program_writes(const uint8_t *m, uint32_t n)
{
	struct uio uio = { .at = (uint8_t *)(uintptr_t)m, .left = n };

	return device->d_write(7 << 24, &uio, IO_NDELAY);
}

static uint32_t
build(uint8_t *m, uint32_t what, uint32_t n, uint32_t first)
{
	memset(m, 0, n);
	m[2] = (uint8_t)what;
	m[3] = (uint8_t)(what >> 8);
	m[4] = (uint8_t)n;
	m[5] = (uint8_t)(n >> 8);
	put32(m + 6, ++token);
	put32(m + 12, first);
	return n;
}

/* one question after the other, each after the answer to the last */
static void
asks(void)
{
	static const struct {
		uint16_t what, length;
		uint32_t first;
	} order[] = { { 0x0800, 18, 2 }, { 0x0200, 16, 0 }, { 0x0700, 16, 0 }, { 0x0701, 16, 0 }, { 0x0702, 16, 0 }, { 0x0900, 16, 0 }, { 0x0600, 0xf6, 0x02000e01 },
		{ 0x0d00, 691, 0 } };
	uint8_t m[1024];
	uint32_t n;
	int error;

	if (at >= sizeof(order) / sizeof(order[0]) || !program.here) {
		return;
	}
	n = build(m, order[at].what, order[at].length, order[at].first);
	if (order[at].what == 0x0600) {
		memcpy(m + 16, "program.example", 15);
	} else if (order[at].what == 0x0d00) {
		memcpy(m + 40, "5550100", 7);
		m[690] = 0x5a;
	}
	last_token = token;
	error = program_writes(m, n);
	if (order[at].what == 0x0800) {
		program.radio_error = error;
	}
	if (error != 0 && order[at].what != 0x0800) {
		wrong("a question that may be asked refused");
	}
	at++;
	if (error != 0) {
		asks();
	}
}

/* what nobody may, at every start: refused, or the made-up modem says so */
static void
tries(void)
{
	static const uint16_t bad[] = { 0x0202, 0x0203, 0x0612, 0x0805, 0x0901, 0x0a01, 0x0b00, 0x0c01, 0x0e00, 0x8001, 0xffff };
	uint8_t m[5000];
	bool all = true;

	for (uint32_t i = 0; i < sizeof(bad) / 2; i++) {
		all &= program_writes(m, build(m, bad[i], 16, 0)) == EPERM;
	}
	(void)build(m, 0x0200, 16, 0);
	put32(m + 6, 1);
	all &= program_writes(m, 16) == EPERM && program_writes(m, 0) == EINVAL && program_writes(m, 4097) == EINVAL;
	program.refused = all;
}

static void
hears(const uint8_t *m, uint32_t n)
{
	uint32_t what = m[2] | (uint32_t)m[3] << 8;

	if (n == 8 && m[0] == 0xff) {
		program.marks[m[1] != 0]++;
		program.here = m[1] != 0;
		at = 0;
		if (program.here) {
			tries();
			asks();
		} else {
			uint8_t q[16];

			program.no_modem_said = program_writes(q, build(q, 0x0200, 16, 0)) == ENOTCONN;
		}
		return;
	}
	if (n < 8 || (m[4] | (uint32_t)m[5] << 8) != n || (m[0] != 1 && m[0] != 2) || !program.here) {
		wrong("the program gets something that is not a message, or from no modem");
		return;
	}
	if (m[0] == 1 && le32(m + 6) < 0x40000000) {
		wrong("the program gets the driver's own answers");
	}
	if (m[0] == 2 && what >= 0x0803 && what <= 0x0805) {
		wrong("the program is told twice that the modem starts");
	}
	program.heard++;
	program.rings += m[0] == 2 && what == 0x0d04 && n == 700 && memcmp(m + 20, "5550100", 7) == 0 && m[699] == 0xa5;
	if (m[0] == 1 && le32(m + 6) == last_token) {
		asks();
	}
}

/* a millisecond of its life */
void
program_runs(void)
{
	static uint8_t m[4096];
	static uint64_t opened;
	struct uio uio;
	int error;

	if (device == NULL || set.program_at == 0 || now_ms < 5000 + set.program_at || (set.program_ends != 0 && now_ms > 5000 + set.program_ends && !is_open)) {
		return;
	}
	if (!is_open) {
		if (!node || !polls || device->d_open(7 << 24, FREAD | FWRITE, 0, NULL) != 0 || device->d_open(7 << 24, FREAD | FWRITE, 0, NULL) != EBUSY ||
		    device->d_ioctl(7 << 24, FIONBIO, NULL, 0, NULL) != 0 || device->d_ioctl(7 << 24, 1, NULL, 0, NULL) == 0) {
			wrong("it cannot be opened, by one program, to be waited for");
		}
		is_open = woken = true;
		opened = now_ms;
		uio = (struct uio){ .at = m, .left = 7, .out = true };
		if (device->d_read(7 << 24, &uio, IO_NDELAY) != EMSGSIZE || uio.left != 7) {
			wrong("a message cut to what there is room for");
		}
	}
	if (set.program_ends != 0 && now_ms > 5000 + set.program_ends) {
		(void)device->d_close(7 << 24, 0, 0, NULL);
		is_open = false;
		return;
	}
	if (now_ms < opened + set.program_sleeps) {
		return;
	}
	if (woken) {
		woken = false;
		do {
			uio = (struct uio){ .at = m, .left = sizeof(m), .out = true };
			error = device->d_read(7 << 24, &uio, IO_NDELAY);
			if (error == 0) {
				hears(m, (uint32_t)(sizeof(m) - uio.left));
			}
		} while (error == 0);
		if (error != EWOULDBLOCK || device->d_read(7 << 24, &uio, 0) != EINTR) {
			wrong("nothing to read, said in another way");
		}
		if (device->d_select(7 << 24, FREAD, NULL, NULL) != 0 || device->d_select(7 << 24, FWRITE, NULL, NULL) == 0) {
			wrong("something to read where there is nothing");
		}
	}
	program.waits += recorded;
}

bool
program_has_node(void)
{
	return node;
}
