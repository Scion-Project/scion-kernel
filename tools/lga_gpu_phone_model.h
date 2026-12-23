/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10 as hakios.lga_gpu_work.h sees it, for the tests: a core that has power or not, a monitor that starts and
 * stops the firmware or refuses, a clock, and tools/pvr_fw_model.h's firmware, which works on time when it is asked to,
 * hangs, faults, or goes silent. The test defines CHECK() before.
 */
#ifndef LGA_GPU_PHONE_MODEL_H
#define LGA_GPU_PHONE_MODEL_H

#include "pvr_fw_model.h"
#include "hakios.lga_gpu_work.h"

static struct lga_gpu_work work;
static struct lga_gpu_boot_state boot;
static struct {
	bool power, running, rung;
	unsigned starts, stops, offs, said, naps;
	uint32_t now, no_start, no_stop, silent_starts;
	uint64_t ranges[4];
	uint32_t say_at, say[12], say_n, say_times;     /* a message at a time, or once the first job hung */
	bool say_on_hang, die_after_reset;
	uint32_t last_type;
	void (*restarted)(void);                /* what a test models beside the firmware begins anew */
} phone;

static const char *
power(void *c, bool on)
{
	(void)c;
	phone.offs += !on;
	fw.wrong += !on && phone.running;       /* under a running firmware */
	fw.wrong += fw.unflushed != 0;
	phone.power = on;
	return NULL;
}

static uint32_t
start(void *c)
{
	(void)c;
	phone.starts++;
	fw.wrong += !phone.power || phone.running || fw.unflushed != 0 || m(PVR71_CONFIG_HEAP + PVR71_CC_OS) != PVR71_OS_READY;
	if (phone.no_start) return phone.no_start;
	phone.running = true;
	fw.n_contexts = 0;                      /* it remembers none */
	fw.hung = false;
	if (phone.restarted != NULL) phone.restarted();
	if (phone.silent_starts) { phone.silent_starts--; fw.deaf = true; return 0; }
	mem[(PVR71_CONFIG_HEAP + 2 * PVR71_CONFIG_STEP + PVR71_SI_STARTED) / 4] = 1;
	mem[(PVR71_CONFIG_HEAP + PVR71_CC_FW) / 4] = PVR71_FW_ACTIVE;
	mem[((m(PVR71_CONFIG_HEAP + 2 * PVR71_CONFIG_STEP + PVR71_SI_SYSDATA) & ~PVR71_VA_UNCACHED) + PVR71_SD_POWER) / 4] = 2;
	return 0;
}

static uint32_t
stop(void *c)
{
	(void)c;
	phone.stops++;
	fw.wrong += !phone.running;
	if (phone.no_stop) return phone.no_stop;
	phone.running = false;
	fw.deaf = false;
	return 0;
}

static void ring(void *c) { (void)c; phone.rung = true; fw.wrong += fw.unflushed != 0 || !phone.running; }

static void
wait_ms(void *c, uint32_t ms)
{
	(void)c;
	for (; ms != 0; ms--) {
		phone.now++;
		if (phone.running && phone.rung) { phone.rung = false; fw_run(&boot.share); }
		if (phone.running && phone.say_times != 0 && (phone.say_on_hang ? fw.hung : phone.now >= phone.say_at)) {
			phone.say_times--;
			(void)fw_say(&boot.share, phone.say, phone.say_n);
			if (phone.say[0] == PVR71_MSG_RESET) {  /* and has done it by itself */
				if (phone.say[6] & PVR71_MR_EVERYONE) fw.n_contexts = 0;        /* else it goes on behind the job */
				fw.hung = false; fw.hang_job = 0;
				if (phone.die_after_reset) fw.deaf = true;
			}
		}
	}
}

static uint64_t reg64(void *c, uint32_t off) { (void)c; fw.wrong += !phone.power || off < 0xe350 || off > 0xe368 || off % 8; return phone.ranges[(off - 0xe350) / 8 % 4]; }
/* the firmware's interrupt ends it before any time went by; so do others that mean nothing, every second one */
static void
nap(void *c)
{
	(void)c;
	phone.naps++;
	if (phone.running && phone.rung) { phone.rung = false; fw_run(&boot.share); if (phone.naps % 8) return; }
	if (phone.naps % 2) return;
	wait_ms(c, 1);
}
static uint64_t now_ms(void *c) { (void)c; return phone.now; }
static void heard(void *c, const struct pvr_fwmsg *g) { (void)c; phone.said++; phone.last_type = pvr_fwmsg_field(g, 0); }

static const struct lga_gpu_boot_hw bhw = { { wr32, rd32, NULL }, power, start, ring, flush, wait_ms, stop };
static const struct lga_gpu_work_hw whw = { &bhw, reg64, now_ms, nap, heard };

static void
fresh(void)
{
	static const uint64_t big[4] = { 0xb800000000 >> 21 | (uint64_t)(0xbfffffffff >> 21) << 19 | 1ull << 38, 0xda00000000 >> 21 | (uint64_t)(0xe0ffffffff >> 21) << 19 | 1ull << 38 };
	memset(mem, 0xa5, PVR71_RAW_SIZE);
	memset(&fw, 0, sizeof(fw)); memset(&phone, 0, sizeof(phone)); memset(&boot, 0, sizeof(boot));
	memset(&work, 0xa5, sizeof(work));
	memcpy(phone.ranges, big, sizeof(big));
	fw.reserved_pa = LGA_GPU_FW_PA;
	CHECK(lga_gpu_boot_start(&bhw, &boot) == NULL && lga_gpu_boot_health(&bhw, &boot) == NULL);
}

#endif
