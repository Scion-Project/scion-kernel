/*
 * hakios.ufs_internal.h: what the UFS storage driver's block-layer files share (hakios.ufs*.c): the loader's page, the partitions, the state and the functions they share. Not an interface: hakios.ufshc.h and sys/hakios.input.h are.
 */
#ifndef _HAKIOS_UFS_INTERNAL_H_
#define _HAKIOS_UFS_INTERNAL_H_
/*
 * The phone's storage: one block device and one character device for every GPT partition of its
 * UFS (/dev/ufs_NAME and /dev/rufs_NAME, NAME as the partition table has it). Read only, but for
 * the one place the data of Darwin lives (ufs_write=1, below).
 *
 * There is no UFS driver here, and none is needed. UEFI never exits on this port: Qualcomm's own
 * UFS driver (UFSDxe) has brought up the controller, its PHY, its clocks and power, and stays
 * resident, and xnuloader keeps serving the kernel from core 0 while the kernel runs on another
 * core (it already does for the battery). So with ufs=2 on its command line the loader publishes a
 * page (ufs_shared_pa=) with the table of partitions, a request and an answer, and a buffer; this
 * driver writes a request -- which partition, which blocks -- and core 0 reads them with that
 * driver's ReadBlocks into the buffer (xnuloader/loader.c, block_poll). Nothing in this kernel
 * touches the storage controller.
 *
 * Read only wherever a write could do harm, by construction. The block devices never write: the
 * strategy routine refuses, so no filesystem mounted from one can write, and opening one for
 * writing is refused. With ufs_write=1 one character device alone takes writes -- /dev/rufs_darwin,
 * the port's own partition -- and in it only whole blocks from UFS_WRITE_FIRST on, past the Darwin
 * volume and both cryptexes that the build writes from the computer (tools/darwin-write.py); that
 * is where the data volume of Darwin is kept between runs (userland/src/var_store.c). The partition
 * has to be the one the port was set up with (its name, size, place and logical unit here; its
 * GUIDs as well on the loader's side), and the loader refuses the same things over again and reads
 * every write back before it answers. Without ufs_write=1 nothing writes at all.
 *
 * One request at a time (the page has one), so requests are serialized by a mutex and split into
 * pieces of the buffer's size. The kernel writes only the request's cache lines and core 0 only
 * the answer's (see the loader), both through a mapping that does not cache here, so neither side
 * ever overwrites the other's. The data buffer, which only core 0's reads fill, is mapped cacheable
 * and the part of it an answer covers is invalidated here before it is copied out.
 *
 * The data volume of Darwin (HFS Plus, built into this kernel: bsd/hfs) is /dev/ufs_darwin_data: darwin from
 * UFS_WRITE_FIRST to its end, a block device of its own that reads and writes, there with ufs_write=1 only. A port
 * with no darwin has its loader offer one partition of its own instead, named in the loader's platform (the Galaxy
 * S9's USERDATA, given up to Darwin; UFS_DATA_PART here): all of it is the data volume, /dev/ufs_USERDATA_data, from
 * its first block, and the same rules hold for it as for darwin (see ufs_write_first). Its
 * writes go the same way as /dev/rufs_darwin's -- through the loader, which flushes and reads every one back before it
 * answers -- so a write that has come back is on the flash, which is what the file system's journal counts on. The
 * one and the other are not used in the same run: once the data volume has been opened for writing, the packed store
 * (var_store) is refused, and while a saver holds the store the data volume does not open for writing.
 *
 * ufs_check=1 reads, once at start, the partitions there are images of in the ROM's
 * firmware-update/ (bluetooth, xbl, tz, ...) through the same path and prints an FNV-1a hash of
 * as many bytes as each image has: tools/ufs-survey.py compares those with the images and with
 * what the loader read itself before the kernel started.
 *
 * ufs_native=4 (own mode): no loader page at all. This kernel's own driver (hakios.ufshc.c) has
 * the controller for the run -- QEMU's -device ufs, or the SoC's ufs_native_soc= names -- and
 * this file reads each logical unit's GPT itself (checked as ShengUfs checks it: the header's
 * signature, revision, size and CRC, the entries' CRC, the usable range, every partition inside
 * it, none overlapping another, no name twice) and makes the same /dev/ufs_NAME and /dev/rufs_NAME
 * of every partition. The table is kept in a struct loader_block of this kernel's own, so that
 * everything below reads it as it reads the loader's. ufs_native=5 only looks (hakios.ufshc.c);
 * ufs_native_step=1..4 stops the driver at a step of its bring-up (look, the link, NOP OUT, READ
 * CAPACITY) with nothing read here, 5 (QEMU's and the POCO's default; the S9's is 1) goes on to
 * LBA 0 and the GPTs.
 *
 * Writes in own mode go to one partition only, the one ufs_native_write=NAME names, through its
 * character device /dev/rufs_NAME, in whole blocks, and only if NAME is not one that must never be
 * written (ufs_never_written, hakios.ufs_wfilter.h: the S9's EFS, SEC_EFS, BOOT, RECOVERY, PARAM and the rest of its
 * boot chain and device-unique data, the POCO's modem file systems and boot images, any name with
 * "efs" in it) and its unit is neither a boot unit nor write protected. The controller's driver is
 * told the partition's blocks (ufshc_open_window) and refuses any write outside them on its own.
 * Closing the device synchronizes the device's cache. ufs_native_test=1 tries all of it at start:
 * refusals that must happen, and a write, read back and put back as it was, at three places of
 * the partition.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <os/atomic_private.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <miscfs/devfs/devfs.h>
#include <pexpert/pexpert.h>
#include <sys/buf.h>
#include <sys/conf.h>
#include <sys/disk.h>
#include <sys/errno.h>
#include <sys/systm.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/uio.h>
#include <sys/hakios.input.h>
#include <libkern/crc.h>
#include <stdarg.h>
#include <vm/memory_types.h>
#include "hakios.ufshc.h"
#include "hakios.ufs_wfilter.h"
#include "hakios.ufs_gpt.h"
#include "hakios.ufs_filevol.h"
#include <sys/hakios.xnu.h>

extern int sync_internal(void);          /* bsd/vfs/vfs_syscalls.c: a shutdown's sync, bounded */

/* the page the loader publishes: the same layout as struct loader_block in xnuloader/loader.c */
#define BLOCK_MAGIC        0x4b434f4c42574452ULL       /* "RDWBLOCK" */
#define BLOCK_VERSION      3
#define BLOCK_MAX_PARTS    160
#define BLOCK_MAX_UNITS    16
#define BLOCK_PART_UNIT    1u                          /* a whole logical unit, not a partition */
#define BLOCK_OP_READ      0u
#define BLOCK_OP_WRITE     1u
#define BLOCK_OP_WRITE_FAST 2u                         /* written only: the data volume's (the loader, BLOCK_OP_WRITE_FAST) */
#define BLOCK_OP_FLUSH     3u
#define BLOCK_CAN_FAST     1u

/*
 * Where a write may go, and nowhere else: darwin, the port's own 20 GiB at the end of logical
 * unit 0, and in it only past what the build puts there from the computer -- the Darwin volume
 * (blocks 0..1374207) and the two cryptexes behind it (..2042367). The loader keeps the same
 * bounds and checks the partition's type besides (xnuloader/loader.c, BLOCK_WRITE_FIRST). Where darwin
 * begins and its exact size are the phone's (tools/userdata-carve.py puts it after userdata, whatever
 * that is): at least the layout's 20 GiB.
 */
#define UFS_WRITE_FIRST    2042368ULL                  /* darwin's blocks of 4096 */
#define UFS_DARWIN_MIN     5242875ULL                  /* the first phone's darwin, in blocks of 4096 */
/*
 * The only other partition a write may reach: the Galaxy S9's USERDATA (Android's data, given up), when the loader
 * offers it (its platform names it: xnuloader/loader.c, data_part) and from its first block -- nothing of the
 * port's is in it. A partition, not a unit; the first unit; blocks of 4096; at least 1 GiB.
 */
#define UFS_DATA_PART      "USERDATA"
#define UFS_DATA_PART_MIN  262144ULL                   /* blocks of 4096: 1 GiB */

struct loader_block_part {
	char name[36];
	uint32_t block_size;
	uint64_t blocks;
	uint64_t start_lba;            /* where it begins on its unit, in the unit's blocks */
	uint16_t unit;                 /* the unit it is on, its number among the units; 0xffff: not known */
	uint8_t lun;                   /* a unit's logical unit number as its device path says; 0xff: it does not */
	uint8_t flags;                 /* BLOCK_PART_UNIT */
	uint32_t reserved;
};

struct loader_block {
	uint64_t magic;
	uint32_t version, size;
	uint32_t parts, buffer_size;
	uint64_t buffer_pa;
	/*
	 * Which partition the loader will take writes for this run (its index plus one; 0: none) and
	 * from which of its blocks. They sit in what was padding, so the page is the size and the
	 * version it was and one phone goes on being shared: a loader built before writes existed
	 * leaves them zero, which is no write, and a kernel built before them leaves ask.op zero,
	 * which is a read.
	 */
	uint32_t write_part_plus_one;
	uint32_t write_caps;                   /* BLOCK_CAN_FAST; zero from a loader that has only BLOCK_OP_WRITE */
	uint64_t write_first;
	struct {
		volatile uint32_t request;
		uint32_t part;
		uint64_t lba, count;
		uint32_t op;                   /* BLOCK_OP_READ, BLOCK_OP_WRITE */
		uint32_t reserved;
	} ask __attribute__((aligned(128)));
	struct {
		volatile uint32_t answered;
		uint32_t reserved;
		int64_t status;
		uint64_t served, failed, bytes, ticks;
	} answer __attribute__((aligned(128)));
	struct loader_block_part part[BLOCK_MAX_PARTS] __attribute__((aligned(128)));
	/* the loader's offer of an area for this kernel's own transfer request list, and UEFI's list */
	struct {
		uint64_t hc_pa;
		uint64_t area_pa;
		uint32_t area_size, ucd_offset, ucd_size, slots;
		uint32_t uefi_utrlba, uefi_utrlbau;
	} native __attribute__((aligned(128)));
	struct {
		volatile uint32_t take_back;   /* the loader's: it takes the controller back, send nothing more */
	} loader_native __attribute__((aligned(128)));
	struct {
		volatile uint32_t list_in;     /* this kernel's: its list is in */
		uint32_t switched_in, switched_out;
		volatile uint32_t cnr_at_switch;       /* UTRLCNR when its list went in (for the loader's take-back) */
	} kernel_native __attribute__((aligned(128)));
};


#define UFS_PAGE           0x4000UL
#define UFS_TIMEOUT_MS     20000        /* core 0 answers in well under a second; this is for a dead loader */

/*
 * core0=1 (patch 1513, osfmk/arm64/psci_smp.c): once this kernel's own driver has the controller (ufs=3's switch) the
 * loader's core is asked for, and once it is the kernel's, nothing is asked of the loader any more.
 */
extern void hakios_loader_core_take(void);
extern int hakios_loader_core_taken(void);


/*
 * This kernel's own UFS driver (hakios.ufshc.c), with ufs_native=1: each partition's logical
 * unit and where it begins there, in bytes; reads go that way unless it fails, and then through
 * the loader again. While its list is in the controller the loader is asked for nothing.
 */

/* ufs=3 (below: ufs_nufs_start) */
int ufs_nufs_failed(const char *name, uint64_t offset, int error);
void nufs_say(const char *format, ...) __printflike(1, 2);
int ufs_nufs_write(uint32_t part, uint64_t offset, const uint8_t *src, uint64_t len);

/*
 * ufs=3: what the run did, kept in memory and said as a summary (hakios_ufs_summary): when the USB console comes up,
 * on its "ufs", every 30 s with fps_log=1 or ufs_native_log=1, and at the end of the run (into the kernel's log, and
 * the last lines of the loader's). Only counted here: nothing of it decides anything.
 */
struct nufs_summary {
	uint32_t step;                  /* the last step begun (1-5); 0: not started */
	int selftest, fences, soak;     /* 0 not run, 1 passed, -1 failed */
	uint32_t fences_tried;
	char why[240];                  /* why not native: the first reason given */
	uint64_t reads_native, reads_loader, read_errors, read_bytes, refused;
	char refusal[3][100];           /* the first three refusals */
};
void nufs_refused(const char *format, ...) __printflike(1, 2);
void nufs_why(const char *why);
const char *nufs_pname(uint32_t part);

/* own mode (ufs_native=4): the table is this kernel's, the loader serves nothing */

/* One writer at a time; never held while the mailbox is, nor while user memory is touched. */

/*
 * Saving the data volume without being asked (userland/src/var_store.c).
 *
 * The volume is packed and written by a program, not by this kernel, so the kernel's part is to
 * say when and to let only one program at a time do it:
 *
 *   kern.hakios.var_save   the handshake. The saver writes VAR_SAVE_IDLE when it starts and is
 *                           then the one that will be asked; on the orderly way back to the loader
 *                           (loader_return_after expired, or "xl stop") the kernel writes
 *                           VAR_SAVE_WANTED and waits, and the saver writes VAR_SAVE_DONE when the
 *                           volume is in the flash. Nobody registered: nothing is asked and
 *                           nothing waited for, so a run without a saver returns as it always did.
 *                           A panic does not come this way at all -- there is no program left to
 *                           ask -- and then the store simply keeps what it had.
 *   kern.hakios.var_busy   the claim. A write to /dev/rufs_darwin is refused unless the writer
 *                           holds it, so two savers cannot interleave into one slot. It is held by
 *                           process number, and a claimant may take it from a process that is gone
 *                           (a saver killed in the middle leaves no lock behind for the rest of the
 *                           run). What the one that was killed half-wrote is not lost either: the
 *                           slot it was writing is not the one holding the newest good archive.
 */
#define VAR_SAVE_NONE      0
#define VAR_SAVE_IDLE      1
#define VAR_SAVE_WANTED    2
#define VAR_SAVE_DONE      3
#define VAR_SAVE_MS        20000        /* at most this long on the way out (var_save_ms=N) */


/* ufs_write=1 and the one partition it is for: everything else answers EROFS as it always did */
/* its size when it was chosen: a write is bounded by this and by what the loader's table says now, the smaller */

/* /dev/ufs_darwin_data: the minor number past every partition's, and the block size it is counted in */
#define UFS_DATA_MINOR     BLOCK_MAX_PARTS

SYSCTL_DECL(_kern_hakios);

/* The handshake: 1 to register as the saver, 3 to say the volume is in the flash. 2 is the kernel's. */

struct ufs_span {
	uint32_t part;
	uint64_t offset, len;
};

#define UFS_CMP_BUFFER      (32u << 20)

#define NUFS_SPOTS         3u                   /* first, middle, last block of each partition */

struct nufs_unit {
	uint32_t part;                          /* the loader's entry for the whole unit */
	uint8_t lun;                            /* this kernel's logical unit; 0xff: none (not read, never written) */
	bool gpt;
	uint32_t head, backup;                  /* blocks kept: [0, head) and [alt_elba, alt] */
	uint64_t elba, tblocks, alt, alt_elba, first, last;
	uint32_t count;
	uint8_t *ref, *bref;                    /* through the loader */
};

#define NUFS_SPOTS_SIZE         ((vm_size_t)BLOCK_MAX_PARTS * NUFS_SPOTS * 4096)

/* state shared between the files */
extern volatile struct loader_block *ufs_page;
extern uint8_t *ufs_buffer;
extern uint32_t ufs_buffer_size, ufs_parts, ufs_seq;
extern int ufs_bmajor, ufs_cmajor;
extern bool ufs_ready, ufs_dead;
extern uint64_t ufs_requests, ufs_errors, ufs_bytes, ufs_wait_us;
extern uint64_t ufs_copy_us;
extern uint8_t ufs_lun[BLOCK_MAX_PARTS];
extern uint64_t ufs_lun_offset[BLOCK_MAX_PARTS];
extern bool ufs_native_mapped;
extern uint32_t ufs_native_luns;
extern volatile bool ufs_native_on;
extern uint64_t ufs_native_fallbacks, ufs_mailbox_refused;
extern bool ufs_nufs;
extern volatile bool ufs_nufs_on;
extern bool ufs_nufs_ro;
extern uint64_t ufs_nufs_unmapped, ufs_nufs_verify_bad;
extern struct nufs_summary nufs_sum;
extern bool ufs_own;
extern int ufs_own_write_part;
extern bool ufs_native_ro_present;
extern uint32_t ufs_native_ro_value;
extern bool ufs_filevol_selected;
extern lck_grp_t ufs_lck_grp;
extern lck_mtx_t ufs_lock;
extern lck_mtx_t ufs_write_mtx;
extern int ufs_var_busy_pid;
extern int ufs_write_part;
extern uint64_t ufs_write_first;
extern uint64_t ufs_write_boot_blocks;
extern uint32_t ufs_write_boot_bs;
extern uint64_t ufs_writes, ufs_write_bytes, ufs_write_errors, ufs_write_refused;
extern uint32_t ufs_data_bsize;
extern bool ufs_data_used;
extern const struct bdevsw ufs_bdevsw;
extern const struct cdevsw ufs_cdevsw;
extern uint8_t *ufs_cmp_x, *ufs_cmp_y;
extern uint64_t ufs_cmp_mailbox_ns, ufs_cmp_native_ns, ufs_cmp_bytes, ufs_cmp_spans, ufs_cmp_differ, ufs_cmp_failed;
extern struct nufs_unit ufs_nufs_units[BLOCK_MAX_UNITS];
extern uint32_t ufs_nufs_nunits;
extern uint8_t *ufs_nufs_spots;

/* functions shared between the files */
int ufs_sysctl_var_busy(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req);
int ufs_request(uint32_t op, uint32_t part, uint64_t lba, uint64_t count, uint8_t *dst, const uint8_t *src);
void hakios_ufs_report(const char *when);
uint64_t ufs_part_bytes(uint32_t part);
int ufs_read_mailbox(uint32_t part, uint64_t offset, uint8_t *dst, uint64_t len);
int ufs_read_native(uint32_t part, uint64_t offset, uint8_t *dst, uint64_t len);
int ufs_native_in(bool prove);
int ufs_native_out(const char *why);
int ufs_read(uint32_t part, uint64_t offset, uint8_t *dst, uint64_t len);
int ufs_write(uint32_t op, uint32_t part, uint64_t offset, const uint8_t *src, uint64_t len);
void ufs_write_restore(void);
bool ufs_is_data(dev_t dev);
uint64_t ufs_data_bytes(void);
uint32_t ufs_data_op(void);
void ufs_data_strategy(buf_t bp);
int ufs_data_ioctl(u_long cmd, caddr_t data);
int ufs_open(dev_t dev, int flags, __unused int devtype, __unused proc_t p);
int ufs_copen(dev_t dev, int flags, int devtype, proc_t p);
int ufs_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused proc_t p);
int ufs_cclose(dev_t dev, int flags, int devtype, proc_t p);
void ufs_strategy(buf_t bp);
int ufs_ioctl(dev_t dev, u_long cmd, caddr_t data, __unused int fflag, __unused proc_t p);
int ufs_psize(dev_t dev);
int ufs_cread(dev_t dev, struct uio *uio, __unused int ioflag);
int ufs_own_cwrite(uint32_t part, struct uio *uio);
bool ufs_own_writes(uint32_t part);
int ufs_cwrite(dev_t dev, struct uio *uio, __unused int ioflag);
void ufs_check(void *arg, __unused wait_result_t wr);
void ufs_bench(__unused void *arg, __unused wait_result_t wr);
uint64_t ufs_fnv(uint64_t h, const uint8_t *p, uint64_t n);
uint32_t ufs_entry(const char *name);
bool ufs_native_map(bool all_units);
bool ufs_compare_batch(const struct ufs_span *s, uint32_t n, const char *what, bool quiet);
bool ufs_compare(uint32_t part, uint64_t offset, uint64_t len, uint64_t ref, const char *what);
void ufs_native_check(void);
void ufs_native_bench(void);
int ufs_sysctl_native(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req);
uint32_t ufs_le32(const uint8_t *p);
uint64_t ufs_le64(const uint8_t *p);
uint32_t ufs_make_nodes(void);
void ufs_own_init(uint32_t mode);
void ufs_rw_start(void);
bool ufs_rw_is(uint32_t part);
int ufs_rw_open(uint32_t part);
int ufs_rw_write(uint32_t part, uint64_t offset, const uint8_t *src, uint64_t len, bool through);
void ufs_rw_strategy(buf_t bp, uint32_t part, uint64_t offset);
bool ufs_rw_ioctl(uint32_t part, u_long cmd, caddr_t data, uint32_t bsize, int *error);
void nufs_summary_thread(__unused void *arg, __unused wait_result_t wr);
bool ufs_nufs_is_protected(const char *name);
int nufs_unit_of(uint32_t part);
uint64_t nufs_fnv(const uint8_t *p, uint64_t n);
void nufs_free_units(void);
const char * nufs_selftest(void);
const char * nufs_references(void);
void ufs_nufs_start(void);

#endif /* _HAKIOS_UFS_INTERNAL_H_ */
