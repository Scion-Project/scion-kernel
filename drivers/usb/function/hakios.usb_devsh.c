/* SPDX-License-Identifier: MIT-0 */
/*
 * devsh=1 (boot-arg, off by default; for a test image only): a line of shell for a root helper in user space, typed on
 * this console. "sh WORDS" queues WORDS (a line that ends in a backslash is continued by the next "sh" line, up to
 * DEVSH_MAX bytes, since a console line is at most 127); the helper (tools/ios27/devsh/, a launchd job that only a test
 * root carries) takes each with sysctl kern.hakios.devsh.cmd (root only; the read takes the line off the queue) and puts
 * what it prints back here, one line at a time, with sysctl kern.hakios.devsh.out (root only), as "sh| ...". Nothing
 * listens on the network; the only way in is the USB cable. Without devsh=1 both names answer ENOENT and "sh" says so.
 */
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/kauth.h>
#include <sys/param.h>
#include <sys/sysctl.h>
#include <sys/systm.h>

#include "hakios.usb_function.h"

SYSCTL_DECL(_kern_hakios);

#define DEVSH_MAX       1024
#define DEVSH_SLOTS     8
static int devsh_on = -1;
static char devsh_part[DEVSH_MAX];
static size_t devsh_part_len;
static char devsh_q[DEVSH_SLOTS][DEVSH_MAX];
static uint32_t devsh_head, devsh_tail;
static uint64_t devsh_n;
static LCK_GRP_DECLARE(devsh_grp, "hakios_devsh");
static LCK_SPIN_DECLARE(devsh_lock, &devsh_grp);

static bool
devsh_enabled(void)
{
	if (devsh_on < 0) {
		int v = 0;

		(void)PE_parse_boot_argn("devsh", &v, sizeof(v));
		devsh_on = v != 0;
	}
	return devsh_on == 1;
}

/* sh WORDS[\] */
void
usb_devsh_line(const char *arg)
{
	size_t n = strlen(arg);
	bool more = n > 0 && arg[n - 1] == '\\';
	bool queued = false, full = false;

	if (!devsh_enabled()) {
		usb_con("usb: sh: off (boot-arg devsh=1, a test image only)\n");
		return;
	}
	if (more) {
		n--;
	}
	lck_spin_lock(&devsh_lock);
	if (devsh_part_len + n >= DEVSH_MAX) {
		devsh_part_len = 0;
		lck_spin_unlock(&devsh_lock);
		usb_con("usb: sh: longer than %d bytes, dropped\n", DEVSH_MAX - 1);
		return;
	}
	memcpy(devsh_part + devsh_part_len, arg, n);
	devsh_part_len += n;
	devsh_part[devsh_part_len] = 0;
	if (!more) {
		if (devsh_head - devsh_tail >= DEVSH_SLOTS) {
			full = true;
		} else {
			strlcpy(devsh_q[devsh_head % DEVSH_SLOTS], devsh_part, DEVSH_MAX);
			devsh_head++;
			devsh_n++;
			queued = true;
		}
		devsh_part_len = 0;
	}
	lck_spin_unlock(&devsh_lock);
	if (full) {
		usb_con("usb: sh: %d lines wait already (is the helper running?), dropped\n", DEVSH_SLOTS);
	} else if (queued) {
		usb_con("usb: sh: #%llu queued\n", devsh_n);
	}
}

static int
devsh_cmd_sysctl(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	char *line;
	int error;

	if (!devsh_enabled()) {
		return ENOENT;
	}
	if (req->newptr != USER_ADDR_NULL || !kauth_cred_issuser(kauth_cred_get())) {
		return EPERM;
	}
	if (req->oldptr == USER_ADDR_NULL) {
		return SYSCTL_OUT(req, NULL, DEVSH_MAX);
	}
	line = kalloc_data(DEVSH_MAX, Z_WAITOK | Z_ZERO);
	if (line == NULL) {
		return ENOMEM;
	}
	lck_spin_lock(&devsh_lock);
	if (devsh_head != devsh_tail) {
		strlcpy(line, devsh_q[devsh_tail % DEVSH_SLOTS], DEVSH_MAX);
		devsh_tail++;
	}
	lck_spin_unlock(&devsh_lock);
	error = SYSCTL_OUT(req, line, strlen(line) + 1);
	kfree_data(line, DEVSH_MAX);
	return error;
}

static int
devsh_out_sysctl(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	char buf[256];
	size_t len;
	int error;

	if (!devsh_enabled()) {
		return ENOENT;
	}
	if (req->newptr == USER_ADDR_NULL) {
		return SYSCTL_OUT(req, "", 1);
	}
	if (!kauth_cred_issuser(kauth_cred_get())) {
		return EPERM;
	}
	len = MIN(req->newlen, sizeof(buf) - 1);
	if ((error = SYSCTL_IN(req, buf, len)) != 0) {
		return error;
	}
	buf[len] = 0;
	while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == 0)) {
		buf[--len] = 0;
	}
	usb_con("sh| %s\n", buf);
	return 0;
}

/*
 * "put N" (devsh=1): the next N bytes from the host are taken raw (not as lines) into put_buf, at most PUT_MAX; then the
 * console says "put: N bytes in, fnv1a X" and kern.hakios.devsh.file (root) gives them to the helper, once (its "save
 * PATH" writes them out). A file's way onto the phone over the cable, without a new image.
 */
#define PUT_MAX         (4u << 20)
static uint8_t put_buf[PUT_MAX];
static uint32_t put_len, put_want, put_fnv;
static volatile bool put_ready;
volatile uint32_t usb_devsh_put_left;

void
usb_devsh_put(const char *arg)
{
	uint32_t n = 0;

	if (!devsh_enabled()) {
		usb_con("usb: put: off (boot-arg devsh=1, a test image only)\n");
		return;
	}
	while (*arg == ' ') {
		arg++;
	}
	while (*arg >= '0' && *arg <= '9' && n <= PUT_MAX) {
		n = n * 10 + (uint32_t)(*arg++ - '0');
	}
	if (n == 0 || n > PUT_MAX) {
		usb_con("usb: put N: N from 1 to %u bytes\n", PUT_MAX);
		return;
	}
	put_ready = false;
	put_len = 0;
	put_want = n;
	put_fnv = 2166136261u;
	usb_devsh_put_left = n;
	usb_con("usb: put: waiting for %u bytes\n", n);
}

void
usb_devsh_put_byte(uint8_t c)
{
	if (put_len < put_want) {
		put_buf[put_len++] = c;
		put_fnv = (put_fnv ^ c) * 16777619u;
	}
	if (--usb_devsh_put_left == 0) {
		put_ready = true;
		usb_con("usb: put: %u bytes in, fnv1a %08x\n", put_len, put_fnv);
	}
}

static int
devsh_file_sysctl(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	if (!devsh_enabled()) {
		return ENOENT;
	}
	if (req->newptr != USER_ADDR_NULL || !kauth_cred_issuser(kauth_cred_get())) {
		return EPERM;
	}
	if (!put_ready) {
		return ENODATA;
	}
	if (req->oldptr == USER_ADDR_NULL) {
		return SYSCTL_OUT(req, NULL, put_len);
	}
	return SYSCTL_OUT(req, put_buf, put_len);
}

SYSCTL_NODE(_kern_hakios, OID_AUTO, devsh, CTLFLAG_RW | CTLFLAG_LOCKED, 0, "devsh=1: the console's \"sh\" lines for a root helper");
SYSCTL_PROC(_kern_hakios_devsh, OID_AUTO, cmd, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, devsh_cmd_sysctl, "A",
    "the next queued line (root; reading takes it)");
SYSCTL_PROC(_kern_hakios_devsh, OID_AUTO, out, CTLTYPE_STRING | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, devsh_out_sysctl, "A",
    "a line of the helper's output, to the console (root)");
SYSCTL_PROC(_kern_hakios_devsh, OID_AUTO, file, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, devsh_file_sysctl, "S",
    "the bytes of the last \"put\" (root)");
