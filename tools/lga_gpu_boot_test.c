/* SPDX-License-Identifier: MIT-0 */
/*
 * drivers/soc/lga/gpu/hakios.lga_gpu_boot.h on a computer: the reserved memory as an array, and a firmware that is
 * a small model: it starts only if the core has power, the shared memory was complete and written out, and the
 * monitor was asked; it looks at its ring only when it is told to; and it can be made to do each thing wrong.
 * tools/lga-gpu-boot-test.sh builds and runs it, and again against headers with one mistake in each.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.lga_gpu_boot.h"

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; printf("lga_gpu_boot_test: FAILED line %d: %s\n", __LINE__, #x); } } while (0)

static uint32_t *mem;
static struct {
	/* how it behaves */
	const char *no_power;
	uint32_t refuse, start_after, active_after, take_after, execute_after, rtn, take_max, trouble_at_start, trouble_later;
	/* what happened */
	bool power, started, ready_when_started;
	unsigned starts, stops, offs, rings, unflushed, wrong;
	uint32_t no_stop, off_after;            /* the monitor will not; how long to switch itself off once asked */
	uint32_t now, start_at, ring_at, taken, taken_at;
	uint32_t types[4];
} f;

static uint32_t m(uint32_t off) { return mem[off / 4]; }

static void
wr32(void *ctx, uint32_t off, uint32_t value)
{
	(void)ctx;
	if ((off & 3) || off < PVR71_MAIN_HEAP || off >= PVR71_RAW_SIZE) {
		f.wrong++;
		return;
	}
	mem[off / 4] = value;
	f.unflushed++;
}

static uint32_t
rd32(void *ctx, uint32_t off)
{
	(void)ctx;
	if ((off & 3) || off < PVR71_MAIN_HEAP || off >= PVR71_RAW_SIZE) {
		f.wrong++;
		return 0xffffffffu;
	}
	return mem[off / 4];
}

static uint32_t at(uint32_t pointer) { return m(pointer) & ~PVR71_VA_UNCACHED; }
#define OS (PVR71_CONFIG_HEAP + PVR71_CONFIG_STEP)
#define SI (PVR71_CONFIG_HEAP + 2 * PVR71_CONFIG_STEP)

static void
fw_message(uint32_t type)
{
	mem[at(OS + PVR71_OI_FWCCB) / 4] = type;
	mem[(at(OS + PVR71_OI_FWCCB_CTL) + PVR71_CCB_WRITE) / 4] = 1;
}

/* what the firmware has done by now */
static void
firmware(void)
{
	const uint32_t ctl = at(OS + PVR71_OI_KCCB_CTL), kccb = at(OS + PVR71_OI_KCCB), rtn = at(OS + PVR71_OI_KCCB_RTN);

	if (!f.started || !f.ready_when_started) {
		return;
	}
	if (f.now - f.start_at >= f.start_after && m(SI + PVR71_SI_STARTED) == 0) {
		mem[(SI + PVR71_SI_STARTED) / 4] = 1;
		if (f.trouble_at_start) {
			fw_message(f.trouble_at_start);
		}
	}
	if (f.now - f.start_at >= f.active_after) {
		mem[(PVR71_CONFIG_HEAP + PVR71_CC_FW) / 4] = PVR71_FW_ACTIVE;
	}
	if (f.rings > f.taken && f.taken < f.take_max && f.now - f.ring_at >= f.take_after && m(ctl + PVR71_CCB_WRITE) > f.taken) {
		f.types[f.taken] = m(kccb + f.taken * PVR71_SZ_KCCB_CMD + PVR71_CMD_TYPE);
		f.taken++;
		f.taken_at = f.now;
		mem[(ctl + PVR71_CCB_READ) / 4] = f.taken;
		if (f.trouble_later) {
			fw_message(f.trouble_later);
		}
	}
	if (f.taken == 3 && f.off_after && f.now - f.taken_at >= f.off_after) {
		mem[(at(SI + PVR71_SI_SYSDATA) + PVR71_SD_POWER) / 4] = 0;
	}
	if (f.taken == 2 && f.now - f.taken_at >= f.execute_after) {
		mem[(rtn + 4) / 4] |= f.rtn;
	}
}

static const char *
power(void *ctx, bool on)
{
	(void)ctx;
	if (!on) {
		f.offs++;
		f.power = false;
		f.wrong += f.started;           /* a running firmware's core switched off under it */
		return NULL;
	}
	f.wrong += f.unflushed != 0;            /* the shared memory not out yet */
	f.power = f.no_power == NULL;
	return f.no_power;
}

static uint32_t
start(void *ctx)
{
	(void)ctx;
	f.starts++;
	f.wrong += !f.power;
	if (f.refuse) {
		return f.refuse;
	}
	f.started = true;
	f.start_at = f.now;
	f.ready_when_started = m(PVR71_CONFIG_HEAP + PVR71_CC_OS) == PVR71_OS_READY && f.unflushed == 0 &&
	    m(SI + PVR71_SI_CORE_HZ) == 300000000u && m(SI + PVR71_SI_SOC_HZ) == 38400000u && m(SI + PVR71_SI_APM_MS) == 60000u &&
	    m(SI + PVR71_SI_COREMEM_DATA) == 0xc013c000u && m(SI + PVR71_SI_COREMEM_DATA + 4) == 0xe1u &&
	    m(at(SI + PVR71_SI_RUNTIME_CFG) + PVR71_RC_POW_UNITS) == 3 && m(at(SI + PVR71_SI_RUNTIME_CFG) + PVR71_RC_RAC_UNITS) == 3 &&
	    m(SI + PVR71_SI_FAULT_PA) >= 0xb9f00000u + PVR71_MAIN_HEAP && m(SI + PVR71_SI_FAULT_PA) < 0xb9f00000u + PVR71_CONFIG_HEAP &&
	    m(m(SI + PVR71_SI_FAULT_PA) - 0xb9f00000u) == 0xdeadbeefu;
	return 0;
}

static void
ring(void *ctx)
{
	(void)ctx;
	f.rings++;
	f.ring_at = f.now;
	f.wrong += f.unflushed != 0 || !f.started;
}

static void flush(void *ctx) { (void)ctx; f.unflushed = 0; }
static void wait_ms(void *ctx, uint32_t ms) { (void)ctx; f.now += ms; firmware(); }

static uint32_t
stop(void *ctx)
{
	(void)ctx;
	f.stops++;
	f.wrong += !f.started || !f.power;
	if (f.no_stop) {
		return f.no_stop;
	}
	f.started = false;
	return 0;
}

static const struct lga_gpu_boot_hw hw = { { wr32, rd32, NULL }, power, start, ring, flush, wait_ms, stop };

static void
fresh(void)
{
	memset(mem, 0xa5, PVR71_RAW_SIZE);
	memset(&f, 0, sizeof(f));
	f.start_after = 5;
	f.active_after = 20;
	f.take_after = 3;
	f.execute_after = 2;
	f.rtn = PVR71_RTN_EXECUTED;
	f.take_max = 2;
}

int
main(void)
{
	struct lga_gpu_boot_state s;
	const char *why;
	mem = malloc(PVR71_RAW_SIZE);
	if (!mem) {
		return 2;
	}

	/* all of it, as it should go */
	fresh();
	CHECK(lga_gpu_boot_start(&hw, &s) == NULL);
	CHECK(s.running && s.started_ms == 5 && s.active_ms == 15 && s.trouble == 0 && s.refused == 0);
	CHECK(f.starts == 1 && f.offs == 0 && f.wrong == 0 && f.rings == 0);
	CHECK(lga_gpu_boot_health(&hw, &s) == NULL);
	CHECK(f.rings == 2 && f.types[0] == 0x2abc006fu && f.types[1] == 0x2abc00ceu);
	CHECK(s.taken_ms == 3 && s.executed_ms == 2 && s.trouble == 0 && f.wrong == 0 && f.starts == 1 && f.power);

	/* no power: the monitor is not asked */
	fresh(); f.no_power = "no";
	CHECK(lga_gpu_boot_start(&hw, &s) == f.no_power && f.starts == 0 && !s.running && f.offs == 0);
	CHECK(lga_gpu_boot_health(&hw, &s) != NULL && f.rings == 0);

	/* refused: said, and the core off again */
	fresh(); f.refuse = 0xffffffffu;
	CHECK(lga_gpu_boot_start(&hw, &s) != NULL && s.refused == 0xffffffffu && f.offs == 1 && !f.power && !s.running && f.now == 0);

	/* never started: a second of waiting, and the core left alone */
	fresh(); f.start_after = 100000;
	CHECK(lga_gpu_boot_start(&hw, &s) != NULL && !s.running && f.now == 1000 && f.offs == 0 && s.started_ms == LGA_GPU_NEVER);
	CHECK(lga_gpu_boot_health(&hw, &s) != NULL && f.rings == 0);
	/* at the last moment */
	fresh(); f.start_after = 1000; f.active_after = 1000;
	CHECK(lga_gpu_boot_start(&hw, &s) == NULL && s.started_ms == 1000 && s.active_ms == 0);

	/* started and never "active": not an error, and said */
	fresh(); f.active_after = 100000;
	CHECK(lga_gpu_boot_start(&hw, &s) == NULL && s.running && s.active_ms == LGA_GPU_NEVER && f.now == 3005);
	CHECK(lga_gpu_boot_health(&hw, &s) == NULL);

	/* a firmware with something to say at the start, or later */
	fresh(); f.trouble_at_start = 0x2abc006au;
	CHECK(lga_gpu_boot_start(&hw, &s) == NULL && s.trouble == 0x2abc006au);
	f.trouble_later = 0x2abc0070u;
	CHECK(lga_gpu_boot_health(&hw, &s) == NULL && s.trouble == 0x2abc006au);
	fresh(); f.trouble_later = 0x2abc0070u;
	CHECK(lga_gpu_boot_start(&hw, &s) == NULL && s.trouble == 0);
	CHECK(lga_gpu_boot_health(&hw, &s) == NULL && s.trouble == 0x2abc0070u);

	/* the first command not taken: no second behind it */
	fresh(); f.take_max = 0;
	CHECK(lga_gpu_boot_start(&hw, &s) == NULL && lga_gpu_boot_health(&hw, &s) != NULL);
	CHECK(f.rings == 1 && s.taken_ms == LGA_GPU_NEVER && m(at(OS + PVR71_OI_KCCB_CTL) + PVR71_CCB_WRITE) == 1);
	/* the second not taken */
	fresh(); f.take_max = 1;
	CHECK(lga_gpu_boot_start(&hw, &s) == NULL && lga_gpu_boot_health(&hw, &s) != NULL && f.rings == 2 && s.executed_ms == LGA_GPU_NEVER);
	/* taken and not executed; executed with an error */
	fresh(); f.execute_after = 100000;
	CHECK(lga_gpu_boot_start(&hw, &s) == NULL);
	f.now = 0; f.start_at = 0;
	why = lga_gpu_boot_health(&hw, &s);
	CHECK(why != NULL && strstr(why, "did not execute") != NULL && s.executed_ms == LGA_GPU_NEVER && f.now == 1006);
	fresh(); f.rtn = PVR71_RTN_EXECUTED | PVR71_RTN_POLL_FAILURE;
	CHECK(lga_gpu_boot_start(&hw, &s) == NULL && lga_gpu_boot_health(&hw, &s) != NULL && s.executed_ms == 2);
	CHECK(f.offs == 0 && f.wrong == 0);

	CHECK(LGA_GPU_SMC == 0xc300000cu && LGA_GPU_SMC_START == 1u && LGA_GPU_SMC_STOP == 2u);
	/* stopped: asked to switch itself off, and then the monitor, and then the core */
	fresh(); f.take_max = 3; f.off_after = 4;
	memset(&s, 0, sizeof(s));
	CHECK(lga_gpu_boot_stop(&hw, &s, true) != NULL && f.stops == 0);
	CHECK(lga_gpu_boot_start(&hw, &s) == NULL && lga_gpu_boot_health(&hw, &s) == NULL);
	mem[(s.share.sysdata + PVR71_SD_POWER) / 4] = 2;
	f.now = 1000; f.ring_at = 1000;
	CHECK(lga_gpu_boot_stop(&hw, &s, true) == NULL && f.types[2] == 0x2abc00c8u && f.now == 1007 && f.stops == 1 && f.offs == 1 && !f.power && !s.running);
	{
		const uint32_t cmd = at(OS + PVR71_OI_KCCB) + 2 * PVR71_SZ_KCCB_CMD;
		CHECK(m(cmd + 8) == 1 && m(cmd + 12) == 1);
	}
	CHECK(lga_gpu_boot_stop(&hw, &s, true) != NULL && f.stops == 1);
	CHECK(lga_gpu_boot_start(&hw, &s) == NULL && f.starts == 2 && s.running);
	/* it does not switch itself off: half a second, and stopped all the same */
	fresh(); f.take_max = 3;
	CHECK(lga_gpu_boot_start(&hw, &s) == NULL && lga_gpu_boot_health(&hw, &s) == NULL);
	mem[(s.share.sysdata + PVR71_SD_POWER) / 4] = 2;
	f.now = 1000;
	CHECK(lga_gpu_boot_stop(&hw, &s, true) == NULL && f.now == 1500 && f.stops == 1 && f.offs == 1);
	/* one that does not answer is not asked; a monitor that refuses leaves the core on */
	fresh();
	CHECK(lga_gpu_boot_start(&hw, &s) == NULL);
	mem[(s.share.sysdata + PVR71_SD_POWER) / 4] = 2;
	f.now = 1000; f.no_stop = 3;
	CHECK(lga_gpu_boot_stop(&hw, &s, false) != NULL && s.refused == 3 && f.rings == 0 && f.now == 1000 && f.offs == 0 && f.power && s.running);
	CHECK(f.wrong == 0);

	printf("lga_gpu_boot_test: %d checks, %d failed\n", checks, failed);
	free(mem);
	return failed != 0;
}
