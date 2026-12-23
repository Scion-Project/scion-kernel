/*
 * The Pixel 10's power-management processor (the CPM of the Tensor G5), reached through its pair of mailbox blocks:
 * the one way this kernel switches a subsystem's power, or a reset or clock inside one. The PCIe ports, the display
 * controller and the GPU are all behind it. This file is the hardware and the policy; the messages, the mailbox and
 * the calls are plain C beside it (hakios.cpm_msg.h, hakios.mba_q.h, hakios.cpm_call.h, hakios.cpm_ops.h), run on a
 * computer against a model of the CPM (tools/lga-cpm-test.sh).
 *
 * What is where (the phone's stock device tree, Google's factory image CP3A.261005.005):
 *   0x05250000  cpm_mba_syscon: +0x04 the block's version (the major in 31:24), +0x10 and +0x14 the number of message
 *               words of the two blocks below
 *   0x05260000  cpm_ap_ns_req_mba_client_0: requests to the CPM, queue mode, four-word messages (SPI 250, not used)
 *   0x05261000  cpm_ap_ns_resp_mba_client_1: the CPM's responses and its own messages (SPI 251, not used)
 * It polls; no interrupt is taken. Android's kernel is the only other user of these blocks and is not running.
 *
 *   lga_cpm=1   a look, reading only: the version, the two blocks' sizes, their configuration, events and counts
 *   lga_cpm=2   ... the queue protocol started over (the blocks told to acknowledge by themselves, one message sent),
 *               then the state of five subsystems asked for: AOC, DPU, GPU, HSIO_N, HSIO_S, and one supply's voltage,
 *               which tells how the CPM counts the second power chip's supplies. Asking changes nothing
 *   lga_cpm=3   ... and the kernel's other drivers may switch power, resets and clocks through it
 *               (hakios.lga_cpm.h). Without 3 they are refused here, whatever their own arguments say. The power-
 *               management chips' supplies and pads are only ever read (hakios.cpm_pmic.h has no other command),
 *               but for four supplies, two pads of Bluetooth's and the cameras':
 *   lga_cam_power=1   with lga_cpm=3, the camera driver may set the cameras' five pads and their one supply, at its one
 *               voltage (hakios.cpm_cam.h). Without it those are read only
 *   lga_bt_power=1   with lga_cpm=3, the Bluetooth driver may set its chip's power switch and the line of its low-energy half
 *               (hakios.cpm_bt_pad.h). Without it those are read only too
 *   lga_thermal=3, 4   with lga_cpm=3, the temperature driver may have the board's thermistors measured, and at 4 give the CPM
 *               its own thermal governor's stock settings (hakios.cpm_thermal_set.h). Under 3 temperatures are only read
 * The USB repeater's two supplies and the sensors' two can be turned on, at the voltage they are already set to and never off
 * (hakios.cpm_rail_on.h): the drivers that ask for it have an argument of their own for it, off by default.
 * Nothing is touched without lga_cpm=. A version that is not 2, or blocks that do not hold whole four-word messages,
 * and nothing is written. A failure of the transport is said once and stops everything until the next boot.
 *
 * Sources: the headers above say where each fact is from (Google's GPL-2.0 kernel modules, read for the facts; the
 * device tree for the addresses). Compiled against stand-ins of the kernel's headers only. Not run on a phone: what
 * the boot loader leaves in these blocks, and whether the CPM takes a start-over from this kernel, is unknown.
 */

#include <stdint.h>
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/startup.h>
#include <kern/thread_call.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include "hakios.cpm_bt_pad.h"
#include "hakios.cpm_cam.h"
#include "hakios.cpm_ops.h"
#include "hakios.cpm_thermal_set.h"
#include "hakios.cpm_rail_on.h"
#include "hakios.lga_cpm.h"

#define LGA_CPM_GLOBAL_PA       0x05250000ULL
#define LGA_CPM_GLOBAL_SIZE     0x50
#define LGA_CPM_REQ_PA          0x05260000ULL
#define LGA_CPM_RESP_PA         0x05261000ULL
#define LGA_CPM_BLOCK_SIZE      0x1000
#define GLOBAL_VERSION          0x04
#define GLOBAL_WORDS(client)    (0x10 + 4 * (client))
#define MBA_VERSION_QUEUE       2                       /* the message registers at +0x100 */
#define CPM_POLLS               30000                   /* 3 s of CPM_POLL_US, Android's own patience */
#define CPM_END_POLLS           30000

static LCK_GRP_DECLARE(cpm_group, "hakios.lga_cpm");
static LCK_MTX_DECLARE(cpm_lock, &cpm_group);            /* one request at a time, and the client's state */
static struct cpm_client client;
static vm_offset_t global_va, req_va, resp_va;
static thread_call_t look_call;
static uint32_t mode;
static bool ready;                                      /* the start has run to its end */
static bool failed;                                     /* the transport failed: nothing more is sent */

static uint32_t
blk_rd(void *ctx, uint32_t off)
{
	return *(volatile uint32_t *)(*(vm_offset_t *)ctx + off);
}

static void
blk_wr(void *ctx, uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(*(vm_offset_t *)ctx + off) = v;
}

static void
wait_us(void *ctx __unused, uint32_t us)
{
	delay((int)us);
}

/* a transport failure is said once here and ends the driver; a refusal by the CPM is the caller's to say */
static const char *
done(const char *what, const char *why)
{
	if (why != NULL && !client.started && !failed) {
		failed = true;
		say("lga_cpm: %s: %s; nothing more is sent to the CPM\n", what, why);
	}
	return why;
}

static const char *
refusal(void)
{
	if (mode < 3) {
		return "lga_cpm=3 is not on the command line";
	}
	if (failed) {
		return "the CPM's mailbox failed earlier";
	}
	return ready ? NULL : "the CPM's mailbox is not started yet";
}

const char *
hakios_lga_cpm_power_get(uint8_t subsystem, uint32_t *state)
{
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("a subsystem's state", cpm_power_get(&client, subsystem, state, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

const char *
hakios_lga_cpm_power_set(uint8_t subsystem, bool on)
{
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("a subsystem's power", cpm_power_set(&client, subsystem, on, CPM_POLLS, CPM_END_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

const char *
hakios_lga_cpm_domain(uint8_t group, uint8_t id, bool on)
{
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("a power domain", cpm_domain(&client, group, id, on, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

const char *
hakios_lga_cpm_ispfe_fast(void)
{
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("the front end's level", cpm_level(&client, CPM_LPCM_ISPFE, 0, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

const char *
hakios_lga_cpm_reset(uint8_t block, uint8_t id, bool released)
{
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("a reset", cpm_reset(&client, block, id, released, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

const char *
hakios_lga_cpm_clock(uint8_t block, uint8_t id, bool running)
{
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("a clock", cpm_clock(&client, block, id, running, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

const char *
hakios_lga_cpm_clock_auto(uint8_t block, uint8_t id, bool allowed)
{
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("a clock's gating", cpm_clock_auto(&client, block, id, allowed, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

const char *
hakios_lga_cpm_rail_is_on(uint16_t rail, bool *on)
{
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("a supply's state", cpm_pmic_rail_is_on(&client, rail, on, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

const char *
hakios_lga_cpm_usb_rails_on(void)
{
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("the USB repeater's supplies on", cpm_rails_on(&client, cpm_usb_rails, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

const char *
hakios_lga_cpm_pmic_pad(uint16_t pad, struct cpm_pmic_pad *state)
{
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("a pad of the PMIC", cpm_pmic_pad_read(&client, pad, state, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

const char *
hakios_lga_cpm_bt_pad(uint16_t pad, bool high)
{
	uint32_t allowed = 0;
	const char *why;
	if (!PE_parse_boot_argn("lga_bt_power", &allowed, sizeof(allowed)) || allowed != 1) {
		return "lga_bt_power=1 is not on the command line";
	}
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("one of Bluetooth's lines", cpm_bt_pad_set(&client, pad, high, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

const char *
hakios_lga_cpm_sensor_rails(bool *on_1v8, bool *on_3v3)
{
	bool on[CPM_RAILS_A_USER] = { false };
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("the sensors' supplies", cpm_rails_read(&client, cpm_sensor_rails, on, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	*on_1v8 = on[0];
	*on_3v3 = on[1];
	return why;
}

const char *
hakios_lga_cpm_sensor_rails_on(void)
{
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("the sensors' supplies on", cpm_rails_on(&client, cpm_sensor_rails, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

/* what the cameras may have set, and only with their own argument: NULL, or why not */
static const char *
cam_refusal(void)
{
	uint32_t allowed = 0;
	return PE_parse_boot_argn("lga_cam_power", &allowed, sizeof(allowed)) && allowed == 1 ? refusal() :
	    "lga_cam_power=1 is not on the command line";
}

const char *
hakios_lga_cpm_cam_pad(uint16_t pad, bool high)
{
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = cam_refusal();
	if (why == NULL) {
		why = done("one of the cameras' pads", cpm_cam_pad(&client, pad, high, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

const char *
hakios_lga_cpm_cam_io(bool on)
{
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = cam_refusal();
	if (why == NULL) {
		why = done("the cameras' interface supply", cpm_cam_io(&client, on, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

const char *
hakios_lga_cpm_cam_mclk(unsigned mclk, bool running)
{
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = cam_refusal();
	if (why == NULL) {
		why = done("a camera's clock", cpm_cam_mclk(&client, mclk, running, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

const char *
hakios_lga_cpm_temperature(uint8_t zone, uint16_t *celsius, bool *off)
{
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("a temperature", cpm_thermal_zone(&client, zone, celsius, CPM_POLLS));
	}
	*off = cpm_thermal_nothing_now(why);    /* here and not in the caller: each file has its own copy of the sentence */
	lck_mtx_unlock(&cpm_lock);
	return why;
}

uint32_t
hakios_lga_cpm_caps(void)
{
	return client.caps;             /* one word, and only shown: no lock */
}

const char *
hakios_lga_cpm_thermistor(uint8_t ntc, uint16_t *share)
{
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("a thermistor", cpm_thermal_ntc(&client, ntc, share, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

/* what lga_thermal= leaves to the temperature driver; asked for here, so that no other caller can go round it */
static bool
thermal_step(uint32_t least)
{
	uint32_t step = 0;
	return PE_parse_boot_argn("lga_thermal", &step, sizeof(step)) && step >= least && step <= 4;
}

const char *
hakios_lga_cpm_thermistors_on(void)
{
	const char *why;
	if (!thermal_step(3)) {
		return "lga_thermal=3 is not on the command line";
	}
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("the thermistors' switch", cpm_thermal_ntc_enable(&client, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

const char *
hakios_lga_cpm_thermal_stock(uint8_t zone)
{
	const char *why;
	if (!thermal_step(4)) {
		return "lga_thermal=4 is not on the command line";
	}
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("a zone's settings", cpm_thermal_set_stock(&client, zone, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

const char *
hakios_lga_cpm_speed_tables(struct cpm_speed_table *t, uint32_t n)
{
	const char *why;
	lck_mtx_lock(&cpm_lock);
	why = refusal();
	if (why == NULL) {
		why = done("the speed tables", cpm_speed_read(&client, t, n, CPM_POLLS));
	}
	lck_mtx_unlock(&cpm_lock);
	return why;
}

/* lga_cpm=1: what is there, reading only. True if the blocks are what the rest of this file expects. */
static bool
look(void)
{
	uint32_t version = blk_rd(&global_va, GLOBAL_VERSION);
	uint32_t req_words = blk_rd(&global_va, GLOBAL_WORDS(0)), resp_words = blk_rd(&global_va, GLOBAL_WORDS(1));
	say("lga_cpm: version %x; requests: %u words, config %x, events %x, not yet taken %u; responses: %u words, config %x, events %x\n",
	    version, req_words, blk_rd(&req_va, MBA_CONFIG), blk_rd(&req_va, MBA_STATUS), blk_rd(&req_va, MBA_OUTSTANDING),
	    resp_words, blk_rd(&resp_va, MBA_CONFIG), blk_rd(&resp_va, MBA_STATUS));
	if ((version >> 24) != MBA_VERSION_QUEUE) {
		say("lga_cpm: the mailbox's major version is not %u: nothing is written\n", MBA_VERSION_QUEUE);
		return false;
	}
	client.req = (struct mba_q){ blk_rd, blk_wr, &req_va, MBA_MSG_V2, CPM_MSG_WORDS, mba_q_slots(req_words, CPM_MSG_WORDS), 0 };
	client.resp = (struct mba_q){ blk_rd, blk_wr, &resp_va, MBA_MSG_V2, CPM_MSG_WORDS, mba_q_slots(resp_words, CPM_MSG_WORDS), 0 };
	client.wait_us = wait_us;
	if (!mba_q_ok(&client.req) || !mba_q_ok(&client.resp) ||
	    MBA_MSG_V2 + 4 * req_words > LGA_CPM_BLOCK_SIZE || MBA_MSG_V2 + 4 * resp_words > LGA_CPM_BLOCK_SIZE) {
		say("lga_cpm: the blocks do not hold whole four-word messages: nothing is written\n");
		return false;
	}
	say("lga_cpm: %u request slots, %u response slots\n", client.req.slots, client.resp.slots);
	return true;
}

/* lga_cpm=2: the protocol started, and five subsystems' states asked for */
static void
ask(void)
{
	static const struct { uint8_t id; const char *name; } subsystems[] = {
		{ CPM_SS_AOC, "AOC" }, { CPM_SS_DPU, "DPU" }, { CPM_SS_GPU, "GPU" }, { CPM_SS_HSIO_N, "HSIO_N" }, { CPM_SS_HSIO_S, "HSIO_S" },
	};
	if (done("the start", cpm_start(&client, CPM_POLLS)) != NULL) {
		return;
	}
	say("lga_cpm: the queue protocol started over\n");
	for (unsigned i = 0; i < sizeof(subsystems) / sizeof(subsystems[0]); i++) {
		uint32_t state = 0;
		const char *why = done("a subsystem's state", cpm_power_get(&client, subsystems[i].id, &state, CPM_POLLS));
		if (why != NULL) {
			if (failed) {
				return;
			}
			say("lga_cpm: %s (subsystem %u): %s\n", subsystems[i].name, subsystems[i].id, why);
			continue;
		}
		say("lga_cpm: %s (subsystem %u): state %u\n", subsystems[i].name, subsystems[i].id, state);
	}
	uint32_t step = 0;
	const char *why = done("a supply's voltage", cpm_pmic_rail_step(&client, CPM_PMIC_COUNT_RAIL, &step, CPM_POLLS));
	if (failed) {
		return;
	}
	say("lga_cpm: the second power chip's supplies: number %u at step %u: %s\n", CPM_PMIC_COUNT_RAIL, step,
	    why != NULL ? why : cpm_pmic_count_text(step));
	if (client.dropped) {
		say("lga_cpm: %u messages from the CPM were not for this kernel\n", client.dropped);
	}
}

static void
start(thread_call_param_t a __unused, thread_call_param_t b __unused)
{
	lck_mtx_lock(&cpm_lock);
	if (!look()) {
		failed = true;
	} else if (mode >= 2) {
		ask();
	}
	ready = !failed;
	lck_mtx_unlock(&cpm_lock);
}

__startup_func
static void
lga_cpm_init(void)
{
	if (!PE_parse_boot_argn("lga_cpm", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	global_va = ml_io_map((vm_offset_t)LGA_CPM_GLOBAL_PA, LGA_CPM_GLOBAL_SIZE);
	req_va = ml_io_map((vm_offset_t)LGA_CPM_REQ_PA, LGA_CPM_BLOCK_SIZE);
	resp_va = ml_io_map((vm_offset_t)LGA_CPM_RESP_PA, LGA_CPM_BLOCK_SIZE);
	look_call = thread_call_allocate(start, NULL);
	if (global_va == 0 || req_va == 0 || resp_va == 0 || look_call == NULL) {
		say("lga_cpm: no mapping of the mailbox, or no call to start from: nothing started\n");
		mode = 0;
		return;
	}
	thread_call_enter(look_call);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_cpm_init);
