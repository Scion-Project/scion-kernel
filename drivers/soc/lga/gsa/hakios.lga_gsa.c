/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's security processor (the GSA of the Tensor G5), reached through its mailbox block, for one thing: the
 * keys of the flash's inline encryption, which only it can put into the hardware. This file is the hardware and the
 * policy; the messages and the calls are plain C beside it (hakios.gsa_msg.h, which lets three commands and one key slot
 * through and nothing else; hakios.gsa_call.h), run on a computer against a model of it (tools/lga-gsa-test.sh).
 *
 * What is where (lga-mba.dtsi, lga-base.dtsi and lga-smmu.dtsi of the source hakios.gsa_msg.h names):
 *   0x0E000000  gsa_mba_syscon: +0x04 the block's version (the major in 31:24), +0x10 the message words of the block below
 *   0x0E010000  gsa_ap_0_mba_client_0: requests and answers, one message at a time (its interrupt not used)
 *   0x05B80000  amb_smmu, an SMMUv3 in front of the GSA (stream 0x8201): two registers read, none written
 *
 *   lga_gsa=1   a look, reading only: the version, the size, what is waiting, whether the SMMU lets a buffer through
 *   lga_gsa=2   ... and one key made and thrown away, to see that the GSA answers. Nothing is stored and no slot is used
 *   lga_gsa=3   ... and the flash's encryption may ask it (hakios.lga_gsa.h)
 * and, for the driver of the always-on core (drivers/soc/lga/aoc), its firmware is checked with lga_aoc=4 or more, whatever
 * lga_gsa= says; no key is made for that.
 * Nothing is touched without one of the two, nor off the phone (hakios.lga_board.h): reading the block where there is none
 * is an external abort, a panic. ON A PHONE 2 AND 3 ARE FOR ITS OWNER TO APPROVE FIRST. Nothing is sent when the
 * version is not 2, the block does not hold 16 words, or the SMMU does anything. No key's bytes are ever logged.
 *
 * Compiled against stand-ins of the kernel's headers only; not run on a phone.
 */
#include <stdint.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <kern/thread_call.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <vm/vm_kern.h>
#if __has_include(<vm/vm_kern_xnu.h>)
#include <vm/vm_kern_xnu.h>
#endif
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.gsa_call.h"
#include "hakios.lga_board.h"
#include "hakios.lga_gsa.h"

#define LGA_GSA_GLOBAL_PA       0x0E000000ULL
#define LGA_GSA_GLOBAL_SIZE     0x30
#define LGA_GSA_BOX_PA          0x0E010000ULL
#define LGA_GSA_BOX_SIZE        0x1000
#define LGA_GSA_SMMU_PA         0x05B80000ULL
#define LGA_GSA_SMMU_SIZE       0x1000
#define GLOBAL_VERSION          0x04
#define GLOBAL_WORDS            0x10
#define MBA_VERSION_2           2                       /* the message registers at +0x100 */
#define GSA_POLLS               30000                   /* 3 s of GSA_POLL_US */

_Static_assert(HAKIOS_LGA_GSA_SLOT == GSA_SLOT, "the slot said is the slot used");

static LCK_GRP_DECLARE(gsa_group, "hakios.lga_gsa");
static LCK_MTX_DECLARE(gsa_lock, &gsa_group);            /* one command at a time, and the client's state */
static struct gsa_client client;
static vm_offset_t global_va, box_va, smmu_va;
static thread_call_t start_call;
static uint32_t mode;
static bool started, taken, ready;      /* looked at; the mailbox is this kernel's; ... and keys may be asked for */

static uint32_t
blk_rd(void *ctx, uint32_t off)
{
	return *(volatile uint32_t *)(*(vm_offset_t *)ctx + off);
}

static void
blk_wr(void *ctx, uint32_t off, uint32_t v)
{
	__asm__ volatile ("dsb sy" ::: "memory");       /* the buffer before the trigger */
	*(volatile uint32_t *)(*(vm_offset_t *)ctx + off) = v;
}

static void
wait_us(void *ctx __unused, uint32_t us)
{
	delay((int)us);
}

static void
buffer_sync(void *ctx __unused, void *buffer, uint32_t size, bool wrote __unused)
{
	/* written back and dropped, either way: lines read in ahead of the GSA's write are clean, so nothing goes over it */
	FlushPoC_DcacheRegion((vm_offset_t)buffer, size);
}

static bool map(void);
static bool take(void);
static bool begin(void);
static bool look(void);

/* once, under gsa_lock: at the start, or when somebody asks before that */
static void
start_locked(void)
{
	if (!started) {
		started = true;
		ready = map() && look() && mode >= 2 && take() && begin();
	}
}

const char *
hakios_lga_gsa_load_aoc(uint32_t header_at, uint32_t header_size, uint32_t body_size, uint32_t room)
{
	const struct gsa_aoc image = { header_at, header_size, body_size, room };
	uint32_t step = 0;
	const char *why = NULL;

	if (!PE_parse_boot_argn("lga_aoc", &step, sizeof(step)) || step < 4) {
		return "lga_aoc=4 is not on the command line";
	}
	lck_mtx_lock(&gsa_lock);
	if (mode != 0) {
		start_locked();
	}
	if (!taken && !(map() && look() && take())) {
		why = "the security processor's mailbox is not started";
	}
	if (why == NULL) {
		why = gsa_aoc_load(&client, &image, GSA_POLLS);
	}
	lck_mtx_unlock(&gsa_lock);
	return why;
}

static const char *
refusal(void)
{
	if (mode < 3) {
		return "lga_gsa=3 is not on the command line";
	}
	start_locked();
	return ready ? NULL : "the security processor's mailbox is not started";
}

const char *
hakios_lga_gsa_key_make(uint8_t *key, uint32_t size, uint32_t *length)
{
	const char *why;
	lck_mtx_lock(&gsa_lock);
	why = refusal();
	if (why == NULL) {
		why = gsa_key_make(&client, key, size, length, GSA_POLLS);
	}
	lck_mtx_unlock(&gsa_lock);
	return why;
}

const char *
hakios_lga_gsa_key_wrap(const uint8_t *key, uint32_t key_length, uint8_t *wrapped, uint32_t size, uint32_t *length)
{
	const char *why;
	lck_mtx_lock(&gsa_lock);
	why = refusal();
	if (why == NULL) {
		why = gsa_key_wrap(&client, key, key_length, wrapped, size, length, GSA_POLLS);
	}
	lck_mtx_unlock(&gsa_lock);
	return why;
}

const char *
hakios_lga_gsa_slot_set(const uint8_t *wrapped, uint32_t length)
{
	const char *why;
	lck_mtx_lock(&gsa_lock);
	why = refusal();
	if (why == NULL) {
		why = gsa_slot_set(&client, wrapped, length, GSA_POLLS);
	}
	lck_mtx_unlock(&gsa_lock);
	return why;
}

const char *
hakios_lga_gsa_slot_clear(void)
{
	const char *why;
	lck_mtx_lock(&gsa_lock);
	why = refusal();
	if (why == NULL) {
		why = gsa_slot_clear(&client, GSA_POLLS);
	}
	lck_mtx_unlock(&gsa_lock);
	return why;
}

/* lga_gsa=1: what is there, reading only. True if commands could be sent. */
static bool
look(void)
{
	uint32_t version = blk_rd(&global_va, GLOBAL_VERSION), words = blk_rd(&global_va, GLOBAL_WORDS);
	uint32_t cr0 = blk_rd(&smmu_va, GSA_SMMU_CR0), gbpa = blk_rd(&smmu_va, GSA_SMMU_GBPA);
	const char *why = gsa_smmu_error(cr0, gbpa);

	say("lga_gsa: version %x, %u words, config %x, events %x, not yet read %u; SMMU CR0 %x GBPA %x: %s\n", version, words,
	    blk_rd(&box_va, MBA_CONFIG), blk_rd(&box_va, MBA_STATUS), blk_rd(&box_va, MBA_OUTSTANDING), cr0, gbpa,
	    why != NULL ? why : "it lets the buffer through");
	if ((version >> 24) != MBA_VERSION_2 || words != GSA_MSG_WORDS) {
		say("lga_gsa: not a mailbox of version %u with %u words: nothing is sent\n", MBA_VERSION_2, GSA_MSG_WORDS);
		return false;
	}
	return why == NULL;
}

static bool
map(void)
{
	if (!lga_board_is_phone()) {
		say("lga_gsa: this is not the phone: nothing is touched\n");
		return false;
	}
	if (smmu_va == 0) {
		global_va = ml_io_map((vm_offset_t)LGA_GSA_GLOBAL_PA, LGA_GSA_GLOBAL_SIZE);
		box_va = ml_io_map((vm_offset_t)LGA_GSA_BOX_PA, LGA_GSA_BOX_SIZE);
		smmu_va = ml_io_map((vm_offset_t)LGA_GSA_SMMU_PA, LGA_GSA_SMMU_SIZE);
	}
	if (global_va == 0 || box_va == 0 || smmu_va == 0) {
		say("lga_gsa: no mapping of the mailbox\n");
		return false;
	}
	return true;
}

/* the buffer, and the mailbox taken over: once */
static bool
take(void)
{
	vm_offset_t va = 0;
	const char *why;

	if (kmem_alloc_contig(kernel_map, &va, PAGE_SIZE, PAGE_MASK, (ppnum_t)((1ULL << GSA_ADDRESS_BITS) >> PAGE_SHIFT) - 1, 0,
	    KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		say("lga_gsa: no memory for the buffer: nothing is sent\n");
		return false;
	}
	client = (struct gsa_client){
		.box = { blk_rd, blk_wr, &box_va, MBA_MSG_V2, GSA_MSG_WORDS, mba_q_slots(GSA_MSG_WORDS, GSA_MSG_WORDS), 0 },
		.buffer = (uint8_t *)va, .buffer_pa = kvtophys(va), .sync = buffer_sync, .wait_us = wait_us,
	};
	why = gsa_start(&client);
	if (why != NULL) {
		say("lga_gsa: %s; nothing is sent\n", why);
	}
	taken = why == NULL;
	return taken;
}

/* lga_gsa=2: one key made and thrown away */
static bool
begin(void)
{
	static uint8_t key[GSA_BUFFER];
	uint32_t length = 0;
	const char *why = gsa_key_make(&client, key, sizeof(key), &length, GSA_POLLS);

	memset_s(key, sizeof(key), 0, sizeof(key));
	if (why != NULL) {
		say("lga_gsa: a key made as a test: %s; nothing more is sent\n", why);
		return false;
	}
	say("lga_gsa: the security processor answers: a wrapped key of %u bytes made and thrown away\n", length);
	return true;
}

static void
start(thread_call_param_t a __unused, thread_call_param_t b __unused)
{
	lck_mtx_lock(&gsa_lock);
	start_locked();
	lck_mtx_unlock(&gsa_lock);
}

__startup_func
static void
lga_gsa_init(void)
{
	if (!PE_parse_boot_argn("lga_gsa", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	start_call = thread_call_allocate(start, NULL);
	if (start_call == NULL) {
		say("lga_gsa: no call to start from: nothing started\n");
		mode = 0;
		return;
	}
	thread_call_enter(start_call);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_gsa_init);
