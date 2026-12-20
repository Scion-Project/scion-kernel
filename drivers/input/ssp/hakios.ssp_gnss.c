#define HAKIOS_SOC_FIXED
/*
 * hakios.ssp_gnss.c: /dev/hakios-gnss, the hub's link for user space for the GNSS bring-up, and shub_gnss_probe's
 * one request for the GNSS engine's state.
 * Part of the sensor hub's driver; hakios.ssp.c's head comment says what it does and why.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/conf.h>
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/hakios.exynos_acpm.h>
#include <sys/hakios.exynos_spi.h>
#include <sys/hakios.input.h>
#include <sys/hakios.sensors.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <sys/vnode.h>          /* IO_NDELAY */
#include <sys/fcntl.h>
#include <miscfs/devfs/devfs.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.dev_strict.h"
#include "hakios.exynos_gpio.h"
#include "hakios.ssp_internal.h"

/*
 * /dev/hakios-gnss: the hub's link for user space, for the GNSS bring-up (docs/gnss.md; the reader and prober is
 * userland/src/gnsstool.c). Root only. Made at shub=6; requests are carried out by the hub thread between its reads.
 *
 * write(): one request per call, little-endian:
 *   'R' [u16 id][data]       an RPC to the hub in a reliable packet (data up to 1000 bytes); answered by an 'A' record
 *   'P' [u16 id][data]       the same in a plain packet
 *   'S' [u8 cmd][u16 options][u32 arg][u16 len][data]   one SSP transaction (ssp_cmd): options 0 READs len bytes
 *                            (up to 2000) and answers with an 'S' record of them; 1 WRITEs data (up to 64 bytes)
 *   A write while a request is outstanding fails with EBUSY.
 * read(): a stream of records [u8 kind][u8 flags][u16 id][u16 len][len bytes]: 'R' every RPC from the hub except SSP's
 * (0x21) as it arrives, 'A' and 'S' the outcome of requests. Records that do not fit the 64 KB ring are dropped.
 */
#define GNSS_DEV_NAME           "hakios-gnss"
#define GNSS_RING               (64 * 1024)
#define GNSS_REQ_MAX            (1 + 2 + 1000)
static uint8_t gnss_ring[GNSS_RING];
static uint32_t gnss_head, gnss_tail, gnss_lost;
static int gnss_readers;
static bool gnss_waiting;
static uint8_t gnss_req[GNSS_REQ_MAX];
static uint16_t gnss_req_len;
volatile bool gnss_req_pending;         /* written, for the hub thread */
static volatile bool gnss_req_busy;     /* from a write's start to the hub thread's end of it */
volatile bool gnss_live;                /* the hub thread is in run(), where requests are taken */

void
gnss_post(uint8_t kind, uint8_t flags, uint16_t id, const uint8_t *d, uint16_t len)
{
	uint8_t h[6] = { kind, flags, (uint8_t)id, (uint8_t)(id >> 8), (uint8_t)len, (uint8_t)(len >> 8) };

	lck_mtx_lock(&shub_lock);
	if (gnss_readers > 0) {
		if (GNSS_RING - (gnss_head - gnss_tail) < sizeof(h) + len) {
			gnss_lost++;
		} else {
			for (unsigned i = 0; i < sizeof(h); i++) {
				gnss_ring[gnss_head++ % GNSS_RING] = h[i];
			}
			for (uint16_t i = 0; i < len; i++) {
				gnss_ring[gnss_head++ % GNSS_RING] = d[i];
			}
			if (gnss_waiting) {
				gnss_waiting = false;
				wakeup(&gnss_head);
			}
		}
	}
	lck_mtx_unlock(&shub_lock);
}

bool
gnss_pending(void)
{
	return gnss_req_pending;
}

/* On the hub thread: carry out the request user space wrote */
void
gnss_do(void)
{
	static uint8_t pay[SHUB_TL_MAX];
	const uint8_t *r = gnss_req;
	uint16_t n = gnss_req_len;

	shub_logmask_gnss_used(&logmask);       /* the engine's log can hold positions from now on */
	if (n >= 3 && (r[0] == 'R' || r[0] == 'P')) {
		uint16_t id = (uint16_t)(r[1] | r[2] << 8);
		size_t k = shub_rpc_put(pay, id, r + 3, (uint16_t)(n - 3));
		bool ok = r[0] == 'R' ? send_reliable(pay, (uint16_t)k) : send_packet(0, pay, (uint16_t)k, false);

		gnss_post(GNSS_REC_SENT, ok, id, NULL, 0);
	} else if (n >= 10 && r[0] == 'S') {
		uint8_t cmd = r[1];
		uint16_t opts = (uint16_t)(r[2] | r[3] << 8), len = (uint16_t)(r[8] | r[9] << 8);
		uint32_t arg = shub_le32(r + 4);
		static uint8_t buf[2048];
		bool ok;

		if (SSP_TYPE(opts) == SSP_AP2HUB_READ) {
			len = len > 2000 ? 2000 : len;
			memset(buf, 0, len);
			ok = ssp_cmd(cmd, opts, arg, buf, len);
			gnss_post(GNSS_REC_SSP, ok, cmd, buf, ok ? len : 0);
		} else {
			len = len > 64 ? 64 : len;
			len = len > n - 10 ? (uint16_t)(n - 10) : len;
			memcpy(buf, r + 10, len);
			ok = ssp_cmd(cmd, opts, arg, buf, len);
			gnss_post(GNSS_REC_SSP, ok, cmd, NULL, 0);
		}
	} else {
		gnss_post(GNSS_REC_SENT, 0, 0xffff, NULL, 0);
	}
	gnss_req_pending = false;
	gnss_req_busy = false;
}

static int
gnss_open(__unused dev_t dev, __unused int flags, __unused int devtype, __unused proc_t p)
{
	lck_mtx_lock(&shub_lock);
	gnss_readers++;
	lck_mtx_unlock(&shub_lock);
	return 0;
}

static int
gnss_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused proc_t p)
{
	lck_mtx_lock(&shub_lock);
	/* (called once, when the last of the opens goes, however many there were: spec_close()) */
	gnss_readers = 0;
	gnss_tail = gnss_head;
	lck_mtx_unlock(&shub_lock);
	return 0;
}

static int
gnss_read(__unused dev_t dev, struct uio *uio, int ioflag)
{
	uint8_t chunk[512];
	int error = 0;

	lck_mtx_lock(&shub_lock);
	while (gnss_head == gnss_tail) {
		if (ioflag & IO_NDELAY) {
			lck_mtx_unlock(&shub_lock);
			return EWOULDBLOCK;
		}
		gnss_waiting = true;
		error = msleep(&gnss_head, &shub_lock, PZERO | PCATCH, GNSS_DEV_NAME, NULL);
		if (error != 0) {
			lck_mtx_unlock(&shub_lock);
			return error;
		}
	}
	while (gnss_head != gnss_tail && uio_resid(uio) > 0) {
		uint32_t k = 0;

		while (k < sizeof(chunk) && gnss_head != gnss_tail && (user_ssize_t)k < uio_resid(uio)) {
			chunk[k++] = gnss_ring[gnss_tail++ % GNSS_RING];
		}
		lck_mtx_unlock(&shub_lock);
		error = uiomove((caddr_t)chunk, (int)k, uio);
		lck_mtx_lock(&shub_lock);
		if (error != 0) {
			break;
		}
	}
	lck_mtx_unlock(&shub_lock);
	return error;
}

static int
gnss_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	user_ssize_t n = uio_resid(uio);
	int error;

	if (n < 1 || n > GNSS_REQ_MAX) {
		return EINVAL;
	}
	lck_mtx_lock(&shub_lock);
	if (gnss_req_busy || !gnss_live) {
		lck_mtx_unlock(&shub_lock);
		return EBUSY;
	}
	gnss_req_busy = true;
	lck_mtx_unlock(&shub_lock);
	error = uiomove((caddr_t)gnss_req, (int)n, uio);
	if (error == 0) {
		gnss_req_len = (uint16_t)n;
		gnss_req_pending = true;
	} else {
		gnss_req_busy = false;
	}
	return error;
}

static const struct cdevsw gnss_cdevsw = {
	.d_open = gnss_open,
	.d_close = gnss_close,
	.d_read = gnss_read,
	.d_write = gnss_write,
	.d_ioctl = eno_ioctl,
	.d_stop = eno_stop,
	.d_reset = eno_reset,
	.d_select = eno_select,
	.d_mmap = eno_mmap,
	.d_strategy = eno_strat,
	.d_type = 0,
};

/*
 * shub_gnss_probe=1: is the chip's GNSS engine there, and in which state (hakios.gnss_meif.h has the bytes and the
 * rules). On the hub thread. It changes nothing in the engine and leaves the navigation stream off, as it found it.
 */
struct gnss_probe gprobe;               /* shub_gnss_probe=1 (gnss_probe_run()) */
uint32_t gnss_probe_want;               /* the boot-arg */
int gnss_probe_ask;                     /* the sysctl: set to run it again */
static int gnss_probe_result;           /* gnss_probe_word() of the last run */
SYSCTL_DECL(_kern_hakios);
SYSCTL_INT(_kern_hakios, OID_AUTO, gnss_probe, CTLFLAG_RW | CTLFLAG_KERN | CTLFLAG_LOCKED, &gnss_probe_ask, 0,
    "set to 1 in a run with shub_gnss_probe=1: ask the GNSS engine for its state again (hakios.ssp.c)");
SYSCTL_INT(_kern_hakios, OID_AUTO, gnss_probe_result, CTLFLAG_RD | CTLFLAG_KERN | CTLFLAG_LOCKED, &gnss_probe_result, 0,
    "the last GNSS probe: result (hakios.gnss_meif.h GNSS_PROBE_*), the state left << 8, the state entered << 16");

static bool
gnss_probe_done(void)
{
	return gprobe.result != GNSS_PROBE_WAITING;
}

void
gnss_probe_run(void)
{
	uint8_t pay[32], q[24], on = 1, off = 0;
	size_t n;
	bool busy;

	lck_mtx_lock(&shub_lock);
	busy = gnss_readers > 0 || gnss_req_busy;
	lck_mtx_unlock(&shub_lock);
	gprobe = (struct gnss_probe){ .result = GNSS_PROBE_BUSY, .old_state = GNSS_STATE_NONE, .new_state = GNSS_STATE_NONE };
	if (!busy) {
		n = shub_rpc_put(pay, GNSS_RPC_NAV_START, &on, 1);
		if (!send_reliable(pay, (uint16_t)n)) {
			gprobe.result = GNSS_PROBE_START_LOST;
		} else {
			size_t qn = gnss_probe_query(q, sizeof(q));

			gnss_probe_begin(&gprobe);
			n = shub_rpc_put(pay, GNSS_RPC_NAV_TX, q, (uint16_t)qn);
			if (qn == 0 || !send_reliable(pay, (uint16_t)n)) {      /* never an RPC 0x1E without its bytes */
				gprobe.result = GNSS_PROBE_QUERY_LOST;
			} else {
				pump(2000, gnss_probe_done);
				gnss_probe_end(&gprobe);
			}
			n = shub_rpc_put(pay, GNSS_RPC_NAV_START, &off, 1);
			if (!send_reliable(pay, (uint16_t)n)) {
				say("shub: GNSS probe: the navigation stream's off (RPC 0x1C 0) was not acknowledged\n");
			}
		}
	}
	gnss_probe_result = (int)gnss_probe_word(&gprobe);
	say("shub: GNSS probe: %s (result %u), state %u -> %u, %u bytes, %u good and %u bad messages, %u refused, %u asserts\n",
	    gnss_probe_text(gprobe.result), gprobe.result, gprobe.old_state, gprobe.new_state, gprobe.bytes, gprobe.good,
	    gprobe.bad, gprobe.refused, gprobe.asserts);
}

void
make_gnss_device(void)
{
	int major = cdevsw_add(-1, &gnss_cdevsw);

	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0600, GNSS_DEV_NAME) == NULL) {
		say("shub: /dev/%s could not be made\n", GNSS_DEV_NAME);
		return;
	}
	say("shub: /dev/%s made\n", GNSS_DEV_NAME);
}
