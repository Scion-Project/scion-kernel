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
#include "hakios.exynos_tee_bio.h"
#include "hakios.fptest.h"
#include "hakios.dev_strict.h"
#include "hakios.dark.h"
extern int vsnprintf(char *, size_t, const char *, va_list) __printflike(3, 0);
extern void IOSleep(unsigned milliseconds);
extern bool ml_cpu_idle_time(int cpu_id, uint64_t *idle);
extern void *cpu_to_processor(int cpu);
extern void *thread_bind(void *processor);
extern int thread_block(void *continuation);
extern int assert_wait_timeout(void *event, int interruptible, uint32_t interval, uint32_t scale_factor);
extern int clear_wait(thread_t thread, int wait_result);
extern int thread_wakeup_prim(void *event, boolean_t one_thread, int result);
extern void *IOMallocAligned(size_t size, size_t alignment);
extern void IOFreeAligned(void *address, size_t size);
extern vfs_context_t vfs_context_kernel(void);

#define MC_FC_INIT              0xFF000001ull
#define MC_FC_INFO              0xFF000002ull
#define MC_SMC_N_YIELD          3ull
#define MC_SMC_N_SIQ            4ull
#define EXT_MCI_VERSION         0ull
#define STATE_NOT_INITIALIZED   0
#define STATE_INITIALIZED       2
#define STATE_HALT              3
#define CORE0_MPIDR             0x81000000ull
#define TEE_WAIT_S              240     /* how long the core may take to be the kernel's */
#define TEE_SETTLE_S            10      /* after it is: the boot's busy start is over */
#define FPT_WAIT_S              20      /* the same when the application asks: the phone has long started */
#define TEE_HANG_S              30      /* one call not back after this: a panic, and the watchdog */
#define TEE_POLL_S              30      /* how long the state may take */
#define TEE_YIELDS              10      /* N_YIELDs between two looks at the state, as Android's */
#define TEE_LOG_CALLS           80

#define MCI_BYTES               (32u * 1024)
#define MCI_QUEUE_ELEMENTS      64u
#define MCI_QUEUE_RX            524u
#define MCI_QUEUES_LEN          1048u
#define MCI_MCP                 1048u
#define MCI_MCP_LEN             160u
#define MCI_INIT_VALUES         (MCI_MCP + 16)
#define MCI_SESSIONS            1208u
#define MCI_SESSIONS_LEN        (256u * 112)
#define MCI_TIME                29880u
#define MCI_TIME_LEN            32u
#define IV_FLAG_TIME            (1u << 1)
#define IV_FLAG_IWP             (1u << 2)
#define SSIQ_GIC_NUMBER         EXYNOS_TEE_SSIQ_GIC_NUMBER
_Static_assert(MCI_SESSIONS == MCI_MCP + MCI_MCP_LEN && MCI_TIME == MCI_SESSIONS + MCI_SESSIONS_LEN &&
    MCI_TIME + MCI_TIME_LEN <= MCI_BYTES, "the MCI block's layout");

/* MCP (tee_probe=3) */
#define MCI_FLAGS_SCHEDULE      MCI_MCP                 /* MCP's flags: 0 idle, 1 not */
#define MCI_FLAGS_TIMEOUT       (MCI_MCP + 8)           /* ms it may be left idle, -1: any time */
#define MCI_MESSAGE             MCI_INIT_VALUES         /* a command and its answer, in place of the init values */
#define MCI_MESSAGE_LEN         (MCI_MCP_LEN - 16)
#define NQ_HEADER               12u                     /* { write count, read count, size } */
#define NQ_ELEMENT              8u                      /* { session, payload } */
#define SID_MCP                 0u
#define MCP_RESPONSE            (1u << 31)
#define MCP_OPEN_SESSION        1u
#define MCP_CLOSE_SESSION       3u
#define MCP_GET_VERSION         9u
#define MCP_MAP                 4u
#define MCP_DOWNGRADE           32u                     /* MC_MCP_RET_ERR_DOWNGRADE_NOT_AUTHORIZED */
#define WSM_L2                  2u
#define GP_LOGIN_MAGIC          0x47504131u             /* "GPA1" */
#define MCP_WAIT_S              30                      /* an answer not there after this: stop asking */
#define SCHEDULE_NSIQ_EVERY     5                       /* N_YIELDs to one N-SIQ, as Android's */
#define PTE_LEN                 4096u
#define L2_ENTRIES              256u
#define WSM_MAX                 (L2_ENTRIES * PTE_LEN)
#define PTE_RW                  (((uint64_t)1 << 54) /* XN */ | (1u << 11) /* nG, as Android's */ | (1u << 10) /* AF */ | (3u << 8) /* inner shareable */ | \
	                        (1u << 6) /* any level */ | (1u << 5) /* NS */ | (1u << 3) | (1u << 2) /* cacheable */ | 3u /* page */)
#define PTE_RO                  (PTE_RW | (1u << 7))
#define MCLF_SERVICE_DRIVER     1u
#define MCLF_SERVICE_SYSTEM     3u
#define FP_TCI_LEN              BIO_TCI_LEN             /* the reader's two parts, as Samsung's client library opens them */
#define TA_MAX                  (16u * 1024 * 1024)     /* more than any on the list below */
#define TA_TABLES               (TA_MAX / WSM_MAX)
/* The TAs this file may load: unmodified, from the phone's own firmware, nothing else. */
static const struct {
	const char *path;
	uint8_t uuid[16];
	uint32_t tci_length;
	uint32_t service;       /* the type its header must say */
	const char *what;
	uint64_t newest;        /* the first 8 bytes of its SHA-256 in G960FXXUHFVG4, the S9's newest firmware; 0: not known */
} tee_allowed[] = {
#define TA_BIO 0
	{ "/app/mcRegistry/ffffffff000000000000000000000060.tlbin",
	  { 0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x60 }, PTE_LEN, MCLF_SERVICE_SYSTEM, "the bio submodule, opened and closed", 0xb156227b17fd2b82ull },
#define TA_KEYMASTER 1
	{ "/app/mcRegistry/ffffffff00000000000000000000003e.tlbin",
	  { 0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x3e }, 16, MCLF_SERVICE_SYSTEM, "Samsung's keymaster", 0x40dbc984ecd44799ull },
#define TA_FP_DRIVER 2
	{ "/app/mcRegistry/ffffffffd0000000000000000000000e.tlbin",
	  { 0xff, 0xff, 0xff, 0xff, 0xd0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x0e }, FP_TCI_LEN, MCLF_SERVICE_DRIVER, "the fingerprint reader's secure driver", 0x75284c9752cc33ebull },
#define TA_FP 3
	{ "/app/mcRegistry/ffffffff00000000000000000000002e.tlbin",
	  { 0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x2e }, FP_TCI_LEN, MCLF_SERVICE_SYSTEM, "the fingerprint application", 0xe324be44c91f7f90ull },
#define TA_START_FIRST 4
	{ "/app/mcRegistry/FFFFFFFF000000000000000000000001.drbin",
	  { 0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x1 }, PTE_LEN, MCLF_SERVICE_DRIVER, "Android's first driver", 0x7f64cbdd78e2da8cull },
#define TA_START_CRYPTO 5
	{ "/app/mcRegistry/ffffffffd0000000000000000000000a.tlbin",
	  { 0xff, 0xff, 0xff, 0xff, 0xd0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xa }, PTE_LEN, MCLF_SERVICE_DRIVER, "Android's second driver, the crypto one", 0xa78e0c874a99d79eull },
#define TA_START_KEYMAN 6
	{ "/app/mcRegistry/ffffffffd00000000000000000000016.tlbin",
	  { 0xff, 0xff, 0xff, 0xff, 0xd0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x16 }, PTE_LEN, MCLF_SERVICE_DRIVER, "Android's third driver, the key manager's", 0xbaa9a8cd23afa8dbull },
#define TA_START_LAST 7
	{ "/app/mcRegistry/ffffffffd00000000000000000000045.drbin",
	  { 0xff, 0xff, 0xff, 0xff, 0xd0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x45 }, PTE_LEN, MCLF_SERVICE_DRIVER, "Android's last driver", 0x67f4f9dfb761cc2aull },
#define TA_GATEKEEPER 8
	{ "/app/mcRegistry/08130000000000000000000000000000.tlbin",
	  { 0x08, 0x13, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 }, GK_TCI_LEN, MCLF_SERVICE_SYSTEM, "the gatekeeper, which checks passcodes", 0x5062a6b0d27a8ebdull },
};
#define KM_BUFFER               0x9008u                 /* the helper's shared_mem_get_size */
#define KM_DER_MAX              (KM_BUFFER - 8)
#define KM_BLOB_MAX             4096u
#define KM_TEST_BLOB            "/private/var/hakios-tee-km-test.blob"
#define KM_CMD_GENERATE         2
#define KM_CMD_BEGIN            8
#define KM_CMD_UPDATE           9
#define KM_CMD_FINISH           10
#define KM_CMD_CONFIGURE        15
#define TAG_PURPOSE             0x20000001u
#define TAG_ALGORITHM           0x10000002u
#define TAG_KEY_SIZE            0x30000003u
#define TAG_DIGEST              0x20000005u
#define TAG_MIN_MAC_LENGTH      0x30000008u
#define TAG_NO_AUTH_REQUIRED    0x700001F7u
#define TAG_CREATION_DATETIME   0x600002BDu
#define TAG_OS_VERSION          0x300002C1u
#define TAG_OS_PATCHLEVEL       0x300002C2u
#define TAG_MAC_LENGTH          0x300003EBu
#define KM_ALGORITHM_HMAC       128
#define KM_DIGEST_SHA256        4
#define KM_PURPOSE_SIGN         2
/* The phone's firmware values, G960FXXUHFVG4: Android 10, July 2022 */
#define KM_OS_VERSION           100000
#define KM_OS_PATCHLEVEL        202207

static uint8_t mci[MCI_BYTES] __attribute__((aligned(16384)));
/* two sessions may be open at once (the fingerprint's driver and its application): a set of these for each */
/* three slots: a secure driver, its application, and the gatekeeper next to both */
#define TA_SLOTS                3
static uint64_t table_data[TA_SLOTS][TA_TABLES][PTE_LEN / sizeof(uint64_t)] __attribute__((aligned(4096)));
static uint64_t table_list[TA_SLOTS][PTE_LEN / sizeof(uint64_t)] __attribute__((aligned(4096)));
static uint64_t table_top[TA_SLOTS][PTE_LEN / sizeof(uint64_t)] __attribute__((aligned(4096)));
static uint64_t table_tci[TA_SLOTS][PTE_LEN / sizeof(uint64_t)] __attribute__((aligned(4096)));
static uint64_t table_in[PTE_LEN / sizeof(uint64_t)] __attribute__((aligned(4096)));
static uint64_t table_out[PTE_LEN / sizeof(uint64_t)] __attribute__((aligned(4096)));
static uint64_t table_gate[PTE_LEN / sizeof(uint64_t)] __attribute__((aligned(4096)));
static uint8_t tci[TA_SLOTS][PTE_LEN] __attribute__((aligned(4096)));
/* the start-up drivers stay open, so each keeps a control page and its table of its own: they are never used for another */
#define START_DRIVERS           (TA_START_LAST - TA_START_FIRST + 1)
static uint64_t table_start[START_DRIVERS][PTE_LEN / sizeof(uint64_t)] __attribute__((aligned(4096)));
static uint8_t tci_start[START_DRIVERS][PTE_LEN] __attribute__((aligned(4096)));
static uint8_t km_in[KM_BUFFER] __attribute__((aligned(4096)));
static uint8_t km_out[KM_BUFFER] __attribute__((aligned(4096)));

static volatile uint32_t tee_finished;           /* the last generation whose calls are over */
static volatile uint64_t call_began;            /* mach_absolute_time of the call under way, 0: none */
static const char * volatile call_name;
static uint32_t calls_logged;

static int say(const char *format, ...) __printflike(1, 2);

/* What the application is told. Written by the test's thread only, but for the marks of a start and a stop. */
static struct hakios_fptest_status fpt = { .version = FPTEST_VERSION, .size = sizeof(struct hakios_fptest_status) };
static struct hakios_finger_status finger = { .version = FINGER_VERSION, .size = sizeof(struct hakios_finger_status) };
static uint64_t fpt_touch_ends;                 /* mach_absolute_time, 0: not the time to touch */
static volatile uint32_t fpt_stop;
static uint32_t tee_busy;                       /* a test, or tee_probe, has the secure OS */
static bool tee_up;                             /* it was started in this boot, and its first round went well */
static bool tee_newest;                         /* the file read last is the newest firmware's */
static uint32_t tee_generation;                 /* of the watching thread */
/*
 * The lock screen (fp_unlock(), unlock_thread()). Its work is done by the same functions as a test's, but it says nothing: what they say is
 * kept here, and once something went wrong it stays, to be told at the end of the next test.
 */
#define UNLOCK_LOG              1536u
static struct {
	struct hakios_finger_unlock now;        /* what SpringBoard reads */
	bool started;                           /* its thread */
	bool loaded;                            /* the finger's file was looked at */
	bool busy;                              /* it has the secure OS (tee_busy) */
	bool rests;                             /* no call is under way or near: it waits for a finger */
	bool wrong;                             /* this time something failed; the log below is that time's */
	uint32_t kicked;                        /* look again */
	uint64_t lit_at;                        /* the panel began to wake */
	uint64_t broke_at;                      /* the last session that was broken rather than a finger */
	uint32_t times, failed, in_a_row, unclear;
	uint32_t ready_ms, answer_ms;           /* the last: from the start of it to a reader that looks, from a touch to its answer */
	uint32_t length;
	char log[UNLOCK_LOG];
} unlock = { .now = { .version = FINGER_UNLOCK_VERSION, .size = sizeof(struct hakios_finger_unlock) } };
static char fpt_log[FPTEST_LOG];
static uint32_t fpt_log_end;                    /* bytes ever written; the ring's place is this modulo its size */

static void
fpt_step(enum fptest_step step, enum fptest_result result)
{
	__atomic_store_n(&fpt.result[step], (uint8_t)result, __ATOMIC_RELEASE);
}

/* The secure OS did not answer, or may still have our memory: nothing more is asked of it in this boot. */
static void
tee_lost(void)
{
	if (fpt.broken == 0) {
		say("hakios: finger: the secure OS stopped answering: nothing more is asked of it in this boot\n");
	}
	fpt.broken = 1;
}

/* say() is one thread's at a time but for the watcher's last words, so the ring has no lock: a torn line is only seen */
static void
fpt_log_add(const char *line)
{
	uint32_t end = fpt_log_end;

	for (; *line != 0; line++) {
		fpt_log[end++ % FPTEST_LOG] = *line;
	}
	__atomic_store_n(&fpt_log_end, end, __ATOMIC_RELEASE);
}

static int
say(const char *format, ...)
{
	char line[256];
	va_list list;
	int length;

	va_start(list, format);
	length = vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	if (unlock.busy) {
		/* the newest: the older half goes when it is full */
		if (length >= 0 && unlock.length + (uint32_t)length >= UNLOCK_LOG && length < UNLOCK_LOG / 2) {
			memmove(unlock.log, unlock.log + UNLOCK_LOG / 2, unlock.length - MIN(unlock.length, UNLOCK_LOG / 2));
			unlock.length -= MIN(unlock.length, UNLOCK_LOG / 2);
		}
		unlock.length += strlcpy(unlock.log + unlock.length, line, UNLOCK_LOG - unlock.length);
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
static void why(uint32_t code, const char *format, ...) __printflike(2, 3);
static void
why(uint32_t code, const char *format, ...)
{
	va_list list;

	if (fpt.code != 0) {
		return;
	}
	va_start(list, format);
	(void)vsnprintf(fpt.text, sizeof(fpt.text), format, list);
	va_end(list);
	fpt.code = code;
	say("tee_probe: the reason, %#x: %s\n", code, fpt.text);
}

static inline void
put32(uint32_t offset, uint32_t value)
{
	*(volatile uint32_t *)(void *)(mci + offset) = value;
}

static inline uint32_t
get32(uint32_t offset)
{
	return *(volatile uint32_t *)(void *)(mci + offset);
}

static inline void
put64(uint32_t offset, uint64_t value)
{
	*(volatile uint64_t *)(void *)(mci + offset) = value;
}

static void
bind_to(int cpu)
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
			bind_to(cpu);
			mpidr = __builtin_arm_rsr64("MPIDR_EL1");
			bind_to(-1);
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
static bool
call(const char *name, uint64_t a0, uint64_t a1, uint64_t a2, uint64_t a3, uint64_t answer[4], uint64_t last[4])
{
	uint64_t mpidr = __builtin_arm_rsr64("MPIDR_EL1"), began, took, ns;
	boolean_t enabled;

	if (mpidr != CORE0_MPIDR) {
		say("tee_probe: %s: MPIDR reads %#llx, not %#llx: NO CALL MADE\n", name, mpidr, CORE0_MPIDR);
		why(0x13, "it ran on the wrong processor core (%#llx)", mpidr);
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
	if (calls_logged < TEE_LOG_CALLS || last == NULL || memcmp(answer + 1, last + 1, 3 * sizeof(uint64_t)) != 0) {
		calls_logged++;
		say("tee_probe: %s(x1=%#llx x2=%#llx x3=%#llx): %llu us: x0=%#llx x1=%#llx x2=%#llx x3=%#llx\n", name, a1, a2, a3,
		    ns / 1000, answer[0], answer[1], answer[2], answer[3]);
	}
	if (last != NULL) {
		memcpy(last, answer, 4 * sizeof(uint64_t));
	}
	return true;
}

#include "hakios.exynos_srpmb.h"

/* On the watching thread's core: core 0 may be inside the secure OS, waiting for the very answer. */
static void
srpmb_thread(void *arg, __unused wait_result_t wr)
{
	uint32_t generation = (uint32_t)((uintptr_t)arg >> 8);

	bind_to((int)((uintptr_t)arg & 0xff));
	while (__atomic_load_n(&tee_finished, __ATOMIC_ACQUIRE) < generation) {
		if (!__atomic_load_n(&srpmb.given, __ATOMIC_ACQUIRE) || !srpmb_look()) {
			IOSleep(unlock.rests ? 50 : 1);
		}
	}
}

static void
watch_thread(void *arg, __unused wait_result_t wr)
{
	uint32_t generation = (uint32_t)((uintptr_t)arg >> 8);
	uint64_t limit, began;

	nanoseconds_to_absolutetime((uint64_t)TEE_HANG_S * NSEC_PER_SEC, &limit);
	bind_to((int)((uintptr_t)arg & 0xff));
	while (__atomic_load_n(&tee_finished, __ATOMIC_ACQUIRE) < generation) {
		began = __atomic_load_n(&call_began, __ATOMIC_ACQUIRE);
		if (began != 0 && mach_absolute_time() - began > limit) {
			say("tee_probe: %s has not come back after %d s: the core is gone; a panic, then the watchdog\n", call_name, TEE_HANG_S);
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
		if (!call("INFO, extended", MC_FC_INFO, ids[i], 0, 0, answer, NULL)) {
			return;
		}
	}
}

/* Starts the secure OS from state 0, on core 0: the block, INIT, the init values, an N-SIQ, then polls the state. */
static bool
start(void)
{
	uint64_t base = kvtophys((vm_offset_t)mci), answer[4], last_info[4] = { 0 }, last_yield[4] = { 0 };
	uint64_t deadline, span, yields = 0, looks = 0;
	bool initialised = false;
	clock_sec_t seconds;
	clock_nsec_t nanos;

	for (uint32_t offset = 16384; offset < MCI_BYTES; offset += 16384) {
		if (kvtophys((vm_offset_t)mci + offset) != base + offset) {
			say("tee_probe: the block is not contiguous at +%u (%#llx from %#llx): NO INIT\n", offset,
			    kvtophys((vm_offset_t)mci + offset), base);
			why(0x20, "the shared memory is not in one piece");
			return false;
		}
	}
	if (base == 0 || (base & 0x3fff) != 0 || (base >> 48) != 0) {
		say("tee_probe: the block at %#llx will not do: NO INIT\n", base);
		why(0x21, "the shared memory is at the wrong address");
		return false;
	}
	put32(8, MCI_QUEUE_ELEMENTS);
	put32(MCI_QUEUE_RX + 8, MCI_QUEUE_ELEMENTS);
	clock_get_calendar_nanotime(&seconds, &nanos);
	put64(MCI_TIME, (uint64_t)seconds);
	put64(MCI_TIME + 8, (uint64_t)nanos);
	__asm__ volatile ("dsb sy" ::: "memory");
	say("tee_probe: the block at %#llx, %u bytes, kernel %p\n", base, MCI_BYTES, mci);

	if (!call("INIT", MC_FC_INIT, base & 0xffffffffull, ((base >> 32) << 16) | MCI_QUEUES_LEN,
	    ((uint64_t)MCI_MCP << 16) | MCI_MCP_LEN, answer, NULL)) {
		return false;
	}
	if (answer[1] != 0) {
		say("tee_probe: INIT returned code %#llx: stopping\n", answer[1]);
		why(0x22, "INIT returned %#llx", answer[1]);
		return false;
	}
	say("tee_probe: INIT's flags %#llx: %s\n", answer[2], (answer[2] & 1) != 0 ? "64-bit tables, as this file makes them" :
	    "it does NOT say 64-bit tables, the only ones this file makes");
	put32(MCI_INIT_VALUES, IV_FLAG_TIME | IV_FLAG_IWP);
	put32(MCI_INIT_VALUES + 4, SSIQ_GIC_NUMBER);
	put32(MCI_INIT_VALUES + 8, MCI_TIME);
	put32(MCI_INIT_VALUES + 12, MCI_TIME_LEN);
	put32(MCI_INIT_VALUES + 16, MCI_SESSIONS);
	put32(MCI_INIT_VALUES + 20, MCI_SESSIONS_LEN);
	__asm__ volatile ("dsb sy" ::: "memory");

	if (!call("N_SIQ", MC_SMC_N_SIQ, 0, 0, 0, answer, NULL)) {
		return false;
	}
	if (answer[1] != 0) {
		say("tee_probe: N_SIQ returned code %#llx: stopping\n", answer[1]);
		why(0x23, "the first N-SIQ returned %#llx", answer[1]);
		return false;
	}

	nanoseconds_to_absolutetime((uint64_t)TEE_POLL_S * NSEC_PER_SEC, &span);
	deadline = mach_absolute_time() + span;
	for (;;) {
		uint64_t state;

		if (!call("INFO", MC_FC_INFO, EXT_MCI_VERSION, 0, 0, answer, last_info)) {
			return false;
		}
		looks++;
		state = answer[2] & 0xffffffffull;
		if (answer[1] != 0) {
			say("tee_probe: INFO returned code %#llx: stopping\n", answer[1]);
			why(0x24, "INFO returned %#llx after INIT", answer[1]);
			break;
		}
		if (state == STATE_INITIALIZED) {
			say("tee_probe: state 2 (initialised) after %llu looks and %llu yields; MCI %#llx\n", looks, yields, answer[3]);
			initialised = true;
			break;
		}
		if (state != STATE_NOT_INITIALIZED) {
			say("tee_probe: state %llu after %llu looks and %llu yields\n", state, looks, yields);
			why(0x25, "state %llu after INIT (1: refused, 3: halted)", state);
			if (state == STATE_HALT) {
				halted();
			}
			break;
		}
		if (mach_absolute_time() > deadline) {
			say("tee_probe: still state 0 after %d s, %llu looks and %llu yields: stopping\n", TEE_POLL_S, looks, yields);
			why(0x26, "still not started after %d s", TEE_POLL_S);
			break;
		}
		for (int i = 0; i < TEE_YIELDS; i++) {
			if (!call("N_YIELD", MC_SMC_N_YIELD, 0, 0, 0, answer, last_yield)) {
				return false;
			}
			yields++;
			if (answer[1] != 0) {
				say("tee_probe: N_YIELD returned code %#llx: stopping\n", answer[1]);
				why(0x27, "N_YIELD returned %#llx", answer[1]);
				goto out;
			}
		}
		IOSleep(1);
	}
out:
	__asm__ volatile ("dsb sy" ::: "memory");
	say("tee_probe: the block now: to it write %u read %u size %u; from it write %u read %u size %u; MCP flags %#x %#x %d %#x; "
	    "message %#x %#x %#x %#x %#x %#x\n", get32(0), get32(4), get32(8), get32(MCI_QUEUE_RX), get32(MCI_QUEUE_RX + 4),
	    get32(MCI_QUEUE_RX + 8), get32(MCI_MCP), get32(MCI_MCP + 4), (int)get32(MCI_MCP + 8), get32(MCI_MCP + 12),
	    get32(MCI_INIT_VALUES), get32(MCI_INIT_VALUES + 4), get32(MCI_INIT_VALUES + 8), get32(MCI_INIT_VALUES + 12),
	    get32(MCI_INIT_VALUES + 16), get32(MCI_INIT_VALUES + 20));
	return initialised;
}

static void
time_now(void)
{
	clock_sec_t seconds;
	clock_nsec_t nanos;
	uint64_t ns;

	clock_get_calendar_nanotime(&seconds, &nanos);
	put64(MCI_TIME, (uint64_t)seconds);
	put64(MCI_TIME + 8, (uint64_t)nanos);
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	put64(MCI_TIME + 16, ns / NSEC_PER_SEC);
	put64(MCI_TIME + 24, ns % NSEC_PER_SEC);
}

/* The secure OS gets time until a notification for `session` has come back: its payload in *payload. False: none came. */
static bool
wait_notification(uint32_t session, uint32_t *payload)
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
		while (get32(MCI_QUEUE_RX) != get32(MCI_QUEUE_RX + 4)) {
			uint32_t read = get32(MCI_QUEUE_RX + 4);
			uint32_t at = MCI_QUEUE_RX + NQ_HEADER + (read % MCI_QUEUE_ELEMENTS) * NQ_ELEMENT;
			uint32_t from = get32(at), value = get32(at + 4);

			__asm__ volatile ("dmb sy" ::: "memory");
			put32(MCI_QUEUE_RX + 4, read + 1);
			__asm__ volatile ("dsb sy" ::: "memory");
			if (from == SID_MCP || from != session || value != 0) {         /* an application's plain answer is told by who asked */
				say("tee_probe: notification from session %#x, payload %#x\n", from, value);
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
			say("tee_probe: no notification for session %#x after %d s, %u calls\n", session, MCP_WAIT_S, calls);
			return false;
		}
		time_now();
		idle = get32(MCI_FLAGS_SCHEDULE) == 0;
		put32(MCI_FLAGS_TIMEOUT, ~0u);          /* as Android's before each scheduling call: the secure OS writes its own */
		yield = !idle && slice-- > 0;
		if (idle) {
			IOSleep(1);
		}
		if (yield) {
			if (!call("N_YIELD", MC_SMC_N_YIELD, 0, 0, 0, answer, last_yield)) {
				return false;
			}
		} else {
			slice = SCHEDULE_NSIQ_EVERY;
			if (!call("N_SIQ", MC_SMC_N_SIQ, 0, 0, 0, answer, last_siq)) {
				return false;
			}
		}
		calls++;
		if (answer[1] != 0) {
			say("tee_probe: the secure OS's scheduling call returned code %#llx: stopping\n", answer[1]);
			return false;
		}
	}
}

/* Queue a notification to the secure OS, as Android's: the element, a barrier, the counter. */
static bool
notify(uint32_t session, uint32_t payload)
{
	uint32_t write = get32(0);
	uint32_t at = NQ_HEADER + (write % MCI_QUEUE_ELEMENTS) * NQ_ELEMENT;

	if (write - get32(4) >= MCI_QUEUE_ELEMENTS) {
		say("tee_probe: the queue to the secure OS is full\n");
		return false;
	}
	put32(at, session);
	put32(at + 4, payload);
	__asm__ volatile ("dmb sy" ::: "memory");
	put32(0, write + 1);
	__asm__ volatile ("dsb sy" ::: "memory");
	return true;
}

/* A command is at MCI_MESSAGE. The answer's result in *result. False: nothing usable came back. */
static bool
mcp_command(const char *name, uint32_t id, uint32_t *result)
{
	uint64_t answer[4];
	uint32_t payload = 0;

	put32(MCI_MESSAGE, id);
	if (!notify(SID_MCP, 0) || !call(name, MC_SMC_N_SIQ, 0, 0, 0, answer, NULL) || answer[1] != 0 ||
	    !wait_notification(SID_MCP, &payload)) {
		say("tee_probe: %s: no answer\n", name);
		tee_lost();
		return false;
	}
	if (get32(MCI_MESSAGE) != (id | MCP_RESPONSE)) {
		say("tee_probe: %s: the answer's id is %#x, not %#x\n", name, get32(MCI_MESSAGE), id | MCP_RESPONSE);
		tee_lost();
		return false;
	}
	*result = get32(MCI_MESSAGE + 4);
	say("tee_probe: %s: MCP result %u\n", name, *result);
	return true;
}

static void
message_clear(void)
{
	for (uint32_t i = 0; i < MCI_MESSAGE_LEN; i += 4) {
		put32(MCI_MESSAGE + i, 0);
	}
}

/* One table for a buffer in wired kernel memory; its physical address, 0 if it will not do. */
static uint64_t
wsm_table(uint64_t *table, const void *buffer, uint32_t length, uint64_t flags)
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
		say("tee_probe: %s is not on the phone's VENDOR partition (or is larger than %u): no load\n", tee_allowed[which].path, TA_MAX);
		return false;
	}
	/* an MCLF header: "MCLF", version, flags, memory type, service type, instances, uuid */
	if (size < 0x4c || memcmp(data, "MCLF", 4) != 0 || memcmp(data + 0x18, tee_allowed[which].uuid, 16) != 0 ||
	    *(const uint32_t *)(const void *)(data + 0x10) != tee_allowed[which].service) {
		say("tee_probe: %s: its header is not what the list says: no load\n", tee_allowed[which].path);
		return false;
	}
	*copy = IOMallocAligned((size_t)size, PTE_LEN);
	if (*copy == NULL) {
		say("tee_probe: no memory for %llu bytes of TA\n", size);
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
		say("tee_probe: %s: SHA-256 %016llx..: %s\n", tee_allowed[which].path, head, tee_newest ? "the same file as in G960FXXUHFVG4" :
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
				say("tee_probe: VENDOR: %.*s\n", (int)MIN(end - at, 160), (const char *)data + at);
			}
		}
		at = end + 1;
	}
}

/* Open a session to a TA of the list. *ta, *ta_length: its copy, for session_close. 0: no session. */
static uint32_t
session_open(unsigned int which, unsigned int slot, uint8_t **ta, uint32_t *ta_length)
{
	uint32_t result = 0, session, type = 0;
	bool starts = which >= TA_START_FIRST && which <= TA_START_LAST;
	uint8_t *control = starts ? tci_start[which - TA_START_FIRST] : tci[slot];
	uint64_t *control_table = starts ? table_start[which - TA_START_FIRST] : table_tci[slot];
	uint64_t ta_table, tci_table;

	if (!ta_read(which, ta, ta_length)) {
		return 0;
	}
	ta_table = ta_tables(slot, *ta, *ta_length, &type);
	bzero(control, PTE_LEN);
	tci_table = wsm_table(control_table, control, tee_allowed[which].tci_length, PTE_RW);
	if (ta_table == 0 || tci_table == 0) {
		say("tee_probe: the buffers' tables will not do (%#llx, %#llx): no load\n", ta_table, tci_table);
		IOFreeAligned(*ta, *ta_length);
		return 0;
	}
	vendor_version();
	say("tee_probe: %s, %u bytes, version word %#x, service version %#x, flags %#x, %s\n", tee_allowed[which].path, *ta_length,
	    *(const uint32_t *)(const void *)(*ta + 4), *(const uint32_t *)(const void *)(*ta + 0x48),
	    *(const uint32_t *)(const void *)(*ta + 8), tee_allowed[which].what);
	message_clear();
	/* { id, uuid 4..19, -, tci's table 24, data's table 32, tci's offset 40, length 44, type 48, data's type 52, offset 56, length 60, login 64.., -  } */
	for (uint32_t i = 0; i < 16; i += 4) {
		put32(MCI_MESSAGE + 4 + i, *(const uint32_t *)(const void *)(*ta + 0x18 + i));
	}
	put64(MCI_MESSAGE + 24, tci_table);
	put64(MCI_MESSAGE + 32, ta_table);
	put32(MCI_MESSAGE + 44, tee_allowed[which].tci_length);
	put32(MCI_MESSAGE + 48, WSM_L2);
	put32(MCI_MESSAGE + 52, type);
	put32(MCI_MESSAGE + 60, *ta_length);
	put32(MCI_MESSAGE + 64, GP_LOGIN_MAGIC);
	if (!mcp_command("OPEN_SESSION", MCP_OPEN_SESSION, &result)) {
		/* the secure OS may hold the buffers now: they are not freed; the run ends in a restart */
		return 0;
	}
	session = get32(MCI_MESSAGE + 8);
	say("tee_probe: OPEN_SESSION: result %u, session %#x\n", result, session);
	if (result != 0 || session == 0) {
		if (result == MCP_DOWNGRADE) {
			why(result, !tee_newest ? "the phone's file is older than its secure software allows" : srpmb_why());
		} else {
			why(result, "the secure software refused the phone's file, result %u", result);
		}
		IOFreeAligned(*ta, *ta_length);
		return 0;
	}
	return session;
}

/* True: closed, and the TA's copy freed. */
static bool
session_close(uint32_t session, uint8_t *ta, uint32_t ta_length)
{
	uint32_t result = 0;

	for (int tries = 0; tries < 10; tries++) {
		message_clear();
		put32(MCI_MESSAGE + 4, session);
		if (!mcp_command("CLOSE_SESSION", MCP_CLOSE_SESSION, &result)) {
			return false;
		}
		if (result != 28) {     /* MC_MCP_RET_ERR_CLOSE_TASK_FAILED: try again */
			break;
		}
		IOSleep(10);
	}
	say("tee_probe: CLOSE_SESSION: result %u\n", result);
	if (result != 0) {
		tee_lost();             /* its memory is still the secure OS's, and the tables are used again by the next test */
		return false;
	}
	IOFreeAligned(ta, ta_length);
	return true;
}

/* Runs with the secure OS initialised, on core 0: GET_VERSION, then, if asked, one TA opened and closed. */
static bool
mcp_round(bool with_ta)
{
	uint8_t *ta = NULL;
	uint32_t ta_length = 0, result = 0, session, payload;
	char product[65];

	time_now();
	message_clear();
	if (!mcp_command("GET_VERSION", MCP_GET_VERSION, &result)) {
		why(0x30, "it started, then gave no answer to the first command");
		return false;
	}
	for (uint32_t i = 0; i < 64; i++) {
		product[i] = (char)mci[MCI_MESSAGE + 8 + i];
	}
	product[64] = 0;
	say("tee_probe: product \"%s\", MCI %#x\n", product, get32(MCI_MESSAGE + 8 + 64));
	if (result != 0) {
		why(0x31, "it started, then refused the first command (%u)", result);
		return false;
	}
	if (!with_ta) {
		return true;
	}
	session = session_open(TA_BIO, 0, &ta, &ta_length);
	if (session == 0) {
		return false;
	}
	/* no command to it: time for it to start, and anything it says (a TA's exit comes as a payload) */
	if (wait_notification(session, &payload)) {
		say("tee_probe: the TA's session said %#x\n", payload);
	}
	session_close(session, ta, ta_length);
	return true;
}

struct der {
	uint8_t *p;
	uint32_t n;
	bool bad;
};

static void
der_raw(struct der *d, const void *data, uint32_t length)
{
	if (d->bad || length > KM_DER_MAX - d->n) {
		d->bad = true;
		return;
	}
	memmove(d->p + d->n, data, length);
	d->n += length;
}

/* What has been written since `start` becomes the contents of a `tag`. */
static void
der_wrap(struct der *d, uint32_t start, uint8_t tag)
{
	uint8_t header[5];
	uint32_t length = d->n - start, h = 0;

	if (d->bad) {
		return;
	}
	header[h++] = tag;
	if (length < 0x80) {
		header[h++] = (uint8_t)length;
	} else if (length < 0x100) {
		header[h++] = 0x81;
		header[h++] = (uint8_t)length;
	} else {
		header[h++] = 0x82;
		header[h++] = (uint8_t)(length >> 8);
		header[h++] = (uint8_t)length;
	}
	if (h > KM_DER_MAX - d->n) {
		d->bad = true;
		return;
	}
	memmove(d->p + start + h, d->p + start, length);
	memcpy(d->p + start, header, h);
	d->n += h;
}

static void
der_integer(struct der *d, uint64_t value)
{
	uint8_t bytes[9];
	int first = 0;

	bytes[0] = 0;
	for (int i = 0; i < 8; i++) {
		bytes[8 - i] = (uint8_t)(value >> (8 * i));
	}
	while (first < 8 && bytes[first] == 0 && (bytes[first + 1] & 0x80) == 0) {
		first++;
	}
	uint32_t start = d->n;
	der_raw(d, bytes + first, (uint32_t)(9 - first));
	der_wrap(d, start, 0x02);
}

static void
der_explicit_integer(struct der *d, uint8_t number, uint64_t value)
{
	uint32_t start = d->n;

	der_integer(d, value);
	der_wrap(d, start, 0xA0 | number);
}

static void
der_explicit_octets(struct der *d, uint8_t number, const uint8_t *data, uint32_t length)
{
	uint32_t start = d->n, inner;

	inner = d->n;
	der_raw(d, data, length);
	der_wrap(d, inner, 0x04);
	der_wrap(d, start, 0xA0 | number);
}

static void
der_param(struct der *d, uint32_t tag, uint64_t value)
{
	uint32_t start = d->n;

	der_integer(d, tag);
	der_explicit_integer(d, 0, value);
	der_wrap(d, start, 0x30);
}

#include "hakios.exynos_tee_der.h"

struct km_answer {
	int64_t err;
	bool has_long0;
	uint64_t long0;
	const uint8_t *bin0;
	uint32_t bin0_length;
	const uint8_t *bin1;
	uint32_t bin1_length;
};

/* Parses the answer by context tag. Log lines in field [5] are printed. */
static bool
km_parse(uint32_t length, struct km_answer *a)
{
	const uint8_t *base = km_out + 8;
	uint32_t at = 0, seq, seq_length, end, i = 0;
	uint8_t tag;

	bzero(a, sizeof(*a));
	a->err = -1000;
	if (!der_next(base, length, &at, &tag, &seq, &seq_length) || tag != 0x30) {
		say("tee_probe: keymaster: the answer is not a SEQUENCE\n");
		return false;
	}
	at = seq;
	end = seq + seq_length;
	while (at < end) {
		uint32_t c, l, inner, c2, l2;
		uint8_t t2;

		if (!der_next(base, end, &at, &tag, &c, &l)) {
			say("tee_probe: keymaster: the answer stops at %u of %u\n", at, end);
			return false;
		}
		if (tag == 0x02) {
			if (i == 3) {
				a->err = der_read_integer(base, c, l);
			}
			i++;
			continue;
		}
		if (tag == 0x85 || tag == 0xA5) {
			/* the log: octet strings */
			inner = c;
			while (inner < c + l && der_next(base, c + l, &inner, &t2, &c2, &l2)) {
				if (t2 == 0x04) {
					say("tee_probe: keymaster's log: %.*s\n", (int)MIN(l2, 200u), (const char *)base + c2);
				}
			}
			continue;
		}
		inner = c;
		if (!der_next(base, c + l, &inner, &t2, &c2, &l2)) {
			continue;
		}
		if (tag == 0xA1 && t2 == 0x02) {
			a->has_long0 = true;
			a->long0 = (uint64_t)der_read_integer(base, c2, l2);
		} else if (tag == 0xA2 && t2 == 0x04) {
			a->bin0 = base + c2;
			a->bin0_length = l2;
		} else if (tag == 0xA3 && t2 == 0x04) {
			a->bin1 = base + c2;
			a->bin1_length = l2;
		}
	}
	return true;
}

/* One request: the DER is in km_in + 8, its length d->n. False: no answer at all. a->err: the TA's answer. */
static bool
km_call(uint32_t session, const char *name, const struct der *d, struct km_answer *a)
{
	uint64_t answer[4], out_length;
	uint32_t payload = 0;

	if (d->bad) {
		say("tee_probe: keymaster %s: the request does not fit\n", name);
		return false;
	}
	*(volatile uint64_t *)(void *)km_in = d->n;
	*(volatile uint64_t *)(void *)km_out = 0;
	time_now();
	__asm__ volatile ("dsb sy" ::: "memory");
	if (!notify(session, 0) || !call(name, MC_SMC_N_SIQ, 0, 0, 0, answer, NULL) || answer[1] != 0 ||
	    !wait_notification(session, &payload)) {
		say("tee_probe: keymaster %s: no answer\n", name);
		return false;
	}
	if (payload != 0) {
		say("tee_probe: keymaster %s: the TA has exited, code %#x\n", name, payload);
		return false;
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	out_length = *(volatile uint64_t *)(void *)km_out;
	if (out_length == 0 || out_length > KM_DER_MAX) {
		say("tee_probe: keymaster %s: the answer's length is %llu\n", name, out_length);
		return false;
	}
	if (!km_parse((uint32_t)out_length, a)) {
		return false;
	}
	say("tee_probe: keymaster %s: err %lld, %llu bytes back; long0 %s, bin0 %u bytes, bin1 %u bytes\n", name, a->err, out_length,
	    a->has_long0 ? "yes" : "no", a->bin0_length, a->bin1_length);
	return true;
}

static uint32_t
km_request(struct der *d, uint32_t cmd)
{
	d->p = km_in + 8;
	d->n = 0;
	d->bad = false;
	der_integer(d, 2);
	der_integer(d, 20);
	der_integer(d, cmd);
	der_integer(d, 1);
	return 0;
}

static void
km_finish_request(struct der *d, uint32_t start)
{
	der_wrap(d, start, 0x30);
}

static bool
km_map(uint32_t session, uint8_t *buffer, uint64_t *table, uint32_t *secure)
{
	uint32_t result = 0;
	uint64_t pa = wsm_table(table, buffer, KM_BUFFER, PTE_RW);

	if (pa == 0) {
		say("tee_probe: keymaster's buffer's table will not do\n");
		return false;
	}
	message_clear();
	/* { id, session 4, type 8, offset 12, table 16, length 24 } */
	put32(MCI_MESSAGE + 4, session);
	put32(MCI_MESSAGE + 8, WSM_L2);
	put64(MCI_MESSAGE + 16, pa);
	put32(MCI_MESSAGE + 24, KM_BUFFER);
	if (!mcp_command("MAP", MCP_MAP, &result) || result != 0) {
		return false;
	}
	*secure = get32(MCI_MESSAGE + 8);
	say("tee_probe: keymaster's buffer mapped at secure %#x\n", *secure);
	return true;
}

static int
blob_file(const char *path, enum uio_rw rw, uint8_t *blob, uint32_t max, uint32_t *length)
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

/* One HMAC of the fixed test value under the blob; the 32 bytes logged. */
static bool
km_hmac(uint32_t session, const uint8_t *blob, uint32_t blob_length, uint8_t mac[32])
{
	static const uint8_t test_value[32] = "HakiOS TEE keymaster test value";
	struct der d;
	struct km_answer a;
	uint32_t start, mark, inner;
	uint64_t handle;

	start = km_request(&d, KM_CMD_BEGIN);
	der_explicit_integer(&d, 0, KM_PURPOSE_SIGN);
	der_explicit_octets(&d, 4, blob, blob_length);
	mark = d.n;
	inner = d.n;
	der_param(&d, TAG_DIGEST, KM_DIGEST_SHA256);
	der_param(&d, TAG_MAC_LENGTH, 256);
	der_wrap(&d, inner, 0x31);
	der_wrap(&d, mark, 0xA8);
	km_finish_request(&d, start);
	if (!km_call(session, "begin", &d, &a) || a.err != 0 || !a.has_long0) {
		return false;
	}
	handle = a.long0;

	start = km_request(&d, KM_CMD_UPDATE);
	der_explicit_integer(&d, 1, handle);
	der_explicit_octets(&d, 2, test_value, sizeof(test_value));
	km_finish_request(&d, start);
	if (!km_call(session, "update", &d, &a) || a.err != 0) {
		return false;
	}

	start = km_request(&d, KM_CMD_FINISH);
	der_explicit_integer(&d, 1, handle);
	km_finish_request(&d, start);
	if (!km_call(session, "finish", &d, &a) || a.err != 0) {
		return false;
	}
	if (a.bin0_length == 32) {
		memcpy(mac, a.bin0, 32);
	} else if (a.bin1_length == 32) {
		memcpy(mac, a.bin1, 32);
	} else {
		say("tee_probe: keymaster's finish: no 32 bytes back\n");
		return false;
	}
	return true;
}

/* Runs with the secure OS initialised, on core 0. */
static void
keymaster_test(void)
{
	static uint8_t blob[KM_BLOB_MAX];
	struct der d;
	struct km_answer a;
	uint8_t *ta = NULL;
	uint32_t ta_length = 0, session, in_secure = 0, out_secure = 0, start, mark, inner, blob_length = 0;
	uint8_t first[32], second[32];
	int error;

	session = session_open(TA_KEYMASTER, 0, &ta, &ta_length);
	if (session == 0) {
		return;
	}
	if (!km_map(session, km_in, table_in, &in_secure) || !km_map(session, km_out, table_out, &out_secure)) {
		goto close;
	}
	bzero(tci[0], 16);
	((volatile uint32_t *)(void *)tci[0])[0] = in_secure;
	((volatile uint32_t *)(void *)tci[0])[1] = out_secure;

	start = km_request(&d, KM_CMD_CONFIGURE);
	mark = d.n;
	inner = d.n;
	der_param(&d, TAG_OS_VERSION, KM_OS_VERSION);
	der_param(&d, TAG_OS_PATCHLEVEL, KM_OS_PATCHLEVEL);
	der_wrap(&d, inner, 0x31);
	der_wrap(&d, mark, 0xA8);
	km_finish_request(&d, start);
	if (!km_call(session, "configure", &d, &a)) {
		goto close;
	}

	error = blob_file(KM_TEST_BLOB, UIO_READ, blob, KM_BLOB_MAX, &blob_length);
	if (error == 0 && blob_length != 0) {
		say("tee_probe: keymaster: reusing %s, %u bytes, from an earlier boot\n", KM_TEST_BLOB, blob_length);
	} else {
		clock_sec_t seconds;
		clock_nsec_t nanos;

		say("tee_probe: keymaster: no blob on /private/var (%d): generating one\n", error);
		clock_get_calendar_nanotime(&seconds, &nanos);
		start = km_request(&d, KM_CMD_GENERATE);
		mark = d.n;
		inner = d.n;
		der_param(&d, TAG_ALGORITHM, KM_ALGORITHM_HMAC);
		der_param(&d, TAG_KEY_SIZE, 256);
		der_param(&d, TAG_PURPOSE, KM_PURPOSE_SIGN);
		der_param(&d, TAG_DIGEST, KM_DIGEST_SHA256);
		der_param(&d, TAG_MIN_MAC_LENGTH, 256);
		der_param(&d, TAG_NO_AUTH_REQUIRED, 1);
		der_param(&d, TAG_CREATION_DATETIME, (uint64_t)seconds * 1000);
		der_wrap(&d, inner, 0x31);
		der_wrap(&d, mark, 0xA8);
		km_finish_request(&d, start);
		if (!km_call(session, "generate", &d, &a) || a.err != 0) {
			goto close;
		}
		{
			const uint8_t *out = a.bin1_length != 0 ? a.bin1 : a.bin0;
			uint32_t out_length = a.bin1_length != 0 ? a.bin1_length : a.bin0_length;

			if (out == NULL || out_length == 0 || out_length > KM_BLOB_MAX) {
				say("tee_probe: keymaster's generate: no blob back (%u bytes)\n", out_length);
				goto close;
			}
			memcpy(blob, out, out_length);
			blob_length = out_length;
		}
		error = blob_file(KM_TEST_BLOB, UIO_WRITE, blob, KM_BLOB_MAX, &blob_length);
		say("tee_probe: keymaster: a blob of %u bytes, written to %s: %d\n", blob_length, KM_TEST_BLOB, error);
	}
	if (!km_hmac(session, blob, blob_length, first) || !km_hmac(session, blob, blob_length, second)) {
		goto close;
	}
	say("tee_probe: keymaster's HMAC of the test value: %016llx%016llx%016llx%016llx (again: %s)\n",
	    OSSwapBigToHostInt64(*(uint64_t *)(void *)first), OSSwapBigToHostInt64(*(uint64_t *)(void *)(first + 8)),
	    OSSwapBigToHostInt64(*(uint64_t *)(void *)(first + 16)), OSSwapBigToHostInt64(*(uint64_t *)(void *)(first + 24)),
	    memcmp(first, second, 32) == 0 ? "the same" : "DIFFERENT");
close:
	session_close(session, ta, ta_length);
}

/* Runs with the secure OS initialised, on core 0: the fingerprint reader's driver and application, opened and closed. */
static void
fingerprint_round(void)
{
	uint8_t *driver = NULL, *ta = NULL;
	uint32_t driver_length = 0, ta_length = 0, payload, driver_session, session;
	bool said;

	driver_session = session_open(TA_FP_DRIVER, 0, &driver, &driver_length);
	if (driver_session == 0) {
		say("tee_probe: FINGERPRINT: its secure driver was NOT opened: the reader cannot be used this way as it is\n");
		return;
	}
	session = session_open(TA_FP, 1, &ta, &ta_length);
	if (session == 0) {
		say("tee_probe: FINGERPRINT: the driver opened, its application did NOT: the result above says why\n");
	} else {
		/* no command: only time to start, and whether it gives up by itself (an exit comes as a notification) */
		said = wait_notification(session, &payload);
		if (said) {
			say("tee_probe: FINGERPRINT: the application opened and then said %#x (an exit code) without being asked\n", payload);
		} else {
			say("tee_probe: FINGERPRINT: THE DRIVER AND THE APPLICATION BOTH RUN\n");
		}
		session_close(session, ta, ta_length);
	}
	session_close(driver_session, driver, driver_length);
}

/*
 * tee_probe=6: the reader's power, clocks and interrupt pin. Everything found is put back by fp_power(false).
 */
#define FP_ALIVE_PA             EXYNOS_GPIO_ALIVE_PA
#define FP_GPA1                 0x040u          /* CON, +4 DAT, +8 PUD, +0xc DRV */
#define FP_GPA1_EINT_CON        0x704u          /* four bits a pin, 2 a falling edge */
#define FP_GPA1_EINT_PEND       0xA04u          /* a bit a pin, cleared by writing it */
#define FP_IRQ_PIN              3u
#define FP_CMGP_GPIO_PA         0x14220000UL
#define FP_GPM43                0x260u          /* pin 0: the supply */
#define FP_RESET_BIT            6u              /* PCAL6524, port 0 */
#define FP_CMU_PA               EXYNOS_CMU_PERIC0_PA
#define FP_CMU_DIV              0x1804u
#define FP_CMU_DIV_BUSY         (1u << 16)
#define FP_CMU_DIV_MASK         0x7fu
#define FP_CMU_DIV_RATIO        7u              /* 400 MHz / 8 = 50 MHz */
#define FP_CMU_DIV_SLOW         24u             /* 400 MHz / 25 = 16 MHz */
#define FP_CMU_QCH              0x3020u
#define FP_CMU_GATE             ((1u << 20) | (1u << 21))       /* by hand, on */
#define MC_FC_FP_CS_SET         0x83000027ull
#define FP_ROUNDS               300u            /* of one command, at most */
#define FP_COMMAND_S            90u             /* and in all */
#define FP_DO_S                 20u             /* identify do, to its next stop */
#define FP_LOOK_ROUNDS          20u
#define FP_SAME_ROUNDS          40u             /* identify do with the same "go on" again and again: it goes nowhere */
#define FP_LIFT_S               8u              /* a finger that stays on the reader */
#define FP_LIFT_ASK_MS          200u            /* it is asked this often: nothing says that a lift makes an interrupt */
#define FP_KNOW_TRIES           3u
#define FP_TOUCH_S              60u             /* to recognise the finger */
#define FP_MATCH_S              90u             /* for iOS's Touch ID window */
#define FP_ENROL_S              300u            /* to save it */
#define FP_ENROL_TOUCHES        60u
#define FP_QUIET_MS             3000u           /* with no finger there, after a new calibration */
#define FP_QUIET_KNOWN_MS       500u            /* and with one kept from before */
#define FP_CALIBRATION_FILE     "/private/var/hakios-fp-calibration"
#define FP_FINGER_FILE          "/private/var/hakios-fp-finger"
#define FP_TOUCHES              5u              /* enough of them, once it is saved */

extern bool hakios_pcal6524_p0(unsigned bit, bool high);         /* hakios.bcm4361_bt.c */

static const uint16_t fp_gates[] = { 0x200C, 0x2054, 0x20AC, 0x20B0 };  /* USI00: GATE_CLK, RSTNSYNC, IPCLK, PCLK */
#define FP_GATES                (sizeof(fp_gates) / sizeof(fp_gates[0]))
static vm_offset_t fp_alive, fp_cmgp, fp_cmu;
static uint32_t fp_gates_found[FP_GATES], fp_qch_found, fp_div_found, fp_irq_type_found;
static bool fp_on;

static inline uint32_t
reg_get(vm_offset_t base, uint32_t offset)
{
	return *(volatile uint32_t *)(base + offset);
}

static inline void
reg_put(vm_offset_t base, uint32_t offset, uint32_t value)
{
	*(volatile uint32_t *)(base + offset) = value;
	__asm__ volatile ("dsb sy" ::: "memory");
}

/* a four-bit field of a pin */
static void
pin_field(vm_offset_t base, uint32_t offset, unsigned int pin, uint32_t value)
{
	reg_put(base, offset, (reg_get(base, offset) & ~(0xfu << (4 * pin))) | (value << (4 * pin)));
}

static void
fp_clock_divider(uint32_t ratio)
{
	reg_put(fp_cmu, FP_CMU_DIV, (reg_get(fp_cmu, FP_CMU_DIV) & ~FP_CMU_DIV_MASK) | ratio);
	for (int i = 0; i < 1000 && (reg_get(fp_cmu, FP_CMU_DIV) & FP_CMU_DIV_BUSY) != 0; i++) {
		delay(1);
	}
}

static void
fp_supply(bool on)
{
	uint32_t dat = reg_get(fp_cmgp, FP_GPM43 + 4);

	reg_put(fp_cmgp, FP_GPM43 + 4, on ? dat | 1u : dat & ~1u);      /* the level first, then an output */
	pin_field(fp_cmgp, FP_GPM43, 0, 1);
	pin_field(fp_cmgp, FP_GPM43 + 8, 0, 1);         /* the pull-down of its device tree node */
}

static bool
fp_reader_on(void)
{
	fp_supply(true);
	delay(1100);
	if (!hakios_pcal6524_p0(FP_RESET_BIT, true)) {
		fp_supply(false);
		return false;
	}
	IOSleep(10);
	return true;
}

static void
fp_reader_off(void)
{
	uint64_t answer[4];

	(void)call("FP_CS_SET", MC_FC_FP_CS_SET, 0, 0, 0, answer, NULL);
	if (!hakios_pcal6524_p0(FP_RESET_BIT, false)) {
		say("tee_probe: FINGERPRINT: its reset pin could not be set low\n");
	}
	fp_supply(false);
}

static bool
fp_power(bool on)
{
	if (on == fp_on) {
		return true;
	}
	if (on) {
		if (fp_alive == 0) {
			fp_alive = ml_io_map(FP_ALIVE_PA, 0x1000);
			fp_cmgp = ml_io_map(FP_CMGP_GPIO_PA, 0x1000);
			fp_cmu = ml_io_map(FP_CMU_PA, 0x4000);
		}
		if (fp_alive == 0 || fp_cmgp == 0 || fp_cmu == 0) {
			say("tee_probe: FINGERPRINT: a register block could not be mapped\n");
			return false;
		}
		/* the reset pin first, held low: with no answer from its chip nothing else is touched */
		if (!hakios_pcal6524_p0(FP_RESET_BIT, false)) {
			say("tee_probe: FINGERPRINT: the chip that holds the reader's reset pin does not answer: not powered\n");
			return false;
		}
		for (unsigned int i = 0; i < FP_GATES; i++) {
			fp_gates_found[i] = reg_get(fp_cmu, fp_gates[i]);
		}
		fp_qch_found = reg_get(fp_cmu, FP_CMU_QCH);
		fp_div_found = reg_get(fp_cmu, FP_CMU_DIV);
		fp_irq_type_found = (reg_get(fp_alive, FP_GPA1_EINT_CON) >> (4 * FP_IRQ_PIN)) & 0xf;
		say("tee_probe: FINGERPRINT: found: gates %#x %#x %#x %#x, Q-channel %#x, divider %#x, interrupt pin %#x level %u, "
		    "supply pin %#x level %u\n", fp_gates_found[0], fp_gates_found[1], fp_gates_found[2], fp_gates_found[3], fp_qch_found,
		    fp_div_found, (reg_get(fp_alive, FP_GPA1) >> (4 * FP_IRQ_PIN)) & 0xf, (reg_get(fp_alive, FP_GPA1 + 4) >> FP_IRQ_PIN) & 1,
		    reg_get(fp_cmgp, FP_GPM43) & 0xf, reg_get(fp_cmgp, FP_GPM43 + 4) & 1);
		for (unsigned int i = 0; i < FP_GATES; i++) {
			reg_put(fp_cmu, fp_gates[i], fp_gates_found[i] | FP_CMU_GATE);
		}
		reg_put(fp_cmu, FP_CMU_QCH, fp_qch_found | 3);
		fp_clock_divider(FP_CMU_DIV_RATIO);
		pin_field(fp_alive, FP_GPA1, FP_IRQ_PIN, 0);
		pin_field(fp_alive, FP_GPA1 + 8, FP_IRQ_PIN, 0);
		fp_on = true;
		if (!fp_reader_on()) {
			say("tee_probe: FINGERPRINT: the reader's reset pin could not be set high\n");
			(void)fp_power(false);
			return false;
		}
		say("tee_probe: FINGERPRINT: powered: divider %#x, interrupt pin's level %u\n", reg_get(fp_cmu, FP_CMU_DIV),
		    (reg_get(fp_alive, FP_GPA1 + 4) >> FP_IRQ_PIN) & 1);
		return true;
	}
	fp_reader_off();
	pin_field(fp_alive, FP_GPA1, FP_IRQ_PIN, 0);
	pin_field(fp_alive, FP_GPA1 + 8, FP_IRQ_PIN, 1);
	pin_field(fp_alive, FP_GPA1_EINT_CON, FP_IRQ_PIN, fp_irq_type_found);
	fp_clock_divider(fp_div_found & FP_CMU_DIV_MASK);
	reg_put(fp_cmu, FP_CMU_QCH, fp_qch_found);
	for (unsigned int i = FP_GATES; i-- > 0;) {
		reg_put(fp_cmu, fp_gates[i], fp_gates_found[i]);
	}
	fp_on = false;
	say("tee_probe: FINGERPRINT: the reader is off again\n");
	return true;
}

/*
 * The reader's interrupt, polled for ms: its latch or its level, as the line may only pulse. Its line is low while it has something
 * to say (Android asks for IRQF_TRIGGER_LOW) and high at rest. Its GIC interrupt is not used, so its mask is left as it is.
 */
static bool
fp_interrupt(uint32_t ms)
{
	uint64_t span, deadline;
	bool seen = false;

	nanoseconds_to_absolutetime((uint64_t)ms * NSEC_PER_MSEC, &span);
	deadline = mach_absolute_time() + span;
	pin_field(fp_alive, FP_GPA1_EINT_CON, FP_IRQ_PIN, 2);
	pin_field(fp_alive, FP_GPA1, FP_IRQ_PIN, 0xf);
	delay(10);
	reg_put(fp_alive, FP_GPA1_EINT_PEND, 1u << FP_IRQ_PIN);     /* what the change itself may have latched */
	do {
		seen = ((reg_get(fp_alive, FP_GPA1_EINT_PEND) | ~reg_get(fp_alive, FP_GPA1 + 4)) >> FP_IRQ_PIN) & 1;
		if (!seen) {
			IOSleep(unlock.rests ? 8 : 1);
		}
	} while (!seen && mach_absolute_time() < deadline);
	pin_field(fp_alive, FP_GPA1, FP_IRQ_PIN, 0);
	reg_put(fp_alive, FP_GPA1_EINT_PEND, 1u << FP_IRQ_PIN);
	return seen;
}

/* An application opened, with its request and answer buffers mapped into it. */
struct bio_link {
	const char *who;
	uint32_t session;
	unsigned int slot;              /* of tci[] */
	uint32_t size;                  /* of each buffer */
	uint8_t *request, *answer;
	uint32_t request_secure, answer_secure;
	uint32_t room;                  /* for the next control command's answer; 0: not one that has any */
	bool lost;                      /* it did not answer once, or it exited: nothing more is asked of it */
};

static bool
bio_map_one(uint32_t session, uint8_t *buffer, uint32_t size, uint64_t *table, uint32_t *secure)
{
	uint32_t result = 0;
	uint64_t pa = wsm_table(table, buffer, size, PTE_RW);

	if (pa == 0) {
		return false;
	}
	message_clear();
	put32(MCI_MESSAGE + 4, session);
	put32(MCI_MESSAGE + 8, WSM_L2);
	put64(MCI_MESSAGE + 16, pa);
	put32(MCI_MESSAGE + 24, size);
	if (!mcp_command("MAP", MCP_MAP, &result) || result != 0) {
		return false;
	}
	*secure = get32(MCI_MESSAGE + 8);
	return *secure != 0;
}

static bool
bio_link_open(struct bio_link *link)
{
	link->request = IOMallocAligned(link->size, PTE_LEN);
	link->answer = IOMallocAligned(link->size, PTE_LEN);
	if (link->request == NULL || link->answer == NULL) {
		say("tee_probe: %s: no memory for its buffers\n", link->who);
		return false;
	}
	bzero(link->request, link->size);
	bzero(link->answer, link->size);
	if (!bio_map_one(link->session, link->request, link->size, table_in, &link->request_secure) ||
	    !bio_map_one(link->session, link->answer, link->size, table_out, &link->answer_secure)) {
		say("tee_probe: %s: its buffers could NOT be mapped\n", link->who);
		return false;
	}
	say("tee_probe: %s: its buffers are at secure %#x and %#x\n", link->who, link->request_secure, link->answer_secure);
	return true;
}

/* After the session is closed for certain. Otherwise the buffers stay: the secure OS may still have them. */
static void
bio_link_free(struct bio_link *link, bool closed)
{
	if (closed && link->request != NULL) {
		bzero(link->request, link->size);
		IOFreeAligned(link->request, link->size);
	}
	if (closed && link->answer != NULL) {
		bzero(link->answer, link->size);
		IOFreeAligned(link->answer, link->size);
	}
	link->request = link->answer = NULL;
}

/* The request is in the buffer. False: no answer. *code: what the application returned, 0 ok. */
static bool
bio_command(struct bio_link *link, const char *name, uint32_t command, uint32_t *code)
{
	uint64_t answer[4], usual[4] = { 0 };    /* such an answer is not logged each time */
	uint32_t payload = 0;

	*code = ~0u;
	if (link->lost) {
		return false;
	}
	bzero(link->answer, link->size);
	if (link->room != 0) {
		bio_put32(link->answer, FP_CONTROL_OUT_LENGTH, link->room);
		link->room = 0;
	}
	bio_tci(tci[link->slot], command, link->request_secure, link->answer_secure);
	time_now();
	__asm__ volatile ("dsb sy" ::: "memory");
	if (!notify(link->session, 0) || !call(name, MC_SMC_N_SIQ, 0, 0, 0, answer, usual) || answer[1] != 0 ||
	    !wait_notification(link->session, &payload)) {
		say("tee_probe: %s: %s: NO ANSWER\n", link->who, name);
		tee_lost();
		link->lost = true;
		return false;
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	if (payload != 0) {
		say("tee_probe: %s: %s: the application has EXITED, code %#x\n", link->who, name, payload);
		link->lost = true;
		return false;
	}
	if (!bio_answered(tci[link->slot], command, code)) {
		say("tee_probe: %s: %s: the answer is not to this command (%#x)\n", link->who, name,
		    bio_get32(tci[link->slot], BIO_TCI_ANSWERED));
		return false;
	}
	return true;
}

/* What the answer's opcode asks for, before the same command goes again. False: stop. *interrupt: it came, if it was waited for. */
static bool
fp_do_step(const char *name, uint32_t opcode, uint32_t timeout, bool *interrupt)
{
	uint32_t ms;
	enum fp_step step = fp_step_of(opcode, timeout, &ms);

	switch (step) {
	case FP_STEP_WAIT:
		*interrupt = ms != 0 && fp_interrupt(ms);
		if (*interrupt || ms != FP_LIFT_ASK_MS) {       /* not each time it is asked whether the finger is gone */
			say("tee_probe: FINGERPRINT: %s: opcode %#x: the reader's interrupt %s within %u ms\n", name, opcode,
			    *interrupt ? "came" : "did not come", ms);
		}
		return true;
	case FP_STEP_SLEEP:
		IOSleep(ms);
		return true;
	case FP_STEP_RESET:
		return hakios_pcal6524_p0(FP_RESET_BIT, false) && (delay(1050), hakios_pcal6524_p0(FP_RESET_BIT, true));
	case FP_STEP_POWER:
		fp_reader_off();
		IOSleep(20);
		return fp_reader_on();
	case FP_STEP_SLOW:
	case FP_STEP_FAST:              /* the secure world is not using the SPI now: it waits for the next command */
		fp_clock_divider(step == FP_STEP_SLOW ? FP_CMU_DIV_SLOW : FP_CMU_DIV_RATIO);
		return true;
	case FP_STEP_GO_ON:
		return true;
	case FP_STEP_DONE:
	case FP_STEP_UNKNOWN:
	default:
		say("tee_probe: FINGERPRINT: %s: opcode %#x is not one known here: stopping\n", name, opcode);
		return false;
	}
}

/*
 * The reader's calibration, made with no finger on it and sealed by the application, which takes it back in later tests instead of
 * making a new one. A new one is kept only once the reader was quiet with it, so not one made under a finger.
 */
static struct {
	uint32_t length;                        /* 0: none */
	bool kept;                              /* it is the file's too, or need not be */
	uint8_t data[FP_CALIBRATION_MAX];
} fp_known;

static void
fp_calibration_load(void)
{
	static bool looked;
	uint32_t length = 0;

	/* (the lock screen looks again: a test forgets it in memory when a finger was in its way, and it makes no new one) */
	if (fp_known.length != 0 || (looked && !unlock.busy)) {
		return;
	}
	looked = true;
	if (blob_file(FP_CALIBRATION_FILE, UIO_READ, fp_known.data, sizeof(fp_known.data), &length) == 0) {
		fp_known.length = fp_sealed(fp_known.data, length, sizeof(fp_known.data));
		fp_known.kept = fp_known.length != 0;
	}
}

static void
fp_calibration_keep(void)
{
	int error;

	if (fp_known.length == 0 || fp_known.kept) {
		return;
	}
	fp_known.kept = true;
	error = blob_file(FP_CALIBRATION_FILE, UIO_WRITE, fp_known.data, sizeof(fp_known.data), &fp_known.length);
	say("tee_probe: FINGERPRINT: the no-finger calibration is kept for the next tests (its file: %d)\n", error);
}

/* prepare, until it says done: the reader started, and calibrated by the application unless `known` is a calibration of before */
static bool
fp_prepare_with(struct bio_link *link, bool known, uint32_t *code)
{
	uint32_t first = known ? FP_FIRST_SAVED : FP_FIRST_FRESH, opcode = first, timeout, next, made;
	uint64_t span, deadline;
	bool interrupt = false;

	nanoseconds_to_absolutetime((uint64_t)FP_COMMAND_S * NSEC_PER_SEC, &span);
	deadline = mach_absolute_time() + span;
	for (unsigned int round = 1; round <= FP_ROUNDS && mach_absolute_time() < deadline && !fpt_stop; round++) {
		fp_request(link->request, FP_PREPARE_BYTES, FP_CMD_PREPARE, opcode);
		if (known) {
			memcpy(link->request + FP_CALIBRATION, fp_known.data, fp_known.length);
			bio_put32(link->request, FP_CALIBRATION_LEN, fp_known.length);
		}
		if (!bio_command(link, "prepare", FP_CMD_PREPARE, code)) {
			return false;
		}
		next = bio_get32(link->answer, 0);
		timeout = bio_get32(link->answer, 8);
		say("tee_probe: FINGERPRINT: prepare %u: sent opcode %#x; returned %#x, opcode %#x, timeout %u ms\n", round, opcode, *code,
		    next, timeout);
		if (*code != 0) {
			say("tee_probe: FINGERPRINT: prepare FAILED with %#x%s\n", *code,
			    *code == FP_RET_READER_FAILED ? " (the application says the reader does not work)" :
			    *code == FP_RET_CALIBRATION_HMAC ? " (the calibration is not one it made)" : "");
			return false;
		}
		if (next == 0) {
			made = fp_calibration(link->answer);
			say("tee_probe: FINGERPRINT: THE READER IS PREPARED (%s calibration: %u bytes)\n", known ? "with the kept" : "its new",
			    known ? fp_known.length : made);
			if (!known && made != 0) {
				memcpy(fp_known.data, link->answer + FP_CALIBRATION, made);
				fp_known.length = made;
				fp_known.kept = false;
			}
			return true;
		}
		if (!fp_do_step("prepare", next, timeout, &interrupt)) {
			return false;
		}
		opcode = fp_prepare_next(next, first);
	}
	say("tee_probe: FINGERPRINT: prepare did not finish in %u rounds or %u s\n", FP_ROUNDS, FP_COMMAND_S);
	return false;
}

static bool
fp_prepare(struct bio_link *link)
{
	uint32_t code = 0;

	fp_calibration_load();
	if (fp_known.length != 0) {
		if (fp_prepare_with(link, true, &code)) {
			return true;
		}
		if (link->lost || fpt_stop || unlock.busy || fpt.test == FPTEST_MATCH) {
			return false;
		}
		say("tee_probe: FINGERPRINT: the kept calibration did not do: a new one is made\n");
		fp_known.length = 0;
		fp_reader_off();
		IOSleep(20);
		if (!fp_reader_on()) {
			return false;
		}
	}
	if (unlock.busy || fpt.test == FPTEST_MATCH) {
		say("tee_probe: FINGERPRINT: no calibration is kept, and a finger may be on the reader: none is made now\n");
		return false;
	}
	if (!fp_prepare_with(link, false, &code)) {
		fpt.code = code == ~0u ? 0 : code;
		return false;
	}
	return true;
}

static bool
fp_line(void)
{
	return (reg_get(fp_alive, FP_GPA1 + 4) >> FP_IRQ_PIN) & 1;
}

/* What is asked of the finger that comes: nothing (nobody is enrolled), to be enrolled, or to be the enrolled one. */
enum fp_aim { FP_TO_FEEL, FP_TO_SAVE, FP_TO_KNOW };

static const char fp_user[] = "User_0";                 /* as Android's for its first user */
static const char fp_path[] = "/data/vendor/biometrics/fp/User_0";      /* a name only: nothing is there */

/*
 * The finger enrolled, sealed by the application: only the secure OS of this phone can open it. Its file is this structure as far as
 * the template goes. A length of 0: none. The memory is taken once.
 */
#define FP_FINGER_MAGIC         0x47463953u     /* "S9FG" */
struct fp_finger {
	uint32_t magic, length, id_length, zero;
	uint8_t id[FP_IDENTIFY_ID_MAX];
	uint8_t template[FP_TEMPLATE_MAX];
};
static struct fp_finger *fp_saved;
static bool fp_sure;                            /* the file was read, or written: what fp_saved has is so */
static int fp_file_error;                       /* of the last time it was read, and its length then */
static uint32_t fp_file_length;

/* MiniAppleKeyStore.cpp: whether a finger may unlock (enum finger_may), and what one does. Nothing outside the kernel reaches these. */
extern int hakios_keystore_finger_may(void);
extern bool hakios_keystore_finger_unlock(void);
extern unsigned int hakios_keystore_finger_miss(void);
extern void hakios_keystore_finger_set(bool on, bool saved, bool new_one);
extern void hakios_keystore_finger_watch(void (*kick)(void));

static bool
fp_have(void)
{
	return fp_saved != NULL && fp_saved->length != 0;
}

/* Whether what was read, `length` bytes, is a finger. */
static bool
fp_finger_whole(uint32_t length)
{
	return length > offsetof(struct fp_finger, template) && fp_saved->magic == FP_FINGER_MAGIC &&
	       fp_saved->id_length <= sizeof(fp_saved->id) && fp_saved->length == length - offsetof(struct fp_finger, template) &&
	       fp_sealed(fp_saved->template, fp_saved->length, sizeof(fp_saved->template)) != 0;
}

/*
 * From the file. A file that could not be read, or is not there yet, says nothing for the rest of the boot: it is asked for again the next
 * time (fp_sure). The caller has tee_busy. False: no memory for a finger.
 */
static bool
fp_finger_load(void)
{
	uint32_t length = 0;

	if (fp_saved == NULL) {
		fp_saved = IOMallocAligned(sizeof(*fp_saved), PTE_LEN);
		if (fp_saved == NULL) {
			return false;
		}
		bzero(fp_saved, sizeof(*fp_saved));
	}
	if (fp_sure) {
		return true;
	}
	fp_file_error = blob_file(FP_FINGER_FILE, UIO_READ, (uint8_t *)fp_saved, sizeof(*fp_saved), &length);
	fp_file_length = length;
	fp_sure = fp_file_error == 0 && length >= offsetof(struct fp_finger, template) && fp_saved->magic == FP_FINGER_MAGIC &&
	    (fp_saved->length == 0 || fp_finger_whole(length));
	if (!fp_sure) {
		bzero(fp_saved, sizeof(*fp_saved));
	} else if (unlock.loaded) {
		hakios_keystore_finger_set(unlock.now.on, fp_have(), false);    /* unlock_thread() had looked too early */
	}
	return true;
}

/* `length`: 0 forgets the finger, in the file too. The template and the id are in fp_saved already. Returns the file's error. */
static int
fp_finger_keep(uint32_t length)
{
	uint32_t bytes = offsetof(struct fp_finger, template) + length;

	if (length == 0) {
		bzero(fp_saved, sizeof(*fp_saved));
	}
	fp_saved->magic = FP_FINGER_MAGIC;
	fp_saved->length = length;
	fp_sure = true;
	/* a new finger unlocks nothing until the passcode was entered: MiniAppleKeyStore.cpp, fingerSaved() */
	hakios_keystore_finger_set(unlock.now.on, length != 0, true);
	return blob_file(FP_FINGER_FILE, UIO_WRITE, (uint8_t *)fp_saved, sizeof(*fp_saved), &bytes);
}

/*
 * One of the application's loops (identify do and final, enrol do and final) until the reader looks for a finger (FP_LOOKS), or it is
 * over (FP_JUDGED: *code is what the application returned). FP_NEITHER: it did not answer, asked for something unknown, or came to
 * no end. A final waits for the finger to go: "wait, however long it takes" is part of it there, and it is asked again until it says
 * that it is over. Left before that, the application is still at this touch, and every later do only says "go on" (opcode 6).
 */
enum fp_doing { FP_NEITHER, FP_LOOKS, FP_JUDGED };

static enum fp_doing
fp_loop(struct bio_link *link, const char *name, uint32_t command, uint32_t *code)
{
	bool final = command == FP_CMD_ENROL_FINAL || command == FP_CMD_IDENTIFY_FINAL;
	uint32_t timeout_at = final ? FP_FINAL_TIMEOUT : FP_TIMEOUT, last = ~0u, same = 0;
	uint64_t span, deadline;
	bool interrupt = false;

	nanoseconds_to_absolutetime((uint64_t)(final ? FP_LIFT_S : FP_DO_S) * NSEC_PER_SEC, &span);
	deadline = mach_absolute_time() + span;
	for (unsigned int round = 1; round <= FP_ROUNDS && mach_absolute_time() < deadline && !fpt_stop; round++) {
		uint32_t next, timeout;

		fp_request(link->request, FP_IDENTIFY_DO_BYTES, command, 1);
		if (!bio_command(link, name, command, code)) {
			return FP_NEITHER;
		}
		next = bio_get32(link->answer, 0);
		timeout = bio_get32(link->answer, timeout_at);
		same = *code == 0 && next == last ? same + 1 : 0;
		last = next;
		if (same == 0) {
			say("tee_probe: FINGERPRINT: %s %u: returned %#x, opcode %#x, timeout %d ms\n", name, round, *code, next, (int)timeout);
		}
		if (*code != 0 || next == 0) {
			return FP_JUDGED;
		}
		if (!final && fp_waits_for_finger(next, timeout)) {
			return FP_LOOKS;
		}
		if (command == FP_CMD_IDENTIFY_DO && next == 6 && same >= FP_SAME_ROUNDS) {
			say("tee_probe: FINGERPRINT: %s: opcode 6 for %u rounds: it is not at this touch\n", name, same + 1);
			return FP_NEITHER;
		}
		if (!fp_do_step(name, next, final ? MIN(timeout, FP_LIFT_ASK_MS) : timeout, &interrupt)) {
			return FP_NEITHER;
		}
	}
	say("tee_probe: FINGERPRINT: %s came to no end\n", name);
	return FP_NEITHER;
}

static enum fp_doing
fp_do(struct bio_link *link, enum fp_aim aim, uint32_t *code)
{
	return aim == FP_TO_SAVE ? fp_loop(link, "enrol do", FP_CMD_ENROL_DO, code) : fp_loop(link, "identify do", FP_CMD_IDENTIFY_DO, code);
}

/*
 * The application made to look for a finger. Its set-up (identify init, enrol init) does not touch the reader yet, the next command
 * does.
 */
static bool
fp_look(struct bio_link *link, enum fp_aim aim)
{
	const char *name = aim == FP_TO_SAVE ? "enrol init" : "identify init";
	uint32_t command = aim == FP_TO_SAVE ? FP_CMD_ENROL_INIT : FP_CMD_IDENTIFY_INIT;
	uint32_t code = 0, opcode = 1, timeout;
	bool interrupt = false;

	for (unsigned int round = 0;; round++) {
		if (aim == FP_TO_SAVE) {
			fp_request_enrol(link->request, opcode, fp_user, 1, fp_path);
		} else if (aim == FP_TO_KNOW) {
			fp_request_identify(link->request, opcode, fp_user, fp_path, fp_saved->template, fp_saved->length, fp_saved->id,
			    fp_saved->id_length);
		} else {
			fp_request(link->request, FP_IDENTIFY_BYTES, command, opcode);
		}
		if (round >= FP_LOOK_ROUNDS || !bio_command(link, name, command, &code)) {
			return false;
		}
		opcode = bio_get32(link->answer, 0);
		timeout = bio_get32(link->answer, FP_TIMEOUT);
		if (code != 0 || opcode != 0) {
			say("tee_probe: FINGERPRINT: %s: returned %#x, opcode %#x, timeout %d ms\n", name, code, opcode, (int)timeout);
		}
		if (code != 0 || opcode == 0) {
			break;
		}
		if (!fp_do_step(name, opcode, timeout, &interrupt)) {
			return false;
		}
		opcode = fp_prepare_next(opcode, 1);
	}
	if (code == 0) {
		switch (fp_do(link, aim, &code)) {
		case FP_LOOKS:
			return true;
		case FP_NEITHER:
			return false;
		case FP_JUDGED:
			break;
		}
	}
	fpt.code = code;
	say("tee_probe: FINGERPRINT: the application does not look for a finger (%#x)\n", code);
	return false;
}

/* A cancel, too, first waits for a finger that is on the reader to go, and is asked again until then. */
static bool
fp_look_no_more(struct bio_link *link)
{
	uint32_t code = 0, next, timeout;
	uint64_t span, deadline;
	bool interrupt = false;

	nanoseconds_to_absolutetime((uint64_t)(unlock.busy ? 1 : FP_LIFT_S) * NSEC_PER_SEC, &span);
	deadline = mach_absolute_time() + span;
	for (unsigned int round = 1; round <= FP_ROUNDS; round++) {
		fp_request(link->request, 16, FP_CMD_CANCEL, 0);
		if (!bio_command(link, "cancel", FP_CMD_CANCEL, &code)) {
			return false;
		}
		next = bio_get32(link->answer, 0);
		timeout = bio_get32(link->answer, FP_TIMEOUT);
		if (code != 0 || (next != 0 && round == 1)) {
			say("tee_probe: FINGERPRINT: cancel: returned %#x, opcode %#x, timeout %d ms\n", code, next, (int)timeout);
		}
		if (code != 0 || next == 0) {
			return true;
		}
		if (mach_absolute_time() >= deadline || !fp_do_step("cancel", next, MIN(timeout, FP_LIFT_ASK_MS), &interrupt)) {
			break;
		}
	}
	say("tee_probe: FINGERPRINT: cancel came to no end: is a finger still on the reader?\n");
	return true;
}

/* Until the reader's line says a finger, `deadline` or a stop. True: a finger, counted. */
static bool
fp_wait_touch(uint64_t deadline)
{
	finger.phase = FINGER_P_TOUCH;
	while (mach_absolute_time() < deadline && !fpt_stop) {
		if (fp_interrupt(1000)) {
			finger.phase = FINGER_P_HOLD;
			fpt.touching = 1;
			fpt.touches++;
			fpt_step(FPTEST_S_TOUCH, FPTEST_OK);
			say("tee_probe: FINGERPRINT: touch %u\n", fpt.touches);
			return true;
		}
	}
	finger.result = FINGER_R_TIME_OUT;      /* a stop is told apart at the end */
	return false;
}

/* How a touch went, for the setup page. */
static void
fp_judged(enum finger_touch touch)
{
	finger.last_touch = touch;
	__atomic_store_n(&finger.judged, finger.judged + 1, __ATOMIC_RELEASE);
}

/* The finger is given time to go: the reader says a touch only once. */
static void
fp_wait_lift(void)
{
	finger.phase = FINGER_P_LIFT;
	for (int i = 0; i < 50 && (i < 5 || !fp_line()); i++) {
		IOSleep(100);
	}
	fpt.touching = 0;
}

static uint64_t
fp_time_to_touch(uint32_t seconds)
{
	uint64_t span, deadline;

	nanoseconds_to_absolutetime((uint64_t)seconds * NSEC_PER_SEC, &span);
	deadline = mach_absolute_time() + span;
	__atomic_store_n(&fpt_touch_ends, deadline, __ATOMIC_RELEASE);
	return deadline;
}

/* A control command, whose answer, of at most `room` bytes, stays in the link's buffer. False: it did not end well. */
static bool
fp_control(struct bio_link *link, const char *name, uint32_t opcode, uint32_t value, uint32_t room)
{
	uint32_t code = 0, next, timeout = 0;
	bool interrupt = false;

	for (unsigned int round = 0; round < FP_LOOK_ROUNDS && !fpt_stop; round++) {
		fp_request_control(link->request, opcode, opcode == FP_OP_USER_ID ? fp_user : "", value);
		link->room = room;
		if (!bio_command(link, name, FP_CMD_CONTROL, &code)) {
			return false;
		}
		next = bio_get32(link->answer, 0);
		say("tee_probe: FINGERPRINT: %s: returned %#x, opcode %#x, %u bytes\n", name, code, next,
		    bio_get32(link->answer, FP_CONTROL_OUT_LENGTH));
		if (code != 0 || next == 0 || next == opcode) {
			return code == 0;
		}
		if (!fp_do_step(name, next, timeout, &interrupt)) {
			return false;
		}
	}
	return false;
}

/* The user's sealed id, which identify init wants back. Without one it is told nothing. */
static void
fp_user_id(struct bio_link *link)
{
	uint32_t length;

	if (fp_control(link, "the user's id", FP_OP_USER_ID, 0, FP_USER_ID_ROOM)) {
		length = bio_get32(link->answer, FP_CONTROL_OUT_LENGTH);
		if (length != 0 && length <= sizeof(fp_saved->id)) {
			memcpy(fp_saved->id, link->answer + FP_CONTROL_OUT, length);
			fp_saved->id_length = length;
		}
	}
}

/* A request is in the gatekeeper's TCI and buffer. True: it said yes. */
static bool
gate_command(uint32_t session, const char *name)
{
	uint64_t answer[4], usual[4] = { 0 };
	uint32_t payload = 0, result;

	bio_put32(tci[2], GK_RESULT, ~0u);
	time_now();
	__asm__ volatile ("dsb sy" ::: "memory");
	if (!notify(session, 0) || !call(name, MC_SMC_N_SIQ, 0, 0, 0, answer, usual) || answer[1] != 0 ||
	    !wait_notification(session, &payload)) {
		say("tee_probe: GATEKEEPER: %s: NO ANSWER\n", name);
		tee_lost();
		return false;
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	if (payload != 0) {
		say("tee_probe: GATEKEEPER: %s: it has EXITED, code %#x\n", name, payload);
		return false;
	}
	result = bio_get32(tci[2], GK_RESULT);
	say("tee_probe: GATEKEEPER: %s: returned %#x, %u bytes, retry after %u ms\n", name, result, bio_get32(tci[2], GK_OUT_LENGTH),
	    bio_get32(tci[2], GK_RETRY_MS));
	return result == 0;
}

/*
 * Samsung's gatekeeper given a passcode made up for this one test, then asked to check it against the application's challenge: the
 * token it signs is the only thing that lets a finger be enrolled. The iOS passcode is neither known here nor touched. What Android
 * keeps in EFS (the count of wrong passcodes) is only held in memory, and is gone after this.
 */
static bool
gate_token(uint64_t challenge, uint8_t token[GK_TOKEN_LEN])
{
	uint8_t *ta = NULL, *buffer, passcode[16], handle[GK_HANDLE_LEN], record[GK_RECORD_LEN];
	uint32_t length = 0, session, secure = 0;
	uint64_t ns;
	bool given = false, closed;

	session = session_open(TA_GATEKEEPER, 2, &ta, &length);
	if (session == 0) {
		say("tee_probe: GATEKEEPER: it was NOT opened\n");
		return false;
	}
	buffer = IOMallocAligned(2 * PTE_LEN, PTE_LEN);
	if (buffer != NULL) {
		bzero(buffer, 2 * PTE_LEN);
	}
	if (buffer == NULL || !bio_map_one(session, buffer, GK_BUFFER, table_gate, &secure)) {
		say("tee_probe: GATEKEEPER: no memory, or its buffer could NOT be mapped\n");
	} else {
		read_random(passcode, sizeof(passcode));
		absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
		gk_request_enrol(tci[2], buffer, secure, 0, ns / NSEC_PER_MSEC, passcode, sizeof(passcode));
		if (gate_command(session, "a passcode for this test") && bio_get32(tci[2], GK_OUT_LENGTH) == GK_HANDLE_LEN) {
			memcpy(handle, buffer + GK_AT_NEW_HANDLE, sizeof(handle));
			memcpy(record, buffer + GK_AT_RECORD, sizeof(record));
			absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
			gk_request_verify(tci[2], buffer, secure, 0, ns / NSEC_PER_MSEC, passcode, sizeof(passcode), challenge, handle, record);
			if (gate_command(session, "the passcode checked") && bio_get32(tci[2], GK_OUT_LENGTH) == GK_TOKEN_LEN) {
				memcpy(token, buffer + GK_AT_NEW, GK_TOKEN_LEN);
				given = true;
				say("tee_probe: GATEKEEPER: IT GAVE ITS TOKEN (for this challenge: %s)\n",
				    memcmp(token + 1, &challenge, sizeof(challenge)) == 0 ? "yes" : "no");
			}
		}
		bzero(passcode, sizeof(passcode));
	}
	closed = !fpt.broken && session_close(session, ta, length);
	if (closed && buffer != NULL) {
		bzero(buffer, 2 * PTE_LEN);
		IOFreeAligned(buffer, 2 * PTE_LEN);
	}
	return given;
}

/* A finger enrolled: allowed by the gatekeeper's token, then touched until the application has seen enough of it. */
static bool
fp_save_finger(struct bio_link *link)
{
	uint8_t token[GK_TOKEN_LEN];
	uint32_t code = 0, percent = 0, length = 0;
	uint64_t challenge = 0, deadline;
	enum fp_doing now;
	int error;

	if (!fp_control(link, "a challenge", FP_OP_CHALLENGE, 0, FP_CHALLENGE_LEN) || !fp_challenge(link->answer, &challenge)) {
		say("tee_probe: FINGERPRINT: the application gave no challenge: nothing can be saved\n");
		return false;
	}
	if (!gate_token(challenge, token)) {
		say("tee_probe: FINGERPRINT: without the gatekeeper's token nothing can be saved\n");
		return false;
	}
	fp_request_token(link->request, token);
	bzero(token, sizeof(token));
	if (!bio_command(link, "the token", FP_CMD_TOKEN, &code)) {
		return false;
	}
	say("tee_probe: FINGERPRINT: the token: returned %#x: %s\n", code, code == 0 ? "SAVING A FINGER IS ALLOWED" : "it was refused");
	if (code != 0 || !fp_look(link, FP_TO_SAVE)) {
		return false;
	}
	say("tee_probe: FINGERPRINT: SAVING YOUR FINGER: touch, lift, touch again, until 100 %%\n");
	deadline = fp_time_to_touch(FP_ENROL_S);
	for (unsigned int touch = 0; touch < FP_ENROL_TOUCHES && length == 0 && fp_wait_touch(deadline); touch++) {
		now = fp_do(link, FP_TO_SAVE, &code);
		if (now == FP_JUDGED) {
			if (code == 0) {
				percent = bio_get32(link->answer, FP_ENROL_PERCENT);
				finger.percent = MAX(finger.percent, MIN(percent, 100));
			}
			fp_judged(code == 0 ? FINGER_T_GOOD : FINGER_T_POOR);
			say("tee_probe: FINGERPRINT: SAVED SO FAR: %u %%%s\n", percent, code == 0 ? "" : " (this touch was not good enough)");
			if (code == 0 && percent >= 100) {
				/* it comes this once: the next command clears the answer */
				length = fp_template(link->answer);
				if (length == 0) {
					say("tee_probe: FINGERPRINT: 100 %%, but the template is not whole (%u bytes)\n",
					    bio_get32(link->answer, FP_ENROL_LENGTH));
				} else {
					memcpy(fp_saved->template, link->answer + FP_ENROL_TEMPLATE, length);
				}
			}
			now = fp_loop(link, "enrol final", FP_CMD_ENROL_FINAL, &code);
			if (percent >= 100) {
				fp_wait_lift();
				break;
			}
		}
		fp_wait_lift();
		if (now == FP_NEITHER || (length == 0 && now != FP_LOOKS && !fp_look(link, FP_TO_SAVE))) {
			say("tee_probe: FINGERPRINT: the application stopped saving\n");
			break;
		}
	}
	__atomic_store_n(&fpt_touch_ends, 0, __ATOMIC_RELEASE);
	fpt.touching = 0;
	if (length == 0) {
		say("tee_probe: FINGERPRINT: the finger is NOT saved (%u %%, %u touches)\n", percent, fpt.touches);
		return false;
	}
	fp_user_id(link);
	error = fp_finger_keep(length);
	finger.result = FINGER_R_SAVED;
	say("tee_probe: FINGERPRINT: YOUR FINGER IS SAVED (%u bytes, sealed by Samsung's software; its file: %d)\n", length, error);
	return true;
}

/* The same, between the two commands that tell the application that saving begins and that it is over */
static bool
fp_save(struct bio_link *link)
{
	bool saved;

	if (!fp_control(link, "saving begins", FP_OP_SAVING, 1, 0)) {
		say("tee_probe: FINGERPRINT: the application does not begin to save\n");
		return false;
	}
	saved = fp_save_finger(link);
	(void)fp_control(link, "saving is over", FP_OP_SAVING, 0, 0);
	return saved;
}

static uint32_t fp_refused;                     /* touches that were not the saved finger's, in the last fp_know() */

/* The saved finger, or another one, on the reader: does the application know it? */
static void
fp_know(struct bio_link *link)
{
	uint32_t code = 0, final, who, known = 0, others = 0, unclear = 0, lost = 0;
	uint64_t deadline;
	enum fp_doing now;
	bool other;

	if (!fp_look(link, FP_TO_KNOW)) {
		return;
	}
	say("tee_probe: FINGERPRINT: NOW TOUCH IT WITH THE SAVED FINGER, THEN WITH ANOTHER ONE: %u s, %u touches\n", FP_TOUCH_S, FP_TOUCHES);
	deadline = fp_time_to_touch(FP_TOUCH_S);
	while (known + others + unclear < FP_TOUCHES && !(known != 0 && fpt.test == FPTEST_KNOW) && fp_wait_touch(deadline)) {
		now = fp_do(link, FP_TO_KNOW, &code);
		if (now == FP_JUDGED) {
			/* no error alone is not a match: it has to name a finger. Finger 0 is nobody's, as in Android, seen on the phone */
			who = code == 0 ? bio_get32(link->answer, FP_WHO) : 0;
			other = who == 0 && (code == 0 || code == FP_RET_NO_MATCH);
			fp_judged(who != 0 ? FINGER_T_KNOWN : other ? FINGER_T_NOT_KNOWN : FINGER_T_POOR);
			known += who != 0;
			others += other;
			unclear += who == 0 && !other;
			say("tee_probe: FINGERPRINT: %s (%#x, finger %u)\n", who != 0 ? "RECOGNISED: THIS IS THE SAVED FINGER" :
			    other ? "NOT THE SAVED FINGER" : "no answer to whose finger it is", code, who);
			if (code == 0) {
				/* the answer is in already: this only ends the touch */
				finger.phase = FINGER_P_LIFT;
				(void)fp_loop(link, "identify final", FP_CMD_IDENTIFY_FINAL, &final);
			}
		}
		fp_wait_lift();
		if (now == FP_LOOKS) {
			continue;
		}
		lost = now == FP_NEITHER ? lost + 1 : 0;
		if (link->lost || lost >= FP_KNOW_TRIES || !fp_look_no_more(link) || !fp_look(link, FP_TO_KNOW)) {
			say("tee_probe: FINGERPRINT: it could not be made to look for the next touch\n");
			break;
		}
	}
	__atomic_store_n(&fpt_touch_ends, 0, __ATOMIC_RELEASE);
	fpt.touching = 0;
	if (known + others != 0) {
		finger.result = known != 0 ? FINGER_R_KNOWN : FINGER_R_NOT_KNOWN;
	}
	fp_refused = others;
	say("tee_probe: FINGERPRINT: RESULT: recognised %u times, not the saved finger %u times, unclear %u times\n", known, others, unclear);
}

/*
 * FPTEST_MATCH, for iOS's Touch ID window: as fp_know(), but ready at once, with the kept calibration only, and by the rules of the lock
 * screen: not while the passcode is due, and another finger counts there too.
 */
static void
fp_match(struct bio_link *link)
{
	uint32_t code = 0, final, who, lost = 0;
	uint64_t deadline;
	enum fp_doing now;

	if (!fp_look(link, FP_TO_KNOW)) {
		return;
	}
	deadline = fp_time_to_touch(FP_MATCH_S);
	finger.phase = FINGER_P_TOUCH;
	finger.result = FINGER_R_TIME_OUT;
	while (mach_absolute_time() < deadline && !fpt_stop && hakios_keystore_finger_may() == FINGER_M_NOT_LOCKED) {
		if (!fp_interrupt(200)) {
			continue;
		}
		finger.phase = FINGER_P_HOLD;
		fpt.touching = 1;
		fpt.touches++;
		now = fp_do(link, FP_TO_KNOW, &code);
		if (now == FP_JUDGED) {
			who = code == 0 ? bio_get32(link->answer, FP_WHO) : 0;
			if (code == 0) {
				(void)fp_loop(link, "identify final", FP_CMD_IDENTIFY_FINAL, &final);
			}
			if (who != 0) {
				finger.result = FINGER_R_KNOWN;
				fp_judged(FINGER_T_KNOWN);
				break;
			}
			if (code == 0 || code == FP_RET_NO_MATCH) {
				(void)hakios_keystore_finger_miss();
				finger.result = FINGER_R_NOT_KNOWN;
				fp_judged(FINGER_T_NOT_KNOWN);
			} else {
				fp_judged(FINGER_T_POOR);
			}
		}
		finger.phase = FINGER_P_LIFT;
		for (int i = 0; i < 20 && !fpt_stop && (i < 2 || !fp_line()); i++) {
			IOSleep(50);
		}
		fpt.touching = 0;
		finger.phase = FINGER_P_TOUCH;
		if (now == FP_LOOKS) {
			continue;
		}
		lost = now == FP_NEITHER ? lost + 1 : 0;
		if (link->lost || lost >= FP_KNOW_TRIES || !fp_look_no_more(link) || !fp_look(link, FP_TO_KNOW)) {
			finger.result = FINGER_R_FAILED;
			break;
		}
	}
	__atomic_store_n(&fpt_touch_ends, 0, __ATOMIC_RELEASE);
	fpt.touching = 0;
	say("tee_probe: FINGERPRINT: asked by Touch ID's window: %u touches, result %u\n", fpt.touches, finger.result);
	(void)fp_look_no_more(link);
}

/*
 * First the reader has to say nothing for FP_QUIET_S with no finger on it, or what it says later proves nothing; three tries,
 * as a finger may still be there. Then a finger is enrolled, unless one is from an earlier test of this boot, and looked for.
 */
static void
fp_touch(struct bio_link *link)
{
	unsigned int tries = 0;
	bool quiet = false;

	fpt_step(FPTEST_S_QUIET, FPTEST_NOW);
	if (!fp_known.kept) {
		say("tee_probe: FINGERPRINT: KEEP YOUR FINGER OFF: the calibration is checked\n");
	}
	while (!quiet && tries++ < 3 && !fpt_stop) {
		if (!fp_look(link, FP_TO_FEEL)) {
			fpt_step(FPTEST_S_QUIET, FPTEST_FAILED);
			fp_known.length = fp_known.kept ? fp_known.length : 0;
			return;
		}
		quiet = !fp_interrupt(fp_known.kept ? FP_QUIET_KNOWN_MS : FP_QUIET_MS);
		if (!quiet) {
			say("tee_probe: FINGERPRINT: the reader felt something before it was touched (try %u), its interrupt's level %u\n",
			    tries, fp_line());
		}
		if (!fp_look_no_more(link)) {
			fp_known.length = fp_known.kept ? fp_known.length : 0;
			fpt_step(FPTEST_S_QUIET, FPTEST_FAILED);
			return;
		}
		if (!quiet) {
			IOSleep(1000);
		}
	}
	if (!quiet) {
		/* made or used with something on the reader: the next test makes a new one */
		fp_known.length = 0;
		fp_known.kept = false;
		if (!fpt_stop) {
			finger.result = FINGER_R_NOT_QUIET;
			fpt_step(FPTEST_S_QUIET, FPTEST_FAILED);
			say("tee_probe: FINGERPRINT: the reader is never quiet: what it says about a finger is NOT to be believed\n");
		}
		return;
	}
	if (tries == 1) {
		fp_calibration_keep();
	} else if (!fp_known.kept) {
		fp_known.length = 0;    /* a finger was there around the time it was made */
	}
	fpt_step(FPTEST_S_QUIET, FPTEST_OK);
	fpt_step(FPTEST_S_TOUCH, FPTEST_NOW);
	if (fp_have()) {
		say("tee_probe: FINGERPRINT: a finger is saved since an earlier test (%u bytes)\n", fp_saved->length);
	}
	if ((fp_have() || fp_save(link)) && fpt.test != FPTEST_SAVE && !fpt_stop && !link->lost) {
		(void)fp_look_no_more(link);
		fp_know(link);
	}
	if (fpt.touches == 0 && !fpt_stop) {
		fpt_step(FPTEST_S_TOUCH, FPTEST_FAILED);
		say("tee_probe: FINGERPRINT: no touch felt\n");
	}
	(void)fp_look_no_more(link);
}

/* ---- the lock screen: the saved finger unlocks (docs/fingerprint-unlock.md) ---- */

#define UNLOCK_DARK_S           20u             /* the reader stays prepared this long after the screen went dark */
#define UNLOCK_FAILURES         3u              /* in a row: then not before the next wake or lock */

static void
unlock_wake(uint32_t *event)
{
	(void)thread_wakeup_prim(event, FALSE, THREAD_AWAKENED);
}

static uint32_t
ms_since(uint64_t from)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time() - from, &ns);
	return (uint32_t)(ns / NSEC_PER_MSEC);
}

/* The thread looks again now: a lock or an unlock, the switch, the panel's wake. */
static void
unlock_kick(void)
{
	__atomic_store_n(&unlock.kicked, 1, __ATOMIC_RELEASE);
	unlock_wake(&unlock.kicked);
}

/* The panel's driver, before its sleep-out: the reader takes about as long as the panel. */
void
hakios_exynos_finger_lit(void)
{
	__atomic_store_n(&unlock.lit_at, mach_absolute_time(), __ATOMIC_RELEASE);
	if (unlock.started) {
		unlock_kick();
	}
}

static void
unlock_wait(uint32_t ms)
{
	(void)assert_wait_timeout(&unlock.kicked, THREAD_UNINT, ms, NSEC_PER_MSEC);
	if (__atomic_exchange_n(&unlock.kicked, 0, __ATOMIC_ACQUIRE) != 0) {
		(void)clear_wait(current_thread(), THREAD_AWAKENED);    /* (asked for before this wait began) */
		return;
	}
	(void)thread_block(NULL);
	__atomic_store_n(&unlock.kicked, 0, __ATOMIC_RELEASE);
}

static bool
unlock_lit(void)
{
	uint64_t at = __atomic_load_n(&unlock.lit_at, __ATOMIC_ACQUIRE);

	return !hakios_panel_asleep() || (at != 0 && ms_since(at) < 1000);
}

/* For SpringBoard, which waits for it (unlock_sysctl_event()). */
static void
unlock_event(enum finger_event event)
{
	unlock.now.last = event;
	unlock.now.dark = hakios_panel_asleep() ? 1u : 0u;
	__atomic_store_n(&unlock.now.events, unlock.now.events + 1, __ATOMIC_RELEASE);
	unlock_wake(&unlock.now.events);
}

/*
 * A finger on the reader, screen on or off: this phone is opened by the saved finger alone, so a dark one in a pocket stays closed all the
 * same - a hand reaching in carries no saved finger, and a reader that keeps failing goes quiet until the screen lights again. False: over,
 * as the phone was unlocked in another way, a finger may not do it any more, or someone else wants the reader. In the dark this gives up
 * after a while and the thread at once starts a fresh look, so no one is held off the reader for long.
 */
static bool
unlock_wait_touch(void)
{
	uint64_t dark_since = 0;
	bool touched = false;

	unlock.rests = true;
	while (!touched && !fpt_stop && hakios_keystore_finger_may() == FINGER_M_YES) {
		if (unlock_lit()) {
			dark_since = 0;
		} else {
			dark_since = dark_since != 0 ? dark_since : mach_absolute_time();
		}
		touched = fp_interrupt(200);
		if (!touched && !unlock_lit() && ms_since(dark_since) > UNLOCK_DARK_S * 1000) {
			break;      /* this look saw nothing for a while in the dark: over, the thread at once starts a new one */
		}
	}
	unlock.rests = false;
	return touched;
}

/* The reader is prepared: every finger is looked at until the saved one comes, or it is over. As fp_know(), without its count. */
static void
fp_unlock(struct bio_link *link, uint64_t began)
{
	uint32_t code = 0, final, who, lost = 0;
	uint64_t touched;
	enum fp_doing now;

	if (!fp_look(link, FP_TO_KNOW)) {
		unlock.wrong = true;
		return;
	}
	unlock.ready_ms = ms_since(began);
	unlock.now.ready = 1;
	while (unlock_wait_touch()) {
		touched = mach_absolute_time();
		now = fp_do(link, FP_TO_KNOW, &code);
		if (now == FP_JUDGED) {
			who = code == 0 ? bio_get32(link->answer, FP_WHO) : 0;
			unlock.answer_ms = ms_since(touched);
			unlock.in_a_row = 0;
			if (who != 0 && hakios_keystore_finger_unlock()) {
				unlock.now.opened++;
				unlock.now.misses = 0;
				unlock_event(FINGER_E_OPENED);
			} else if (who == 0 && (code == 0 || code == FP_RET_NO_MATCH)) {
				unlock.now.missed++;
				unlock.now.misses = hakios_keystore_finger_miss();
				unlock_event(FINGER_E_OTHER);
			} else {
				unlock.unclear++;       /* not a good picture: nothing is counted and nothing said, as on an iPhone */
			}
			if (code == 0) {
				(void)fp_loop(link, "identify final", FP_CMD_IDENTIFY_FINAL, &final);
			}
			if (hakios_keystore_finger_may() != FINGER_M_YES) {
				break;
			}
		}
		for (int i = 0; i < 20 && !fpt_stop && (i < 2 || !fp_line()); i++) {
			IOSleep(50);
		}
		if (now == FP_LOOKS) {
			continue;
		}
		lost = now == FP_NEITHER ? lost + 1 : 0;
		if (link->lost || lost >= FP_KNOW_TRIES || !fp_look_no_more(link) || !fp_look(link, FP_TO_KNOW)) {
			unlock.wrong = !fpt_stop;
			break;
		}
	}
	unlock.now.ready = 0;
	(void)fp_look_no_more(link);
}

/* What it did since the start, at the end of a test. */
static void
unlock_tell(void)
{
	char line[128];
	uint32_t at = 0, n;

	if (!unlock.started) {
		say("tee_probe: LOCK SCREEN: the finger is not used there (switched off, or never asked for)\n");
		return;
	}
	say("tee_probe: LOCK SCREEN: %s, state %u; ready %u times (%u failed), the last after %u ms; opened %u times, another finger %u, "
	    "unclear %u; the last answer after %u ms\n", unlock.now.on ? "on" : "off", hakios_keystore_finger_may(), unlock.times, unlock.failed,
	    unlock.ready_ms, unlock.now.opened, unlock.now.missed, unlock.unclear, unlock.answer_ms);
	if (!unlock.wrong) {
		return;
	}
	say("tee_probe: LOCK SCREEN: the last time it failed, the end of it:\n");
	while (at < unlock.length) {
		for (n = 0; at < unlock.length && n + 1 < sizeof(line) && unlock.log[at] != '\n'; at++) {
			line[n++] = unlock.log[at];
		}
		at += at < unlock.length && unlock.log[at] == '\n';
		line[n] = 0;
		say("tee_probe:   | %s\n", line);
	}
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
		time_now();
		put32(MCI_FLAGS_TIMEOUT, ~0u);
		if (!call(yield ? "N_YIELD" : "N_SIQ", yield ? MC_SMC_N_YIELD : MC_SMC_N_SIQ, 0, 0, 0, answer, last) || answer[1] != 0) {
			say("tee_probe: it could not be given time (code %#llx)\n", answer[1]);
			return false;
		}
		__asm__ volatile ("dsb sy" ::: "memory");
	} while (get32(MCI_FLAGS_SCHEDULE) != 0 && mach_absolute_time() < deadline);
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
static void
android_start(void)
{
	static const uint8_t first[] = { TA_START_FIRST, TA_START_CRYPTO, TA_START_KEYMAN, TA_START_LAST };
	static bool done, open[sizeof(first)];
	unsigned int opened = 0;
	bool told = false;

	if (done) {
		goto say_which;
	}
	done = true;
	for (unsigned int i = 0; i < sizeof(first) && !fpt.broken && !fpt_stop; i++) {
		uint8_t *ta = NULL;
		uint32_t length = 0;

		if (session_open(first[i], 0, &ta, &length) != 0) {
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
		say("tee_probe: at the start of this boot: %s: %s\n", tee_allowed[first[i]].what, open[i] ? "opened" : "NOT opened");
	}
	say("tee_probe: PROTECTED STORAGE: %s, %u requests in this boot: %u read, %u refused, %u failed\n",
	    srpmb.given ? "listening" : "not listening", srpmb.asked, srpmb.passed, srpmb.refused, srpmb.failed);
	if (!told) {
		srpmb_tell("earlier", true);
	}
	say("tee_probe: %u of Android's %u start-up drivers opened\n", opened, (unsigned int)sizeof(first));
	/* theirs are not the test's reasons */
	fpt.code = 0;
	bzero(fpt.text, sizeof(fpt.text));
	if (fpt.broken) {
		why(0x40, "it stopped answering while Android's own drivers were opened");
	}
}

/* The driver was refused: is the application too? Its version number is another. Opened and closed, nothing asked of it. */
static void
refused_too(unsigned int which)
{
	uint8_t *ta = NULL;
	uint32_t length = 0, session;

	if (fpt.broken) {
		return;
	}
	session = session_open(which, 1, &ta, &length);
	say("tee_probe: %s: %s\n", tee_allowed[which].what, session != 0 ? "opened, though the driver was refused" : "not opened either");
	if (session != 0) {
		(void)session_close(session, ta, length);
	}
}

static void
fingerprint_reader(void)
{
	uint64_t began = mach_absolute_time();
	uint8_t *driver = NULL, *ta = NULL;
	uint32_t driver_length = 0, ta_length = 0, driver_session, code = 0;
	struct bio_link link = { .who = "FINGERPRINT", .slot = 1, .size = FP_BUFFER };
	bool closed, talks = false;

	fpt_step(FPTEST_S_POWER, FPTEST_NOW);
	if (!fp_finger_load()) {
		say("tee_probe: FINGERPRINT: no memory for a finger\n");
		fpt_step(FPTEST_S_POWER, FPTEST_FAILED);
		return;
	}
	say("tee_probe: FINGERPRINT: %s (its file when it was read last: %d, %u bytes)\n", fp_have() ? "a finger is kept" : "no finger is kept",
	    fp_file_error, fp_file_length);
	if (!fp_power(true)) {
		fpt_step(FPTEST_S_POWER, FPTEST_FAILED);
		return;
	}
	fpt_step(FPTEST_S_POWER, FPTEST_OK);
	fpt_step(FPTEST_S_DRIVER, FPTEST_NOW);
	driver_session = session_open(TA_FP_DRIVER, 0, &driver, &driver_length);
	if (driver_session == 0) {
		fpt_step(FPTEST_S_DRIVER, FPTEST_FAILED);
		say("tee_probe: FINGERPRINT: its secure driver was NOT opened\n");
		refused_too(TA_FP);
		goto off;
	}
	fpt_step(FPTEST_S_DRIVER, FPTEST_OK);
	fpt_step(FPTEST_S_APP, FPTEST_NOW);
	link.session = session_open(TA_FP, 1, &ta, &ta_length);
	if (link.session == 0) {
		fpt_step(FPTEST_S_APP, FPTEST_FAILED);
		say("tee_probe: FINGERPRINT: the driver opened, its application did NOT\n");
		(void)session_close(driver_session, driver, driver_length);
		goto off;
	}
	fpt_step(FPTEST_S_APP, FPTEST_OK);
	say("tee_probe: FINGERPRINT: the driver and the application are open\n");
	fpt_step(FPTEST_S_TALK, FPTEST_NOW);
	if (bio_link_open(&link)) {
		fp_request_type(link.request, FP_READER_ET510);
		if (bio_command(&link, "type check", FP_CMD_TYPE_CHECK, &code)) {
			say("tee_probe: FINGERPRINT: type check: returned %#x, answer %u: %s\n", code, bio_get32(link.answer, 4),
			    code == 0 ? "THE APPLICATION TALKS TO THE READER" : "the application does not accept the reader");
			talks = code == 0;
			fpt.code = code;
			fpt_step(FPTEST_S_TALK, talks ? FPTEST_OK : FPTEST_FAILED);
			/* (asked to prepare even when it did not accept the reader: the log then has its reason. The touch is not tried) */
			fpt_step(FPTEST_S_PREPARE, FPTEST_NOW);
			if (!fp_prepare(&link)) {
				if (!fpt_stop) {
					fpt_step(FPTEST_S_PREPARE, FPTEST_FAILED);
				}
			} else {
				fpt_step(FPTEST_S_PREPARE, FPTEST_OK);
				if (talks && unlock.busy) {
					fp_unlock(&link, began);
				} else if (talks && fpt.test == FPTEST_MATCH) {
					fp_match(&link);
				} else if (talks) {
					fp_touch(&link);
				}
			}
		}
	}
	if (!talks) {
		fpt_step(FPTEST_S_TALK, FPTEST_FAILED);
	}
	closed = session_close(link.session, ta, ta_length);
	bio_link_free(&link, closed);
	(void)session_close(driver_session, driver, driver_length);
off:
	(void)fp_power(false);
}

/*
 * All of it with one press ("Start test"): each stage only after the one before it went well, each with a line in the log, and at the end
 * how far it came. With any other test stage() only hands back what it is told.
 */
#define FINGER_STAGES   5u

static struct {
	bool on, failed;
	uint32_t done, of;
} stages;

static void
stages_begin(uint32_t test)
{
	stages.on = test == FPTEST_READER;
	stages.failed = false;
	stages.done = 0;
	stages.of = FINGER_STAGES;
}

static bool
stage(bool ok, const char *name, const char *wrong)
{
	int length = 0;

	if (!stages.on) {
		return ok;
	}
	if (stages.failed || fpt_stop) {
		return false;
	}
	if (ok) {
		stages.done++;
		say("tee_probe: STAGE %u OF %u PASSED: %s\n", stages.done, stages.of, name);
		return true;
	}
	stages.failed = true;
	wrong = wrong != NULL ? wrong : "it was stopped";
	while (length < 120 && wrong[length] != 0 && wrong[length] != '\n') {
		length++;
	}
	say("tee_probe: STAGE %u OF %u FAILED: %s. Why: %.*s\n", stages.done + 1, stages.of, name, length, wrong);
	return false;
}

/* the fingerprint's stages, told from what its test left behind */
static bool
stages_fingerprint(void)
{
	return stage(fpt.result[FPTEST_S_TALK] == FPTEST_OK, "Samsung's fingerprint software talks to the reader", "the lines above say") &&
	    stage(fpt.result[FPTEST_S_QUIET] == FPTEST_OK, "the reader is set up and quiet", "a finger was on it, or the lines above say") &&
	    stage(fp_have(), "a finger is saved", "it was not touched often enough, or the lines above say") &&
	    stage(finger.result == FINGER_R_KNOWN, "the saved finger is recognised", "no touch was the saved finger's") &&
	    stage(fp_refused != 0, "another finger is refused", "no other finger was tried: touch it with a different one too");
}

static void
stages_end(void)
{
	if (!stages.on) {
		return;
	}
	say("tee_probe: ALL STAGES: %s: %u of %u passed\n", fpt_stop ? "STOPPED BY YOU" : stages.done == stages.of ? "ALL PASSED" : "NOT FINISHED",
	    stages.done, stages.of);
	stages.on = false;
}

/*
 * The secure OS from wherever it is to its first round done, then the test: on core 0, watched, by the one that has tee_busy.
 * on: tee_probe's number.
 */
static void
tee_run(uint32_t on, unsigned int wait_s, unsigned int settle_s)
{
	uint64_t answer[4];
	thread_t thread;
	int other_core = -1, core0 = find_core0_soon(&other_core, wait_s);
	uint32_t generation;
	bool listens = false;

	if (core0 < 0 || other_core < 0) {
		say("tee_probe: no core reads MPIDR %#llx after %d s (another core: %d): NO CALL MADE\n", CORE0_MPIDR, wait_s, other_core);
		why(0x10, "%s was not found", core0 < 0 ? "processor core 0" : "a second processor core");
		return;
	}
	IOSleep(settle_s * 1000);
	generation = ++tee_generation;
	if (kernel_thread_start(watch_thread, (void *)(((uintptr_t)generation << 8) | (uint8_t)other_core), &thread) != KERN_SUCCESS) {
		say("tee_probe: the watching thread could not be started: NO CALL MADE\n");
		why(0x11, "the watching thread could not be started");
		return;
	}
	thread_deallocate(thread);
	if (on >= 6) {
		if (kernel_thread_start(srpmb_thread, (void *)(((uintptr_t)generation << 8) | (uint8_t)other_core), &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
			listens = true;
		} else {
			say("tee_probe: PROTECTED STORAGE: the listening thread could not be started\n");
		}
	}
	say("tee_probe: core 0 is the kernel's cpu %d; a call is watched from cpu %d, for %d s\n", core0, other_core, TEE_HANG_S);
	bind_to(core0);
	if (!tee_up && call("INFO", MC_FC_INFO, EXT_MCI_VERSION, 0, 0, answer, NULL) && on >= 2) {
		if (answer[1] == 0 && (answer[2] & 0xffffffffull) == STATE_NOT_INITIALIZED) {
			/* the fingerprint's own parts are the ones to open: no other is asked for first */
			if (listens) {
				srpmb_give();   /* as Android: before the secure OS is started */
			}
			tee_up = start() && on >= 3 && mcp_round(on < 6);
			if (!tee_up) {
				tee_lost();     /* it is started once a boot */
			}
		} else {
			say("tee_probe: code %#llx, state %#llx, not (0, 0): NO INIT\n", answer[1], answer[2]);
			why(0x12, "code %#llx, state %llu before it was started", answer[1], answer[2] & 0xffffffffull);
		}
	}
	if (on >= 6) {
		fpt_step(FPTEST_S_OS, tee_up ? FPTEST_OK : FPTEST_FAILED);
	}
	if (tee_up) {
		if (on == 4) {
			keymaster_test();
		} else if (on == 5) {
			fingerprint_round();
		}
		if (on >= 6) {
			android_start();
			if (fpt.broken) {
				fpt_step(FPTEST_S_OS, FPTEST_FAILED);
			}
		}
		if ((on == 6 || on == 9) && !fpt.broken) {
			fp_refused = 0;
			fingerprint_reader();
			if (fpt.test == FPTEST_READER) {
				(void)stages_fingerprint();
			}
		}
	}
	stages_end();
	srpmb_tell("the test", false);
	bind_to(-1);
	__atomic_store_n(&tee_finished, generation, __ATOMIC_RELEASE);
}

/* The application's record before a test. The caller has tee_busy. */
static void
fpt_begin(uint32_t test)
{
	fpt_stop = 0;
	fpt.stopped = fpt.touches = fpt.touching = fpt.code = 0;
	bzero(fpt.result, sizeof(fpt.result));
	bzero(fpt.text, sizeof(fpt.text));
	fpt.test = test;
	fpt.runs++;
	finger.job = test;
	finger.runs = fpt.runs;
	finger.phase = FINGER_P_OFF;
	finger.percent = finger.judged = finger.last_touch = finger.result = 0;
	fpt_log_end = 0;
	calls_logged = 0;
	fpt_step(FPTEST_S_OS, FPTEST_NOW);
	__atomic_store_n(&fpt.state, FPTEST_RUNNING, __ATOMIC_RELEASE);
}

static void
fpt_end(void)
{
	if (fpt.result[FPTEST_S_OS] == FPTEST_NOW) {
		fpt_step(FPTEST_S_OS, FPTEST_FAILED);
	}
	fpt.stopped = fpt_stop;
	finger.phase = FINGER_P_NONE;
	if (fpt.broken) {
		finger.result = FINGER_R_BROKEN;
	} else if (finger.result != FINGER_R_SAVED && finger.result != FINGER_R_KNOWN) {
		if (fpt_stop) {
			finger.result = FINGER_R_STOPPED;
		} else if (finger.result == FINGER_R_NONE) {
			finger.result = FINGER_R_FAILED;
		}
	}
	__atomic_store_n(&fpt.state, FPTEST_ENDED, __ATOMIC_RELEASE);
}

static void
tee_thread(void *arg, __unused wait_result_t wr)
{
	uint32_t on = (uint32_t)(uintptr_t)arg;

	if (on >= 6) {
		fpt_begin(FPTEST_READER);
	}
	tee_run(on, TEE_WAIT_S, TEE_SETTLE_S);
	if (on >= 6) {
		fpt_end();
	}
	say("tee_probe: done (%u): the driver's reading: x1 the return code (0 ok), x2 the state (0 not initialised, 1 bad init, "
	    "2 initialised, 3 halted), x3 the extended value (MCI's version); no more calls\n", on);
	__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
}

static void
fpt_thread(void *arg, __unused wait_result_t wr)
{
	uint32_t test = (uint32_t)(uintptr_t)arg;

	say("tee_probe: asked by an application: %s\n", test == FPTEST_SAVE ? "a finger saved" :
	    test == FPTEST_KNOW || test == FPTEST_MATCH ? "is it the saved finger" : "the fingerprint reader");
	tee_run(6, FPT_WAIT_S, 0);
	unlock_tell();
	fpt_end();
	say("tee_probe: the application's test is over%s\n", fpt.broken ? ": no other before a restart" : "");
	__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
}

/* One time at the lock screen, with tee_busy: the reader on, until it is over. The last test's record, which an application may show, stays. */
static void
unlock_once(void)
{
	static struct hakios_fptest_status test;
	static struct hakios_finger_status page;
	uint32_t broken;

	test = fpt;
	page = finger;
	unlock.wrong = false;
	unlock.length = 0;
	fpt_stop = 0;
	fpt.test = 0;
	fpt.code = 0;
	calls_logged = TEE_LOG_CALLS;
	stages.on = false;
	bzero(fpt.result, sizeof(fpt.result));
	unlock.times++;
	__atomic_store_n(&unlock.busy, true, __ATOMIC_RELEASE);
	tee_run(9, 2, 0);
	__atomic_store_n(&unlock.busy, false, __ATOMIC_RELEASE);
	broken = fpt.broken;
	if (!fpt_stop && (broken || fpt.result[FPTEST_S_PREPARE] != FPTEST_OK)) {
		unlock.wrong = true;
	}
	fpt = test;
	fpt.broken = broken;
	finger = page;
	if (unlock.wrong) {
		unlock.failed++;
		unlock.in_a_row++;
		__atomic_store_n(&unlock.broke_at, mach_absolute_time(), __ATOMIC_RELEASE);
		unlock_tell();      /* so the diagnosis is seen on a boot without tee_probe too */
	}
}

#define UNLOCK_LOOKS    60u             /* times, 2 s apart, for the file of the saved finger */
static uint32_t unlock_looks;

/* enum finger_may, in words, for the thread's log. */
static const char *const finger_may_names[] = {
	"yes: looking",
	"no: the phone is not locked",
	"no: unlocking is off",
	"no: no finger is saved",
	"no: there is no passcode here",
	"no: the passcode first since the start or the switch",
	"no: the finger was saved since the passcode last",
	"no: too many other fingers",
	"no: too long since the passcode",
	"no: a passcode is being tried"
};

static const char *
finger_may_name(int may)
{
	return (unsigned)may < sizeof(finger_may_names) / sizeof(finger_may_names[0]) ? finger_may_names[may] : "an unknown reason";
}

static void
unlock_thread(__unused void *arg, __unused wait_result_t wr)
{
	for (;;) {
		uint32_t free = 0, wait = 600 * 1000;   /* so long at the most: then what a finger may no longer open is wiped */
		uint64_t lit_at = __atomic_load_n(&unlock.lit_at, __ATOMIC_ACQUIRE);
		int may;

		if (!unlock.loaded) {
			if (__atomic_compare_exchange_n(&tee_busy, &free, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
				unlock.loaded = fp_finger_load();
				__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
			}
			if (!unlock.loaded) {
				unlock_wait(1000);
				continue;
			}
			hakios_keystore_finger_set(unlock.now.on, fp_have(), false);
		} else if (!fp_sure && unlock_looks < UNLOCK_LOOKS &&
		    __atomic_compare_exchange_n(&tee_busy, &free, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
			/* the file may not be there yet so soon after the start */
			unlock_looks++;
			(void)fp_finger_load();
			__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
			free = 0;
		}
		may = hakios_keystore_finger_may();
		unlock.now.may = (uint32_t)may;
		{
			static int told = -1;   /* -1 so the first reading is told too: what this boot can do with the finger */
			int now = may != FINGER_M_YES ? may : fpt.broken ? 100 : unlock.in_a_row >= UNLOCK_FAILURES ? 101 : 102;

			if (now != told) {
				say("hakios: finger: thread sees %s\n", now == 100 ? "the secure OS is broken: nothing will be asked" :
				    now == 101 ? "too many failed sessions: waiting for a light or two dark minutes" :
				    now == 102 ? "the finger may open: looking" : finger_may_name(now));
				told = now;
			}
		}
		if (may == FINGER_M_BUSY) {
			wait = 100;
		} else if (may == FINGER_M_YES && !fpt.broken && unlock.in_a_row < UNLOCK_FAILURES) {
			/* the screen off as well: the saved finger opens a dark phone, and SpringBoard lights it when it hears */
			if (__atomic_compare_exchange_n(&tee_busy, &free, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
				unlock_once();
				__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
			}
			wait = 500;             /* and whoever waits for the reader (fpt_sysctl()) has it first */
		}
		if (unlock.in_a_row >= UNLOCK_FAILURES) {
			wait = 60 * 1000;
		}
		if (!fp_sure && unlock_looks < UNLOCK_LOOKS) {
			wait = MIN(wait, 2000);
		}
		unlock_wait(wait);
		if (unlock.in_a_row >= UNLOCK_FAILURES &&
		    (lit_at != __atomic_load_n(&unlock.lit_at, __ATOMIC_ACQUIRE) || ms_since(unlock.broke_at) > 120 * 1000)) {
			unlock.in_a_row = UNLOCK_FAILURES - 1;  /* the screen was lit again, or two dark minutes went by: once more */
		}
	}
}

/* SpringBoard's, for the switch and for what happens at the lock screen. It unlocks nothing: that is done in here, before it hears of it. */
static const char *const unlock_programs[] = { "/System/Library/CoreServices/SpringBoard.app/SpringBoard", NULL };

static int
unlock_sysctl(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	int value = (int)unlock.now.on, error;
	uint32_t started = 0;
	thread_t thread;
	static uint32_t start;

	error = sysctl_io_number(req, value, sizeof(value), &value, NULL);
	if (error != 0 || req->newptr == 0) {
		return error;
	}
	if ((error = hakios_dev_open_check("kern.hakios.finger_unlock", unlock_programs)) != 0) {
		return error;
	}
	if (value != 0 && value != 1) {
		return EINVAL;
	}
	unlock.now.on = (uint32_t)value;
	if (value != 0 && __atomic_compare_exchange_n(&start, &started, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
		if (kernel_thread_start(unlock_thread, NULL, &thread) != KERN_SUCCESS) {
			start = 0;
			unlock.now.on = 0;
			return EAGAIN;
		}
		thread_deallocate(thread);
		unlock.started = true;
		hakios_keystore_finger_watch(unlock_kick);
	}
	if (unlock.loaded) {
		hakios_keystore_finger_set(value != 0, fp_have(), false);
	}
	unlock_kick();
	return 0;
}

/* struct hakios_finger_unlock. Given the number of the last event seen, it answers when there is a newer one, or after half a minute. */
static int
unlock_sysctl_event(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	struct hakios_finger_unlock now;
	uint32_t seen = 0;
	int error;

	if (req->newptr != 0) {
		if ((error = hakios_dev_open_check("kern.hakios.finger_event", unlock_programs)) != 0 ||
		    (error = SYSCTL_IN(req, &seen, sizeof(seen))) != 0) {
			return error;
		}
		(void)assert_wait_timeout(&unlock.now.events, THREAD_ABORTSAFE, 30, NSEC_PER_SEC);
		if (__atomic_load_n(&unlock.now.events, __ATOMIC_ACQUIRE) != seen) {
			(void)clear_wait(current_thread(), THREAD_AWAKENED);
		} else if (thread_block(NULL) == THREAD_INTERRUPTED) {
			return EINTR;
		}
	}
	unlock.now.may = (uint32_t)hakios_keystore_finger_may();
	now = unlock.now;
	return SYSCTL_OUT(req, &now, sizeof(now));
}

void
hakios_exynos_tee_init(void)
{
	uint32_t on = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("tee_probe", &on, sizeof(on)) || (on < 1 || on > 6)) {
		return;
	}
	say("tee_probe=%u: %s, once core 0 is the kernel's\n", on, on == 1 ? "one read-only MC_FC_INFO" : on == 2 ? "MC_FC_INFO, then the start" : on == 3 ? "the start, then one MCP round" : on == 4 ? "the start, one MCP round, keymaster's test" : on == 5 ?
	    "the start, one MCP round, the fingerprint reader's two parts opened" : "the fingerprint reader powered and prepared");
	tee_busy = 1;
	if (kernel_thread_start(tee_thread, (void *)(uintptr_t)on, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		tee_busy = 0;
		say("tee_probe: the thread could not be started: NO CALL MADE\n");
	}
}

/* The names of hakios.fptest.h, and who may write: the Fingerprint application and Settings. */
static const char *const fpt_programs[] = { "/Applications/HakiosFingerprint.app/HakiosFingerprint",
	                                    "/Applications/Preferences.app/Preferences", NULL };
/* and for FPTEST_MATCH, and to end it */
static const char *const match_programs[] = { "/System/Library/Frameworks/LocalAuthentication.framework/Support/coreauthd", NULL };

static int
fpt_sysctl(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	int value = __atomic_load_n(&fpt.state, __ATOMIC_ACQUIRE) == FPTEST_RUNNING ? (int)fpt.test : 0, error;
	uint32_t free = 0;
	thread_t thread;

	error = sysctl_io_number(req, value, sizeof(value), &value, NULL);
	if (error != 0 || req->newptr == 0) {
		return error;
	}
	if ((error = hakios_dev_open_check("kern.hakios.fptest", value == FPTEST_MATCH ||
	    (value == FPTEST_STOP && fpt.test == FPTEST_MATCH) ? match_programs : fpt_programs)) != 0) {
		return error;
	}
	if (value == FPTEST_STOP) {
		fpt_stop = 1;
		return 0;
	}
	if (value != FPTEST_READER && value != FPTEST_SAVE && value != FPTEST_KNOW && value != FPTEST_FORGET && value != FPTEST_MATCH) {
		return EINVAL;
	}
	/* the lock screen's time with the reader may not be over yet: it is ended */
	for (int i = 0; !__atomic_compare_exchange_n(&tee_busy, &free, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED); i++, free = 0) {
		if (!__atomic_load_n(&unlock.busy, __ATOMIC_ACQUIRE) || i >= 400) {
			return EBUSY;
		}
		fpt_stop = 1;
		IOSleep(10);
	}
	if (!fp_finger_load()) {
		error = ENOMEM;
	} else if (value == FPTEST_FORGET) {
		error = fp_finger_keep(0);
	} else if (value == FPTEST_SAVE && fp_have()) {
		error = EEXIST;
	} else if ((value == FPTEST_KNOW || value == FPTEST_MATCH) && !fp_have()) {
		error = ENOENT;
	} else if (value == FPTEST_MATCH && hakios_keystore_finger_may() != FINGER_M_NOT_LOCKED) {
		error = EPERM;
	}
	if (error != 0 || value == FPTEST_FORGET) {
		__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
		return error;
	}
	if (fpt.broken) {
		__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
		return EPIPE;
	}
	fpt_begin((uint32_t)value);
	stages_begin((uint32_t)value);
	if (kernel_thread_start(fpt_thread, (void *)(uintptr_t)value, &thread) != KERN_SUCCESS) {
		stages.on = false;
		fpt_end();
		__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
		return EAGAIN;
	}
	thread_deallocate(thread);
	return 0;
}

static uint32_t
fpt_ms_left(void)
{
	uint64_t ends = __atomic_load_n(&fpt_touch_ends, __ATOMIC_ACQUIRE), time = mach_absolute_time(), ns = 0;

	if (ends > time) {
		absolutetime_to_nanoseconds(ends - time, &ns);
	}
	return (uint32_t)(ns / NSEC_PER_MSEC);
}

static int
fpt_sysctl_status(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	struct hakios_fptest_status now = fpt;

	now.touch_ms_left = fpt_ms_left();
	return SYSCTL_OUT(req, &now, sizeof(now));
}

static int
fpt_sysctl_finger(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	uint32_t state = __atomic_load_n(&fpt.state, __ATOMIC_ACQUIRE);         /* before the rest: ended means the result is there */
	struct hakios_finger_status now = finger;
	uint32_t free = 0;

	/* nothing ran yet: is one saved since an earlier start? */
	if (!fp_sure && __atomic_compare_exchange_n(&tee_busy, &free, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
		(void)fp_finger_load();
		__atomic_store_n(&tee_busy, 0, __ATOMIC_RELEASE);
	}
	now.state = state;
	now.ms_left = fpt_ms_left();
	now.saved = fp_have();
	return SYSCTL_OUT(req, &now, sizeof(now));
}

/* What the lock screen's thread said while it worked: say() keeps it here instead of the console, while unlock.busy. */
static int
unlock_sysctl_log(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	char line[UNLOCK_LOG + 1];
	uint32_t length = unlock.length;

	if (length > UNLOCK_LOG) {
		length = UNLOCK_LOG;
	}
	memcpy(line, unlock.log, length);
	line[length] = '\0';
	return SYSCTL_OUT(req, line, length + 1);
}

static int
fpt_sysctl_log(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	uint32_t end = __atomic_load_n(&fpt_log_end, __ATOMIC_ACQUIRE), at = end % FPTEST_LOG;
	int error = 0;

	if (end > FPTEST_LOG) {
		error = SYSCTL_OUT(req, fpt_log + at, FPTEST_LOG - at);
	}
	return error != 0 ? error : SYSCTL_OUT(req, fpt_log, at);
}

SYSCTL_DECL(_kern_hakios);
SYSCTL_PROC(_kern_hakios, OID_AUTO, fptest, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN, NULL, 0,
    fpt_sysctl, "I", "the Galaxy S9's fingerprint test: 1 the reader, 3 to 5 a saved finger, 7 a finger for Touch ID's window, 0 stop (hakios.fptest.h)");
SYSCTL_PROC(_kern_hakios, OID_AUTO, finger_status, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, NULL, 0,
    fpt_sysctl_finger, "S,hakios_finger_status", "how far saving or recognising a finger is");
SYSCTL_PROC(_kern_hakios, OID_AUTO, finger_unlock, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN, NULL, 0,
    unlock_sysctl, "I", "1: the saved finger unlocks at the lock screen (SpringBoard writes it: docs/fingerprint-unlock.md)");
SYSCTL_PROC(_kern_hakios, OID_AUTO, finger_event, CTLTYPE_OPAQUE | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN, NULL, 0,
    unlock_sysctl_event, "S,hakios_finger_unlock", "what the finger did at the lock screen");
SYSCTL_PROC(_kern_hakios, OID_AUTO, finger_log, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_ANYBODY | CTLFLAG_KERN, NULL, 0,
    unlock_sysctl_log, "A", "what the lock screen's fingerprint thread said while it looked");
SYSCTL_PROC(_kern_hakios, OID_AUTO, fptest_status, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, NULL, 0,
    fpt_sysctl_status, "S,hakios_fptest_status", "how far the fingerprint test is");
SYSCTL_PROC(_kern_hakios, OID_AUTO, fptest_log, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED | CTLFLAG_KERN, NULL, 0,
    fpt_sysctl_log, "A", "what the fingerprint test said");
