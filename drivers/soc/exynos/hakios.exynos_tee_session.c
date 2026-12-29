#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_tee_session.c: the applications of the phone's own firmware, opened and closed; the start-up drivers; the RPMB requests. Part of hakios.exynos_tee.c,
 * whose head describes all of it; what the parts share is in hakios.exynos_tee_priv.h.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/OSByteOrder.h>
#include <libkern/crypto/sha2.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <stdarg.h>
#include <sys/hakios.input.h>
#include <sys/param.h>
#include <sys/random.h>
#include <sys/fcntl.h>
#include <sys/mount.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/vnode.h>
#include <sys/hakios.exynos9810_mem.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.physmap.h>
#include <sys/hakios.xnu.h>
#include "hakios.exynos_tee_priv.h"
#include "hakios.exynos_srpmb.h"

extern vfs_context_t vfs_context_kernel(void);

/* The TAs this file may load: unmodified, from the phone's own firmware, nothing else. */
static const struct {
	const char *path;
	uint8_t uuid[16];
	uint32_t tci_length;
	uint32_t service;       /* the type its header must say */
	const char *what;
	uint64_t newest;        /* the first 8 bytes of its SHA-256 in G960FXXUHFVG4, the S9's newest firmware; 0: not known */
} tee_allowed[] = {
	{ "/app/mcRegistry/ffffffff000000000000000000000060.tlbin",
	  { 0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x60 }, PTE_LEN, MCLF_SERVICE_SYSTEM, "the bio submodule, opened and closed", 0xb156227b17fd2b82ull },
	{ "/app/mcRegistry/ffffffff00000000000000000000003e.tlbin",
	  { 0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x3e }, 16, MCLF_SERVICE_SYSTEM, "Samsung's keymaster", 0x40dbc984ecd44799ull },
	{ "/app/mcRegistry/ffffffffd0000000000000000000000e.tlbin",
	  { 0xff, 0xff, 0xff, 0xff, 0xd0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x0e }, FP_TCI_LEN, MCLF_SERVICE_DRIVER, "the fingerprint reader's secure driver", 0x75284c9752cc33ebull },
	{ "/app/mcRegistry/ffffffff00000000000000000000002e.tlbin",
	  { 0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x2e }, FP_TCI_LEN, MCLF_SERVICE_SYSTEM, "the fingerprint application", 0xe324be44c91f7f90ull },
	{ "/app/mcRegistry/FFFFFFFF000000000000000000000001.drbin",
	  { 0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x1 }, PTE_LEN, MCLF_SERVICE_DRIVER, "Android's first driver", 0x7f64cbdd78e2da8cull },
	{ "/app/mcRegistry/ffffffffd0000000000000000000000a.tlbin",
	  { 0xff, 0xff, 0xff, 0xff, 0xd0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xa }, PTE_LEN, MCLF_SERVICE_DRIVER, "Android's second driver, the crypto one", 0xa78e0c874a99d79eull },
	{ "/app/mcRegistry/ffffffffd00000000000000000000016.tlbin",
	  { 0xff, 0xff, 0xff, 0xff, 0xd0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x16 }, PTE_LEN, MCLF_SERVICE_DRIVER, "Android's third driver, the key manager's", 0xbaa9a8cd23afa8dbull },
	{ "/app/mcRegistry/ffffffffd00000000000000000000045.drbin",
	  { 0xff, 0xff, 0xff, 0xff, 0xd0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x45 }, PTE_LEN, MCLF_SERVICE_DRIVER, "Android's last driver", 0x67f4f9dfb761cc2aull },
	{ "/app/mcRegistry/08130000000000000000000000000000.tlbin",
	  { 0x08, 0x13, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, GK_TCI_LEN, MCLF_SERVICE_SYSTEM, "the gatekeeper, which checks passcodes", 0x5062a6b0d27a8ebdull },
};

static uint64_t table_data[TA_SLOTS][TA_TABLES][PTE_LEN / sizeof(uint64_t)] __attribute__((aligned(4096)));

static uint64_t table_list[TA_SLOTS][PTE_LEN / sizeof(uint64_t)] __attribute__((aligned(4096)));

static uint64_t table_top[TA_SLOTS][PTE_LEN / sizeof(uint64_t)] __attribute__((aligned(4096)));

static uint64_t table_tci[TA_SLOTS][PTE_LEN / sizeof(uint64_t)] __attribute__((aligned(4096)));

uint8_t tee_tci[TA_SLOTS][PTE_LEN] __attribute__((aligned(4096)));

/* the start-up drivers stay open, so each keeps a control page and its table of its own: they are never used for another */
#define START_DRIVERS           (TA_START_LAST - TA_START_FIRST + 1)

static uint64_t table_start[START_DRIVERS][PTE_LEN / sizeof(uint64_t)] __attribute__((aligned(4096)));

static uint8_t tci_start[START_DRIVERS][PTE_LEN] __attribute__((aligned(4096)));

static bool tee_newest;                         /* the file read last is the newest firmware's */

/* On the watching thread's core: core 0 may be inside the secure OS, waiting for the very answer. */
void
tee_srpmb_thread(void *arg, __unused wait_result_t wr)
{
	uint32_t generation = (uint32_t)((uintptr_t)arg >> 8);

	tee_bind_to((int)((uintptr_t)arg & 0xff));
	while (__atomic_load_n(&tee_finished, __ATOMIC_ACQUIRE) < generation) {
		if (!__atomic_load_n(&srpmb.given, __ATOMIC_ACQUIRE) || !srpmb_look()) {
			IOSleep(tee_unlock.rests ? 50 : 1);
		}
	}
}

/* One table for a buffer in wired kernel memory; its physical address, 0 if it will not do. */
uint64_t
tee_wsm_table(uint64_t *table, const void *buffer, uint32_t length, uint64_t flags)
{
	vm_offset_t va = (vm_offset_t)buffer & ~(vm_offset_t)(PTE_LEN - 1);
	uint32_t offset = (uint32_t)((vm_offset_t)buffer & (PTE_LEN - 1));
	uint32_t pages = (offset + length + PTE_LEN - 1) / PTE_LEN;

	if (length == 0 || pages > L2_ENTRIES) {
		return 0;
	}
	bzero(table, PTE_LEN);
	for (uint32_t i = 0; i < pages; i++) {
		uint64_t pa = kvtophys(va + (vm_offset_t)i * PTE_LEN);

		if (pa == 0 || (pa & (PTE_LEN - 1)) != 0) {
			return 0;
		}
		table[i] = pa | flags;
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	return kvtophys((vm_offset_t)table);
}

static uint64_t
ta_page(const void *ta, uint32_t page)
{
	return kvtophys((vm_offset_t)ta + (vm_offset_t)page * PTE_LEN);
}

static uint64_t
table_address(const uint64_t *table)
{
	return kvtophys((vm_offset_t)table);
}

/* The tables of a TA's image (page-aligned, up to TA_MAX), of one of the slots; 0 if they will not do. */
static uint64_t
ta_tables(unsigned int slot, const uint8_t *ta, uint32_t length, uint32_t *type)
{
	const struct bio_tables t = { table_top[slot], table_list[slot], table_data[slot][0], TA_TABLES };
	const uint64_t *table = NULL;

	if (!bio_tables_fill(&t, (length + PTE_LEN - 1) / PTE_LEN, PTE_RO, ta_page, ta, table_address, type, &table)) {
		return 0;
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	return table_address(table);
}

/* The file from the phone's own firmware, checked against the list; a wired copy in *copy, *length. */
static bool
ta_read(unsigned int which, uint8_t **copy, uint32_t *length)
{
	static uint8_t probe[4096];
	const uint8_t *data = NULL;
	uint64_t size = 0, got = 0;
	int waited;

	for (waited = 0; waited < 120 && hakios_ufs_read_partition("VENDOR", 0, probe, sizeof(probe), &got) != 0; waited++) {
		IOSleep(500);
	}
	if (hakios_partition_file("VENDOR", "/vendor", tee_allowed[which].path, TA_MAX, &data, &size) != 0 || data == NULL) {
		tee_say("tee_probe: %s is not on the phone's VENDOR partition (or is larger than %u): no load\n", tee_allowed[which].path, TA_MAX);
		return false;
	}
	/* an MCLF header: "MCLF", version, flags, memory type, service type, instances, uuid */
	if (size < 0x4c || memcmp(data, "MCLF", 4) != 0 || memcmp(data + 0x18, tee_allowed[which].uuid, 16) != 0 ||
	    *(const uint32_t *)(const void *)(data + 0x10) != tee_allowed[which].service) {
		tee_say("tee_probe: %s: its header is not what the list says: no load\n", tee_allowed[which].path);
		return false;
	}
	*copy = IOMallocAligned((size_t)size, PTE_LEN);
	if (*copy == NULL) {
		tee_say("tee_probe: no memory for %llu bytes of TA\n", size);
		return false;
	}
	memcpy(*copy, data, (size_t)size);
	*length = (uint32_t)size;
	{
		SHA256_CTX context;
		uint8_t digest[SHA256_DIGEST_LENGTH];
		uint64_t head = 0;

		SHA256_Init(&context);
		SHA256_Update(&context, data, (size_t)size);
		SHA256_Final(digest, &context);
		for (unsigned int i = 0; i < sizeof(head); i++) {
			head = head << 8 | digest[i];
		}
		tee_newest = head == tee_allowed[which].newest;
		tee_say("tee_probe: %s: SHA-256 %016llx..: %s\n", tee_allowed[which].path, head, tee_newest ? "the same file as in G960FXXUHFVG4" :
		    "NOT the file of G960FXXUHFVG4");
	}
	return true;
}

/* Which firmware the phone's VENDOR partition is from, once: a refusal for age is about this against the bootloader's. */
static void
vendor_version(void)
{
	static const char *const keys[] = { "ro.vendor.build.version.incremental=", "ro.vendor.build.fingerprint=", "ro.vendor.build.date=" };
	static bool said;
	const uint8_t *data = NULL;
	uint64_t size = 0;

	if (said || hakios_partition_file("VENDOR", "/vendor", "/build.prop", 256 * 1024, &data, &size) != 0 || data == NULL) {
		return;
	}
	said = true;
	for (uint64_t at = 0; at < size;) {
		uint64_t end = at;

		while (end < size && data[end] != '\n') {
			end++;
		}
		for (unsigned int k = 0; k < sizeof(keys) / sizeof(keys[0]); k++) {
			if (end - at > strlen(keys[k]) && memcmp(data + at, keys[k], strlen(keys[k])) == 0) {
				tee_say("tee_probe: VENDOR: %.*s\n", (int)MIN(end - at, 160), (const char *)data + at);
			}
		}
		at = end + 1;
	}
}

/* Open a session to a TA of the list. *ta, *ta_length: its copy, for session_close. 0: no session. */
uint32_t
tee_session_open(unsigned int which, unsigned int slot, uint8_t **ta, uint32_t *ta_length)
{
	uint32_t result = 0, session, type = 0;
	bool starts = which >= TA_START_FIRST && which <= TA_START_LAST;
	uint8_t *control = starts ? tci_start[which - TA_START_FIRST] : tee_tci[slot];
	uint64_t *control_table = starts ? table_start[which - TA_START_FIRST] : table_tci[slot];
	uint64_t ta_table, tci_table;

	if (!ta_read(which, ta, ta_length)) {
		return 0;
	}
	ta_table = ta_tables(slot, *ta, *ta_length, &type);
	bzero(control, PTE_LEN);
	tci_table = tee_wsm_table(control_table, control, tee_allowed[which].tci_length, PTE_RW);
	if (ta_table == 0 || tci_table == 0) {
		tee_say("tee_probe: the buffers' tables will not do (%#llx, %#llx): no load\n", ta_table, tci_table);
		IOFreeAligned(*ta, *ta_length);
		return 0;
	}
	vendor_version();
	tee_say("tee_probe: %s, %u bytes, version word %#x, service version %#x, flags %#x, %s\n", tee_allowed[which].path, *ta_length,
	    *(const uint32_t *)(const void *)(*ta + 4), *(const uint32_t *)(const void *)(*ta + 0x48),
	    *(const uint32_t *)(const void *)(*ta + 8), tee_allowed[which].what);
	tee_message_clear();
	/* { id, uuid 4..19, -, tci's table 24, data's table 32, tci's offset 40, length 44, type 48, data's type 52, offset 56, length 60, login 64.., -  } */
	for (uint32_t i = 0; i < 16; i += 4) {
		tee_put32(MCI_MESSAGE + 4 + i, *(const uint32_t *)(const void *)(*ta + 0x18 + i));
	}
	tee_put64(MCI_MESSAGE + 24, tci_table);
	tee_put64(MCI_MESSAGE + 32, ta_table);
	tee_put32(MCI_MESSAGE + 44, tee_allowed[which].tci_length);
	tee_put32(MCI_MESSAGE + 48, WSM_L2);
	tee_put32(MCI_MESSAGE + 52, type);
	tee_put32(MCI_MESSAGE + 60, *ta_length);
	tee_put32(MCI_MESSAGE + 64, GP_LOGIN_MAGIC);
	if (!tee_mcp_command("OPEN_SESSION", MCP_OPEN_SESSION, &result)) {
		/* the secure OS may hold the buffers now: they are not freed; the run ends in a restart */
		return 0;
	}
	session = tee_get32(MCI_MESSAGE + 8);
	tee_say("tee_probe: OPEN_SESSION: result %u, session %#x\n", result, session);
	if (result != 0 || session == 0) {
		if (result == MCP_DOWNGRADE) {
			tee_why(result, !tee_newest ? "the phone's file is older than its secure software allows" : srpmb_why());
		} else {
			tee_why(result, "the secure software refused the phone's file, result %u", result);
		}
		IOFreeAligned(*ta, *ta_length);
		return 0;
	}
	return session;
}

/* True: closed, and the TA's copy freed. */
bool
tee_session_close(uint32_t session, uint8_t *ta, uint32_t ta_length)
{
	uint32_t result = 0;

	for (int tries = 0; tries < 10; tries++) {
		tee_message_clear();
		tee_put32(MCI_MESSAGE + 4, session);
		if (!tee_mcp_command("CLOSE_SESSION", MCP_CLOSE_SESSION, &result)) {
			return false;
		}
		if (result != 28) {     /* MC_MCP_RET_ERR_CLOSE_TASK_FAILED: try again */
			break;
		}
		IOSleep(10);
	}
	tee_say("tee_probe: CLOSE_SESSION: result %u\n", result);
	if (result != 0) {
		tee_lost();             /* its memory is still the secure OS's, and the tables are used again by the next test */
		return false;
	}
	IOFreeAligned(ta, ta_length);
	return true;
}

/* Runs with the secure OS initialised, on core 0: GET_VERSION, then, if asked, one TA opened and closed. */
bool
tee_mcp_round(bool with_ta)
{
	uint8_t *ta = NULL;
	uint32_t ta_length = 0, result = 0, session, payload;
	char product[65];

	tee_time_now();
	tee_message_clear();
	if (!tee_mcp_command("GET_VERSION", MCP_GET_VERSION, &result)) {
		tee_why(0x30, "it started, then gave no answer to the first command");
		return false;
	}
	for (uint32_t i = 0; i < 64; i++) {
		product[i] = (char)tee_mci()[MCI_MESSAGE + 8 + i];
	}
	product[64] = 0;
	tee_say("tee_probe: product \"%s\", MCI %#x\n", product, tee_get32(MCI_MESSAGE + 8 + 64));
	if (result != 0) {
		tee_why(0x31, "it started, then refused the first command (%u)", result);
		return false;
	}
	if (!with_ta) {
		return true;
	}
	session = tee_session_open(TA_BIO, 0, &ta, &ta_length);
	if (session == 0) {
		return false;
	}
	/* no command to it: time for it to start, and anything it says (a TA's exit comes as a payload) */
	if (tee_wait_notification(session, &payload)) {
		tee_say("tee_probe: the TA's session said %#x\n", payload);
	}
	tee_session_close(session, ta, ta_length);
	return true;
}

int
tee_blob_file(const char *path, enum uio_rw rw, uint8_t *blob, uint32_t max, uint32_t *length)
{
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	int fmode = rw == UIO_READ ? FREAD : (FREAD | FWRITE | O_CREAT | O_TRUNC);
	int resid = 0, error;

	error = vnode_open(path, fmode, 0600, VNODE_LOOKUP_NOFOLLOW, &vp, ctx);
	if (error != 0) {
		return error;
	}
	error = vn_rdwr(rw, vp, (caddr_t)blob, (int)(rw == UIO_READ ? max : *length), 0, UIO_SYSSPACE,
	    rw == UIO_WRITE ? IO_SYNC : 0, vfs_context_ucred(ctx), &resid, vfs_context_proc(ctx));
	if (rw == UIO_READ && error == 0) {
		*length = max - (uint32_t)resid;
	}
	if (rw == UIO_WRITE && error == 0) {
		/* past the drive's own cache too: this phone is often switched off by its keys */
		error = resid != 0 ? EIO : VNOP_IOCTL(vp, F_FULLFSYNC, NULL, 0, ctx) != 0 ? VNOP_FSYNC(vp, MNT_WAIT, ctx) : 0;
	}
	(void)vnode_close(vp, fmode, ctx);
	return error;
}

/* The secure OS gets time, as Android's scheduler gives it, until it has nothing to do or `ms` are over. */
static bool
let_it_run(uint32_t ms)
{
	uint64_t answer[4], last[4] = { 0 }, span, deadline;
	int slice = 0;

	nanoseconds_to_absolutetime((uint64_t)ms * NSEC_PER_MSEC, &span);
	deadline = mach_absolute_time() + span;
	do {
		bool yield = slice-- > 0;

		if (!yield) {
			slice = SCHEDULE_NSIQ_EVERY;
		}
		tee_time_now();
		tee_put32(MCI_FLAGS_TIMEOUT, ~0u);
		if (!tee_call(yield ? "N_YIELD" : "N_SIQ", yield ? MC_SMC_N_YIELD : MC_SMC_N_SIQ, 0, 0, 0, answer, last) || answer[1] != 0) {
			tee_say("tee_probe: it could not be given time (code %#llx)\n", answer[1]);
			return false;
		}
		__asm__ volatile ("dsb sy" ::: "memory");
	} while (tee_get32(MCI_FLAGS_SCHEDULE) != 0 && mach_absolute_time() < deadline);
	return true;
}

/*
 * What Android's daemon opens before anything else (vendor/etc/init/mobicore.rc of G960FXXUHFVG4: mcDriverDaemon -r ...), in its
 * order; its fourth, ...1c, is not in that firmware. They stay open. As there (admin.c, load_driver()), each gets a control page
 * that nothing is ever said through, since its header does not have the flag for none (bit 1): without the page the secure OS
 * answers 8, a wrong length in the command (seen on the phone). The image and its tables are the secure OS's only during the call
 * (Android's driver frees them after it). One that is refused is logged and passed over.
 * The key manager's can ask for the phone's RPMB: its reads are answered, a write is refused (hakios.exynos_srpmb.h).
 */
void
tee_android_start(void)
{
	static const uint8_t first[] = { TA_START_FIRST, TA_START_CRYPTO, TA_START_KEYMAN, TA_START_LAST };
	static bool done, open[sizeof(first)];
	unsigned int opened = 0;
	bool told = false;

	if (done) {
		goto say_which;
	}
	done = true;
	for (unsigned int i = 0; i < sizeof(first) && !tee_fpt.broken && !tee_fpt_stop; i++) {
		uint8_t *ta = NULL;
		uint32_t length = 0;

		if (tee_session_open(first[i], 0, &ta, &length) != 0) {
			open[i] = true;
			IOFreeAligned(ta, length);
			if (!let_it_run(500)) {
				tee_lost();
			}
		}
		srpmb_tell(tee_allowed[first[i]].what, false);
	}
	told = true;
say_which:
	/* said again at every test of this boot, as the application's log begins anew with each */
	for (unsigned int i = 0; i < sizeof(first); i++) {
		opened += open[i];
		tee_say("tee_probe: at the start of this boot: %s: %s\n", tee_allowed[first[i]].what, open[i] ? "opened" : "NOT opened");
	}
	tee_say("tee_probe: PROTECTED STORAGE: %s, %u requests in this boot: %u read, %u refused, %u failed\n",
	    srpmb.given ? "listening" : "not listening", srpmb.asked, srpmb.passed, srpmb.refused, srpmb.failed);
	if (!told) {
		srpmb_tell("earlier", true);
	}
	tee_say("tee_probe: %u of Android's %u start-up drivers opened\n", opened, (unsigned int)sizeof(first));
	/* theirs are not the test's reasons */
	tee_fpt.code = 0;
	bzero(tee_fpt.text, sizeof(tee_fpt.text));
	if (tee_fpt.broken) {
		tee_why(0x40, "it stopped answering while Android's own drivers were opened");
	}
}

const char *
tee_what(unsigned int which)
{
	return tee_allowed[which].what;
}

/* for tee_run(): as Android, the buffer is given before the secure OS is started */
void
tee_srpmb_give(void)
{
	srpmb_give();
}

void
tee_srpmb_tell(const char *when, bool again)
{
	srpmb_tell(when, again);
}
