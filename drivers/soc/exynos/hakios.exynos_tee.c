#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_tee.c: probes the Galaxy S9's secure OS (Kinibi) from XNU, one step per boot argument.
 *
 * Depends on the SMC path to EL3, the UFS partition reader (hakios_ufs_read_partition and hakios_partition_file)
 * for the TA files, and loader_log_line for the log. Nothing runs unless tee_probe is set to 1 through 6:
 *
 *   tee_probe=1   one read-only MC_FC_INFO (0xFF000002), extended id 0 (MCI_VERSION)
 *   tee_probe=2   that, then the start: MC_FC_INIT, the init values, one empty N-SIQ, then MC_FC_INFO and
 *                 N_YIELD in turn until the state is no longer 0, for at most TEE_POLL_S
 *   tee_probe=3   that, then one MCP round: GET_VERSION, then open and close the TA on the list below, loaded
 *                 from the phone's VENDOR partition
 *   tee_probe=4   that, then one keymaster test on TA ...3e: configure, generate or reuse an HMAC key (the
 *                 blob is kept in KM_TEST_BLOB), and HMAC a fixed test value twice
 *
 *   tee_probe=5   tee_probe=3, then the fingerprint reader's two parts opened and closed, in Android's order: its secure
 *                 driver (...d0...0e), then its trusted application (...2e). No command is sent to either and the
 *                 sensor is not powered: the question is only whether the secure OS runs them for this kernel
 *   tee_probe=6   tee_probe=3, then the reader powered and clocked as Android does, both parts opened, two buffers mapped,
 *                 and the application asked: which reader is there, to prepare it (it calibrates itself), and to look for a
 *                 finger with an empty list of enrolled ones, to see that it is quiet. Then one finger is enrolled, with a token
 *                 from Samsung's gatekeeper for a passcode of this test's own, and looked for again. The template and the
 *                 gatekeeper's record, both sealed by the secure OS, stay in this kernel's memory until the phone restarts, and
 *                 no lock of the phone's knows this finger
 *
 * Limits: no RPMB write (the secure world's reads of it are passed on, all else is refused: hakios.exynos_srpmb.h). The only files written are the test blob at KM_TEST_BLOB and the
 * fingerprint reader's calibration at FP_CALIBRATION_FILE and a saved finger at FP_FINGER_FILE, all under /private/var. Nothing
 * is written to EFS or any other partition. No TA attestation, and nothing from keymaster's key installers.
 * No TA other than those on the list is loaded.
 *
 * The same test runs without tee_probe when the Fingerprint application asks (kern.hakios.fptest, hakios.fptest.h): the
 * secure OS is started at the first of them and stays, and a later one goes straight to its applications. One at a time.
 *
 * Each call's four returned registers are logged. After TEE_LOG_CALLS calls, only a call whose answer differs
 * from the previous answer of that call is logged (x0 aside: it is the call's own number, which N_YIELD and N_SIQ take in turn).
 *
 * Not used: MC_FC_MEM_TRACE (Android's driver makes it first, for its log; the init call does not depend on it),
 * MC_FC_SWAP_CPU, the Rich OS daemon and its services, the storage proxy, RPMB, EFS, and any TA not on the list.
 * The secure interrupt (SPI 233) is not taken; everything is polled.
 *
 * tee_probe=1 exists because Android's driver calls MC_FC_INFO only after its init call. On one device, observed:
 * MC_FC_INFO before init returned x0=0xff000002 x1=0 x2=0 x3=0x10006 after 28 us. With tee_probe=2 on the same
 * device: INIT x1=0 x2=1 (LPAE), N_SIQ x1=0, state 0, ten N_YIELDs x1=0, then state 2 with MCI 0x10006.
 * A hang, an SError or a halted secure OS are still possible, so:
 *   the core       the secure OS's fastcalls belong to the core it runs on: core 0, until told otherwise. Android's
 *                  worker is pinned there. On the S9 with cpus=8, that core starts as the boot loader's and becomes
 *                  the kernel's after the ufs=3 switch (patch 1513). The thread waits for it, moves to each core the
 *                  scheduler has, reads MPIDR_EL1 there, and stays on the one that reads 0x81000000 (the A55s' whole
 *                  MPIDR is what Android's table has). Every call checks it again. Without such a core within
 *                  TEE_WAIT_S, no call is made.
 *   the memory     the MCI block is a static buffer of this file: not from XNU's allocators, never moved, physically
 *                  contiguous (checked), cacheable like Android's. A mapping of memory outside XNU's RAM is
 *                  write-combined (hakios_physmap_wc), which the secure OS's side could not be coherent with. The block
 *                  holds nothing else, and a run's end restarts the SoC, so nothing else gets that memory while the
 *                  secure OS knows it.
 *   a hang         a watcher thread on another core panics if a call has not returned after TEE_HANG_S. With core 0
 *                  gone (the loader's core), nothing feeds the Exynos watchdog, so the device restarts into TWRP.
 *                  The log is then in last_kmsg (esslog=1).
 *
 * The block (Android's order, offsets from its start; 2 x 16 KB here, 29912 bytes used):
 *   0       the queue to the secure OS: { write count, read count, size = 64 } and 64 notifications of 8 bytes
 *   524     the queue from it, the same
 *   1048    the MCP buffer, 160 bytes: 16 of flags { schedule, sleep request and state, timeout, reserved }, then the
 *           message, here the init values { flags, irq, time's offset, its length, sessions' offset, their length }
 *   1208    256 inter-world sessions of 112 bytes (only reserved here: nothing is ever opened)
 *   29880   the time: { wall seconds, wall nanoseconds, monotonic seconds, monotonic nanoseconds }, u64s; set before the init call
 *
 * The init call: x0 0xFF000001, x1 the block's physical address' low half, x2 (its high half << 16) | the queues' length,
 * x3 (the MCP buffer's offset << 16) | its length; back x1 the return code, x2 flags (bit 0 LPAE). The init values
 * follow it, as flags TIME | IWP, irq the S-SIQ's GIC number (SPI 233 + 32).
 *
 * The MCP round (tee_probe=3). Numbers from mci/mcimcp.h; behaviour from mcp.c, nq.c, scheduler.c and mmu.c.
 *   a command   written over the init values, 144 bytes at most. Then a notification (session 0, payload 0) goes
 *               into the queue to the secure OS, an N-SIQ is sent, and the secure OS gets time until a notification
 *               for session 0 comes back in the other queue. The answer is in the same place: { command | 1 << 31, result, ... }
 *   its time    while MCP's flags say "not idle": N_YIELD, and every fifth time an N-SIQ, as Android's scheduler does.
 *               While "idle": a 1 ms sleep and an N-SIQ, because the interrupt that would say it wants time is not taken here
 *   a buffer    one 4 KB page table of at most 256 64-bit entries (WSM_L2; the init call's x2 bit 0, LPAE, says 64-bit,
 *               and the phone answered 1): 4 KB pages, normal cacheable inner-shareable, non-secure, execute-never,
 *               read-only for the TA's own image. A table covers 1 MB; a larger TA is
 *               passed as a page of tables (WSM_L1, hakios.exynos_tee_bio.h)
 *   open        the TA's file in such a buffer, a TCI in another, the login word "GPA1" with an all-zero (public) identity
 *   not done    MC_FC_SWAP_CPU. The secure OS's halted state is read and logged, and the driver
 *               stops, as a boot with no TEE would. It does not panic
 * The list of what may be loaded is tee_allowed[]; each file is also checked against its own MCLF header.
 *
 * tee_probe=4, keymaster's client side (facts from disassembling the phone's libkeymaster_helper_vendor.so, for
 * interoperating with the owner's own phone; no code copied):
 *   the session  TA opened from its bytes; a 16-byte TCI, two 0x9008-byte buffers mapped into it (MCP's MAP); the TCI is
 *                { in's secure address, out's secure address, 0, 0 }, u32s. A request: notify the session, wait for its notification
 *   a buffer     { length, u64 } then DER. In: KM_INDATA, out: KM_OUTDATA
 *   KM_INDATA    SEQUENCE { ver 2, km_ver 20, cmd, pid, [0] int0, [1] long0, [2] bin0, [3] bin1, [4] key, [8] SET OF param }, each [n]
 *                EXPLICIT OPTIONAL; a param is SEQUENCE { tag, [0] i, [1] b }
 *   KM_OUTDATA   SEQUENCE { ver, cmd, pid, err, [0] int0, [1] long0, [2] bin0, [3] bin1, [4] SET OF param, [5] log }
 *   cmds         2 generate, 8 begin, 9 update, 10 finish, 15 configure. Tags and values as Android's keymaster
 *   configure    takes the OS version and patch level. The real HAL also sends the file /vendor/tima_measurement_info,
 *                on user builds only. The TA then goes on to an ICCC trustboot initialisation that writes a flag through
 *                Iccc_phys_write. Without the file it logs "Cannot get tima measurement file" and goes on (seen in the
 *                TA's code; not observed on a phone). So this code does not send it
 *
 * tee_probe=6, the fingerprint reader (ET510 on SPI1, "secure-mode"). SPI1 and USI00's mode word belong to the secure world: this
 * kernel's reads of them abort, so they are never touched here. What Android's normal world does, and so does this:
 *   the clocks    USI00 of CMU_PERIC0: its four gates, its Q-channel, its divider to 50 MHz (SCLK a quarter, 12.5 MHz),
 *                 or 16 MHz (4 MHz) while the application reads the reader's own memory
 *   the pins      gpa1-3 (ALIVE), the reader's interrupt: an input without a pull, function 0xf to latch a falling edge.
 *                 gpm43-0 (CMGP), its supply. Port 0 pin 6 of the PCAL6524, its reset, through the Bluetooth driver,
 *                 which has that chip's bus (hakios_pcal6524_p0)
 *   on            the clocks, the interrupt pin, the supply, 1.1 ms, the reset high, 10 ms
 *   off           MC_FC_FP_CS_SET (0x83000027), the reset low, the supply off, the interrupt pin pulled down, the clocks as found
 * The commands and what the application's opcodes ask for: hakios.exynos_tee_bio.h.
 * Sources: drivers/fingerprint/et5xx-spi.c and fingerprint.h, exynos9810-starlte_eur_open_26.dts, cal-if/exynos9810/cmucal-sfr.c,
 * pinctrl-exynos.c.
 *
 * Sources for the facts: Samsung's kernel, Scion-Project/android_kernel_samsung_exynos9810 at e5906667068e (GPL),
 * read for these facts; no code copied. drivers/gud/gud-exynos9810/MobiCoreDriver: mci/mcifc.h, mci/mcinq.h,
 * mci/mcimcp.h, mci/mcitime.h, mci/mciiwp.h, mci/mcloadformat.h (the numbers and the layout); fastcall.c (the
 * registers; the worker on core 0); nq.c (the block's order, the sequence, the poll); main.c (what comes first);
 * platform.h (the core's MPIDR); mcp.c, scheduler.c, mmu.c. Interrupt: arch/arm64/boot/dts/exynos/
 * exynos9810-starlte_eur_open_26.dts.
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

extern int vsnprintf(char *, size_t, const char *, va_list) __printflike(3, 0);
extern bool ml_cpu_idle_time(int cpu_id, uint64_t *idle);
extern void *cpu_to_processor(int cpu);
extern void *thread_bind(void *processor);
extern int thread_block(void *continuation);

#define MC_FC_INIT              0xFF000001ull
#define MC_FC_INFO              0xFF000002ull
#define EXT_MCI_VERSION         0ull
#define STATE_NOT_INITIALIZED   0
#define STATE_INITIALIZED       2
#define STATE_HALT              3
#define CORE0_MPIDR             0x81000000ull
#define TEE_WAIT_S              240     /* how long the core may take to be the kernel's */
#define TEE_SETTLE_S            10      /* after it is: the boot's busy start is over */
#define TEE_HANG_S              30      /* one call not back after this: a panic, and the watchdog */
#define TEE_POLL_S              30      /* how long the state may take */
#define TEE_YIELDS              10      /* N_YIELDs between two looks at the state, as Android's */

uint8_t tee_mci[MCI_BYTES] __attribute__((aligned(16384)));

volatile uint32_t tee_finished;           /* the last generation whose calls are over */
static volatile uint64_t call_began;            /* mach_absolute_time of the call under way, 0: none */
static const char * volatile call_name;
uint32_t tee_calls_logged;

/* What the application is told. Written by the test's thread only, but for the marks of a start and a stop. */
struct hakios_fptest_status tee_fpt = { .version = FPTEST_VERSION, .size = sizeof(struct hakios_fptest_status) };
struct hakios_finger_status tee_finger = { .version = FINGER_VERSION, .size = sizeof(struct hakios_finger_status) };
uint64_t tee_fpt_touch_ends;                 /* mach_absolute_time, 0: not the time to touch */
volatile uint32_t tee_fpt_stop;
uint32_t tee_busy;                       /* a test, or tee_probe, has the secure OS */
static bool tee_up;                             /* it was started in this boot, and its first round went well */
static uint32_t tee_generation;                 /* of the watching thread */

struct tee_unlock tee_unlock = { .now = { .version = FINGER_UNLOCK_VERSION, .size = sizeof(struct hakios_finger_unlock) } };
char tee_fpt_log[FPTEST_LOG];
uint32_t tee_fpt_log_end;                    /* bytes ever written; the ring's place is this modulo its size */

void
tee_fpt_step(enum fptest_step step, enum fptest_result result)
{
	__atomic_store_n(&tee_fpt.result[step], (uint8_t)result, __ATOMIC_RELEASE);
}

/* The secure OS did not answer, or may still have our memory: nothing more is asked of it in this boot. */
void
tee_lost(void)
{
	if (tee_fpt.broken == 0) {
		tee_say("hakios: finger: the secure OS stopped answering: nothing more is asked of it in this boot\n");
	}
	tee_fpt.broken = 1;
}

/* tee_say() is one thread's at a time but for the watcher's last words, so the ring has no lock: a torn line is only seen */
static void
fpt_log_add(const char *line)
{
	uint32_t end = tee_fpt_log_end;

	for (; *line != 0; line++) {
		tee_fpt_log[end++ % FPTEST_LOG] = *line;
	}
	__atomic_store_n(&tee_fpt_log_end, end, __ATOMIC_RELEASE);
}

int
tee_say(const char *format, ...)
{
	char line[256];
	va_list list;
	int length;

	va_start(list, format);
	length = vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	if (tee_unlock.busy) {
		/* the newest: the older half goes when it is full */
		if (length >= 0 && tee_unlock.length + (uint32_t)length >= UNLOCK_LOG && length < UNLOCK_LOG / 2) {
			memmove(tee_unlock.log, tee_unlock.log + UNLOCK_LOG / 2, tee_unlock.length - MIN(tee_unlock.length, UNLOCK_LOG / 2));
			tee_unlock.length -= MIN(tee_unlock.length, UNLOCK_LOG / 2);
		}
		tee_unlock.length += strlcpy(tee_unlock.log + tee_unlock.length, line, UNLOCK_LOG - tee_unlock.length);
		return length;
	}
	loader_log_line(line);
	printf("%s", line);
	fpt_log_add(line);
	return length;
}

/*
 * Why a step failed: a number the application shows as the code, and a sentence. The first reason of a test stays.
 * What comes here: the secure OS's start, and an application or a driver it would not open.
 */
void
tee_why(uint32_t code, const char *format, ...)
{
	va_list list;

	if (tee_fpt.code != 0) {
		return;
	}
	va_start(list, format);
	(void)vsnprintf(tee_fpt.text, sizeof(tee_fpt.text), format, list);
	va_end(list);
	tee_fpt.code = code;
	tee_say("tee_probe: the reason, %#x: %s\n", code, tee_fpt.text);
}

void
tee_bind_to(int cpu)
{
	(void)thread_bind(cpu < 0 ? NULL : cpu_to_processor(cpu));
	(void)thread_block(NULL);             /* lets the bind take effect */
}

/* A core the scheduler knows, once it has been idle. A core not yet used by the kernel has not been. */
static bool
core_is_ours(int cpu)
{
	uint64_t idle = 0;

	return cpu_to_processor(cpu) != NULL && ml_cpu_idle_time(cpu, &idle) && idle != 0;
}

/* The kernel's number of the core that reads CORE0_MPIDR, -1 while there is none. *other: another core of the kernel's. */
static int
find_core0(int *other)
{
	const ml_topology_info_t *topology = ml_get_topology_info();
	int found = -1;

	*other = -1;
	/*
	 * The likely ones first (core 0 by its affinity, and the boot processor, which never goes), and no further than needed:
	 * a thread bound to a core that is switched off (sleep_cores=) waits until it is back.
	 */
	for (int likely = 1; likely >= 0; likely--) {
		for (unsigned int i = 0; i < topology->num_cpus && (found < 0 || *other < 0); i++) {
			int cpu = (int)topology->cpus[i].cpu_id;
			uint64_t mpidr;

			if (((topology->cpus[i].phys_id & 0xffffffu) == (CORE0_MPIDR & 0xffffffu) || cpu == 0) != likely || !core_is_ours(cpu)) {
				continue;
			}
			tee_bind_to(cpu);
			mpidr = __builtin_arm_rsr64("MPIDR_EL1");
			tee_bind_to(-1);
			if (mpidr == CORE0_MPIDR) {
				found = cpu;
			} else if (*other < 0) {
				*other = cpu;
			}
		}
	}
	return found;
}

/* The same, waited for. *other is looked for again each time. */
static int
find_core0_soon(int *other, unsigned int wait_s)
{
	int core0 = find_core0(other);

	for (unsigned int s = 0; s < wait_s && (core0 < 0 || *other < 0); s += 2) {
		IOSleep(2000);
		core0 = find_core0(other);
	}
	return core0;
}

/* The SMC itself: x0 to x3 go through Carbon (EL2) to EL3, and x0 to x3 come back. */
static void
smc4(uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t answer[4])
{
	register uint64_t x0 __asm__("x0") = a0;
	register uint64_t x1 __asm__("x1") = a1;
	register uint64_t x2 __asm__("x2") = a2;
	register uint64_t x3 __asm__("x3") = a3;

	__asm__ volatile ("smc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3) : :
            "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
	answer[0] = x0;
	answer[1] = x1;
	answer[2] = x2;
	answer[3] = x3;
}

/* One call on core 0, watched and logged. False, and no call, off core 0. */
bool
tee_call(const char *name, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t answer[4], uint64_t last[4])
{
	uint64_t mpidr = __builtin_arm_rsr64("MPIDR_EL1"), began, took, ns;
	boolean_t enabled;

	if (mpidr != CORE0_MPIDR) {
		tee_say("tee_probe: %s: MPIDR reads %#llx, not %#llx: NO CALL MADE\n", name, mpidr, CORE0_MPIDR);
		tee_why(0x13, "it ran on the wrong processor core (%#llx)", mpidr);
		return false;
	}
	enabled = ml_set_interrupts_enabled(FALSE);
	__asm__ volatile ("dsb sy" ::: "memory");
	began = mach_absolute_time();
	call_name = name;
	__atomic_store_n(&call_began, began, __ATOMIC_RELEASE);
	__asm__ volatile ("dsb sy" ::: "memory");
	smc4(a0, a1, a2, a3, answer);
	took = mach_absolute_time() - began;
	__atomic_store_n(&call_began, 0, __ATOMIC_RELEASE);
	(void)ml_set_interrupts_enabled(enabled);
	absolutetime_to_nanoseconds(took, &ns);
	if (tee_calls_logged < TEE_LOG_CALLS || last == NULL || memcmp(answer + 1, last + 1, 3 * sizeof(uint64_t)) != 0) {
		tee_calls_logged++;
		tee_say("tee_probe: %s(x1=%#llx x2=%#llx x3=%#llx): %llu us: x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n", name, a1, a2, a3,
		    ns / 1000, answer[0], answer[1], answer[2], answer[3]);
	}
	if (last != NULL) {
		memcpy(last, answer, 4 * sizeof(uint64_t));
	}
	return true;
}

static void
watch_thread(void *arg, __unused wait_result_t wr)
{
	uint32_t generation = (uint32_t)((uintptr_t)arg >> 8);
	uint64_t limit, began;

	nanoseconds_to_absolutetime((uint64_t)TEE_HANG_S * NSEC_PER_SEC, &limit);
	tee_bind_to((int)((uintptr_t)arg & 0xff));
	while (__atomic_load_n(&tee_finished, __ATOMIC_ACQUIRE) < generation) {
		began = __atomic_load_n(&call_began, __ATOMIC_ACQUIRE);
		if (began != 0 && mach_absolute_time() - began > limit) {
			tee_say("tee_probe: %s has not come back after %d s: the core is gone; a panic, then the watchdog\n", call_name, TEE_HANG_S);
			IOSleep(500);
			panic("tee_probe: %s has not returned after %d s", call_name, TEE_HANG_S);
		}
		IOSleep(200);
	}
}

/* what Android's driver reads back when the secure OS has halted (nq.c): the same ids, read only, logged */
static void
halted(void)
{
	static const uint32_t ids[] = { 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 19, 20, 21, 22 };
	uint64_t answer[4];

	for (unsigned int i = 0; i < sizeof(ids) / sizeof(ids[0]); i++) {
		if (!tee_call("INFO, extended", MC_FC_INFO, ids[i], 0, 0, answer, NULL)) {
			return;
		}
	}
}

/* Starts the secure OS from state 0, on core 0: the block, INIT, the init values, an N-SIQ, then polls the state. */
static bool
start(void)
{
	uint64_t base = kvtophys((vm_offset_t)tee_mci), answer[4], last_info[4] = { 0 }, last_yield[4] = { 0 };
	uint64_t deadline, span, yields = 0, looks = 0;
	bool initialised = false;
	clock_sec_t seconds;
	clock_nsec_t nanos;

	for (uint32_t offset = 16384; offset < MCI_BYTES; offset += 16384) {
		if (kvtophys((vm_offset_t)tee_mci + offset) != base + offset) {
			tee_say("tee_probe: the block is not contiguous at +%u (%#llx from %#llx): NO INIT\n", offset,
			    kvtophys((vm_offset_t)tee_mci + offset), base);
			tee_why(0x20, "the shared memory is not in one piece");
			return false;
		}
	}
	if (base == 0 || (base & 0x3fff) != 0 || (base >> 48) != 0) {
		tee_say("tee_probe: the block at %#llx will not do: NO INIT\n", base);
		tee_why(0x21, "the shared memory is at the wrong address");
		return false;
	}
	tee_put32(8, MCI_QUEUE_ELEMENTS);
	tee_put32(MCI_QUEUE_RX + 8, MCI_QUEUE_ELEMENTS);
	clock_get_calendar_nanotime(&seconds, &nanos);
	tee_put64(MCI_TIME, (uint64_t)seconds);
	tee_put64(MCI_TIME + 8, (uint64_t)nanos);
	__asm__ volatile ("dsb sy" ::: "memory");
	tee_say("tee_probe: the block at %#llx, %u bytes, kernel %p\n", base, MCI_BYTES, tee_mci);

	if (!tee_call("INIT", MC_FC_INIT, base & 0xffffffffull, ((base >> 32) << 16) | MCI_QUEUES_LEN,
	    ((uint64_t)MCI_MCP << 16) | MCI_MCP_LEN, answer, NULL)) {
		return false;
	}
	if (answer[1] != 0) {
		tee_say("tee_probe: INIT returned code %#llx: stopping\n", answer[1]);
		tee_why(0x22, "INIT returned %#llx", answer[1]);
		return false;
	}
	tee_say("tee_probe: INIT's flags %#llx: %s\n", answer[2], (answer[2] & 1) != 0 ? "64-bit tables, as this file makes them" :
	    "it does NOT say 64-bit tables, the only ones this file makes");
	tee_put32(MCI_INIT_VALUES, IV_FLAG_TIME | IV_FLAG_IWP);
	tee_put32(MCI_INIT_VALUES + 4, SSIQ_GIC_NUMBER);
	tee_put32(MCI_INIT_VALUES + 8, MCI_TIME);
	tee_put32(MCI_INIT_VALUES + 12, MCI_TIME_LEN);
	tee_put32(MCI_INIT_VALUES + 16, MCI_SESSIONS);
	tee_put32(MCI_INIT_VALUES + 20, MCI_SESSIONS_LEN);
	__asm__ volatile ("dsb sy" ::: "memory");

	if (!tee_call("N_SIQ", MC_SMC_N_SIQ, 0, 0, 0, answer, NULL)) {
		return false;
	}
	if (answer[1] != 0) {
		tee_say("tee_probe: N_SIQ returned code %#llx: stopping\n", answer[1]);
		tee_why(0x23, "the first N-SIQ returned %#llx", answer[1]);
		return false;
	}

	nanoseconds_to_absolutetime((uint64_t)TEE_POLL_S * NSEC_PER_SEC, &span);
	deadline = mach_absolute_time() + span;
	for (;;) {
		uint64_t state;

		if (!tee_call("INFO", MC_FC_INFO, EXT_MCI_VERSION, 0, 0, answer, last_info)) {
			return false;
		}
		looks++;
		state = answer[2] & 0xffffffffull;
		if (answer[1] != 0) {
			tee_say("tee_probe: INFO returned code %#llx: stopping\n", answer[1]);
			tee_why(0x24, "INFO returned %#llx after INIT", answer[1]);
			break;
		}
		if (state == STATE_INITIALIZED) {
			tee_say("tee_probe: state 2 (initialised) after %llu looks and %llu yields; MCI %#llx\n", looks, yields, answer[3]);
			initialised = true;
			break;
		}
		if (state != STATE_NOT_INITIALIZED) {
			tee_say("tee_probe: state %llu after %llu looks and %llu yields\n", state, looks, yields);
			tee_why(0x25, "state %llu after INIT (1: refused, 3: halted)", state);
			if (state == STATE_HALT) {
				halted();
			}
			break;
		}
		if (mach_absolute_time() > deadline) {
			tee_say("tee_probe: still state 0 after %d s, %llu looks and %llu yields: stopping\n", TEE_POLL_S, looks, yields);
			tee_why(0x26, "still not started after %d s", TEE_POLL_S);
			break;
		}
		for (int i = 0; i < TEE_YIELDS; i++) {
			if (!tee_call("N_YIELD", MC_SMC_N_YIELD, 0, 0, 0, answer, last_yield)) {
				return false;
			}
			yields++;
			if (answer[1] != 0) {
				tee_say("tee_probe: N_YIELD returned code %#llx: stopping\n", answer[1]);
				tee_why(0x27, "N_YIELD returned %#llx", answer[1]);
				goto out;
			}
		}
		IOSleep(1);
	}
out:
	__asm__ volatile ("dsb sy" ::: "memory");
	tee_say("tee_probe: the block now: to it write %u read %u size %u; from it write %u read %u size %u; MCP flags %#x %#x %d %#x; "
	    "message %#x %#x %#x %#x %#x %#x\n", tee_get32(0), tee_get32(4), tee_get32(8), tee_get32(MCI_QUEUE_RX), tee_get32(MCI_QUEUE_RX + 4),
	    tee_get32(MCI_QUEUE_RX + 8), tee_get32(MCI_MCP), tee_get32(MCI_MCP + 4), (int)tee_get32(MCI_MCP + 8), tee_get32(MCI_MCP + 12),
	    tee_get32(MCI_INIT_VALUES), tee_get32(MCI_INIT_VALUES + 4), tee_get32(MCI_INIT_VALUES + 8), tee_get32(MCI_INIT_VALUES + 12),
	    tee_get32(MCI_INIT_VALUES + 16), tee_get32(MCI_INIT_VALUES + 20));
	return initialised;
}

void
tee_time_now(void)
{
	clock_sec_t seconds;
	clock_nsec_t nanos;
	uint64_t ns;

	clock_get_calendar_nanotime(&seconds, &nanos);
	tee_put64(MCI_TIME, (uint64_t)seconds);
	tee_put64(MCI_TIME + 8, (uint64_t)nanos);
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	tee_put64(MCI_TIME + 16, ns / NSEC_PER_SEC);
	tee_put64(MCI_TIME + 24, ns % NSEC_PER_SEC);
}

/* The secure OS gets time until a notification for `session` has come back: its payload in *payload. False: none came. */
bool
tee_wait_notification(uint32_t session, uint32_t *payload)
{
	static uint64_t last_yield[4], last_siq[4];
	uint64_t answer[4], deadline, span;
	uint32_t calls = 0;
	int slice = SCHEDULE_NSIQ_EVERY;

	nanoseconds_to_absolutetime((uint64_t)MCP_WAIT_S * NSEC_PER_SEC, &span);
	deadline = mach_absolute_time() + span;
	for (;;) {
		bool idle, yield, got = false;

		__asm__ volatile ("dsb sy" ::: "memory");
		while (tee_get32(MCI_QUEUE_RX) != tee_get32(MCI_QUEUE_RX + 4)) {
			uint32_t read = tee_get32(MCI_QUEUE_RX + 4);
			uint32_t at = MCI_QUEUE_RX + NQ_HEADER + (read % MCI_QUEUE_ELEMENTS) * NQ_ELEMENT;
			uint32_t from = tee_get32(at), value = tee_get32(at + 4);

			__asm__ volatile ("dmb sy" ::: "memory");
			tee_put32(MCI_QUEUE_RX + 4, read + 1);
			__asm__ volatile ("dsb sy" ::: "memory");
			if (from == SID_MCP || from != session || value != 0) {         /* an application's plain answer is told by who asked */
				tee_say("tee_probe: notification from session %#x, payload %#x\n", from, value);
			}
			if (from == session && !got) {
				*payload = value;
				got = true;
			}
		}
		if (got) {
			return true;
		}
		if (mach_absolute_time() > deadline) {
			tee_say("tee_probe: no notification for session %#x after %d s, %u calls\n", session, MCP_WAIT_S, calls);
			return false;
		}
		tee_time_now();
		idle = tee_get32(MCI_FLAGS_SCHEDULE) == 0;
		tee_put32(MCI_FLAGS_TIMEOUT, ~0u);          /* as Android's before each scheduling call: the secure OS writes its own */
		yield = !idle && slice-- > 0;
		if (idle) {
			IOSleep(1);
		}
		if (yield) {
			if (!tee_call("N_YIELD", MC_SMC_N_YIELD, 0, 0, 0, answer, last_yield)) {
				return false;
			}
		} else {
			slice = SCHEDULE_NSIQ_EVERY;
			if (!tee_call("N_SIQ", MC_SMC_N_SIQ, 0, 0, 0, answer, last_siq)) {
				return false;
			}
		}
		calls++;
		if (answer[1] != 0) {
			tee_say("tee_probe: the secure OS's scheduling call returned code %#llx: stopping\n", answer[1]);
			return false;
		}
	}
}

/* Queue a notification to the secure OS, as Android's: the element, a barrier, the counter. */
bool
tee_notify(uint32_t session, uint32_t payload)
{
	uint32_t write = tee_get32(0);
	uint32_t at = NQ_HEADER + (write % MCI_QUEUE_ELEMENTS) * NQ_ELEMENT;

	if (write - tee_get32(4) >= MCI_QUEUE_ELEMENTS) {
		tee_say("tee_probe: the queue to the secure OS is full\n");
		return false;
	}
	tee_put32(at, session);
	tee_put32(at + 4, payload);
	__asm__ volatile ("dmb sy" ::: "memory");
	tee_put32(0, write + 1);
	__asm__ volatile ("dsb sy" ::: "memory");
	return true;
}

/* A command is at MCI_MESSAGE. The answer's result in *result. False: nothing usable came back. */
bool
tee_mcp_command(const char *name, uint32_t id, uint32_t *result)
{
	uint64_t answer[4];
	uint32_t payload = 0;

	tee_put32(MCI_MESSAGE, id);
	if (!tee_notify(SID_MCP, 0) || !tee_call(name, MC_SMC_N_SIQ, 0, 0, 0, answer, NULL) || answer[1] != 0 ||
	    !tee_wait_notification(SID_MCP, &payload)) {
		tee_say("tee_probe: %s: no answer\n", name);
		tee_lost();
		return false;
	}
	if (tee_get32(MCI_MESSAGE) != (id | MCP_RESPONSE)) {
		tee_say("tee_probe: %s: the answer's id is %#x, not %#x\n", name, tee_get32(MCI_MESSAGE), id | MCP_RESPONSE);
		tee_lost();
		return false;
	}
	*result = tee_get32(MCI_MESSAGE + 4);
	tee_say("tee_probe: %s: MCP result %u\n", name, *result);
	return true;
}

void
tee_message_clear(void)
{
	for (uint32_t i = 0; i < MCI_MESSAGE_LEN; i += 4) {
		tee_put32(MCI_MESSAGE + i, 0);
	}
}

uint32_t
tee_ms_since(uint64_t from)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time() - from, &ns);
	return (uint32_t)(ns / NSEC_PER_MSEC);
}

/*
 * The secure OS from wherever it is to its first round done, then the test: on core 0, watched, by the one that has tee_busy.
 * on: tee_probe's number.
 */
void
tee_run(uint32_t on, unsigned int wait_s, unsigned int settle_s)
{
	uint64_t answer[4];
	thread_t thread;
	int other_core = -1, core0 = find_core0_soon(&other_core, wait_s);
	uint32_t generation;
	bool listens = false;

	if (core0 < 0 || other_core < 0) {
		tee_say("tee_probe: no core reads MPIDR %#llx after %d s (another core: %d): NO CALL MADE\n", CORE0_MPIDR, wait_s, other_core);
		tee_why(0x10, "%s was not found", core0 < 0 ? "processor core 0" : "a second processor core");
		return;
	}
	IOSleep(settle_s * 1000);
	generation = ++tee_generation;
	if (kernel_thread_start(watch_thread, (void *)(((uintptr_t)generation << 8) | (uint8_t)other_core), &thread) != KERN_SUCCESS) {
		tee_say("tee_probe: the watching thread could not be started: NO CALL MADE\n");
		tee_why(0x11, "the watching thread could not be started");
		return;
	}
	thread_deallocate(thread);
	if (on >= 6) {
		if (kernel_thread_start(tee_srpmb_thread, (void *)(((uintptr_t)generation << 8) | (uint8_t)other_core), &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
			listens = true;
		} else {
			tee_say("tee_probe: PROTECTED STORAGE: the listening thread could not be started\n");
		}
	}
	tee_say("tee_probe: core 0 is the kernel's cpu %d; a call is watched from cpu %d, for %d s\n", core0, other_core, TEE_HANG_S);
	tee_bind_to(core0);
	if (!tee_up && tee_call("INFO", MC_FC_INFO, EXT_MCI_VERSION, 0, 0, answer, NULL) && on >= 2) {
		if (answer[1] == 0 && (answer[2] & 0xffffffffull) == STATE_NOT_INITIALIZED) {
			/* the fingerprint's own parts are the ones to open: no other is asked for first */
			if (listens) {
				tee_srpmb_give();   /* as Android: before the secure OS is started */
			}
			tee_up = start() && on >= 3 && tee_mcp_round(on < 6);
			if (!tee_up) {
				tee_lost();     /* it is started once a boot */
			}
		} else {
			tee_say("tee_probe: code %#llx, state %#llx, not (0, 0): NO INIT\n", answer[1], answer[2]);
			tee_why(0x12, "code %#llx, state %llu before it was started", answer[1], answer[2] & 0xffffffffull);
		}
	}
	if (on >= 6) {
		tee_fpt_step(FPTEST_S_OS, tee_up ? FPTEST_OK : FPTEST_FAILED);
	}
	if (tee_up) {
		if (on == 4) {
			tee_keymaster_test();
		} else if (on == 5) {
			tee_fingerprint_round();
		}
		if (on >= 6) {
			tee_android_start();
			if (tee_fpt.broken) {
				tee_fpt_step(FPTEST_S_OS, FPTEST_FAILED);
			}
		}
		if ((on == 6 || on == 9) && !tee_fpt.broken) {
			tee_fp_refused = 0;
			tee_fingerprint_reader();
			if (tee_fpt.test == FPTEST_READER) {
				(void)tee_stages_fingerprint();
			}
		}
	}
	tee_stages_end();
	tee_srpmb_tell("the test", false);
	tee_bind_to(-1);
	__atomic_store_n(&tee_finished, generation, __ATOMIC_RELEASE);
}

static void
tee_thread(void *arg, __unused wait_result_t wr)
{
	uint32_t on = (uint32_t)(uintptr_t)arg;

	if (on >= 6) {
		tee_fpt_begin(FPTEST_READER);
	}
	tee_run(on, TEE_WAIT_S, TEE_SETTLE_S);
	if (on >= 6) {
		tee_fpt_end();
	}
	tee_say("tee_probe: done (%u): the driver's reading: x1 the return code (0 ok), x2 the state (0 not initialised, 1 bad init, "
	    "2 initialised, 3 halted), x3 the extended value (MCI's version); no more calls\n", on);
	__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
}

void
hakios_exynos_tee_init(void)
{
	uint32_t on = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("tee_probe", &on, sizeof(on)) || (on < 1 || on > 6)) {
		return;
	}
	tee_say("tee_probe=%u: %s, once core 0 is the kernel's\n", on, on == 1 ? "one read-only MC_FC_INFO" : on == 2 ? "MC_FC_INFO, then the start" : on == 3 ? "the start, then one MCP round" : on == 4 ? "the start, one MCP round, keymaster's test" : on == 5 ?
	    "the start, one MCP round, the fingerprint reader's two parts opened" : "the fingerprint reader powered and prepared");
	tee_busy = 1;
	if (kernel_thread_start(tee_thread, (void *)(uintptr_t)on, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		tee_busy = 0;
		tee_say("tee_probe: the thread could not be started: NO CALL MADE\n");
	}
}
