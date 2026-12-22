/* SPDX-License-Identifier: MIT-0 */
/*
 * drivers/soc/lga/gpu/hakios.lga_gpu_work.h on a computer, over everything it stands on: a phone whose core has
 * power or not, whose monitor starts and stops the firmware or refuses, and whose firmware is tools/pvr_fw_model.h's.
 * It works on time when it is asked to, hangs, faults, or goes silent. tools/lga-gpu-work-test.sh builds and runs it,
 * and again against headers with one mistake in each.
 */
#include "pvr_core_model.h"
#include "hakios.lga_gpu_compute.h"

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; if (failed < 20) printf("lga_gpu_work_test: FAILED line %d: %s\n", __LINE__, #x); } } while (0)

static struct lga_gpu_work work;
static struct lga_gpu_boot_state boot;
static struct lga_gpu_compute compute;
static struct {
	bool power, running, rung;
	unsigned starts, stops, offs, said, naps;
	uint32_t now, no_start, no_stop, silent_starts;
	uint64_t ranges[4];
	uint32_t say_at, say[12], say_n, say_times;     /* a message at a time, or once the first job hung */
	bool say_on_hang, die_after_reset;
	uint32_t last_type;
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
			if (phone.say[0] == PVR71_MSG_RESET) {  /* it has thrown the contexts out by itself */
				fw.n_contexts = 0; fw.hung = false; fw.hang_job = 0;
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
	if (phone.running && phone.rung) { phone.rung = false; fw_run(&boot.share); return; }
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

static void
test_well(void)
{
	uint32_t tables;
	fresh();
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) == NULL && fw.forgets == 2 && work.vm.shift[0] == 14 && work.vm.heap[0].first == NULL);
	tables = work.pool.taken;
	CHECK(tables == 5);                             /* the forgotten word, the catalogue, the block, a directory, a table */
	CHECK(lga_gpu_work_queues(&work) == NULL && fw.n_ran == 4);
	CHECK(fw.ran[0] == 0x10001 && fw.ran[1] == 0x10002 && fw.ran[2] == 0x20001 && fw.ran[3] == 0x10003);
	CHECK(work.pool.taken == tables + 8 && phone.starts == 1);
	CHECK(lga_gpu_work_restart(&work) == NULL && phone.starts == 2 && phone.stops == 1 && phone.offs == 1 && work.recovery.generation == 2);
	CHECK(fw.n_ran == 8 && fw.ran[7] == 0x10003 && work.pool.taken == tables + 8 && work.failed == 0 && work.heard == 0);
	CHECK(fw.types[fw.n_types - 1] == PVR71_CMD_KICK && pvr_vm_settled(&work.vm));
	{       /* memory unmapped and not yet forgotten: the core's power cut does it */
		struct pvr_buffer b;
		memset(&b, 0, sizeof(b));
		CHECK(pvr_vm_reserve(&work.vm, &b, PVR_HEAP_USC, 0x4000, 0) == 0 && pvr_vm_back(&work.vm, &b, 0, 0x70000000, 0x4000, 0) == 0);
		pvr_vm_unmap(&work.vm, &b);
		CHECK(!pvr_vm_settled(&work.vm) && !pvr_vm_release(&work.vm, &b));
		CHECK(lga_gpu_work_restart(&work) == NULL && work.recovery.generation == 3 && fw.n_ran == 12 && pvr_vm_release(&work.vm, &b));
	}
	CHECK(fw.wrong == 0);
	/* 4 KiB pages in the GPU's tables as well */
	fresh();
	memset(phone.ranges, 0, sizeof(phone.ranges));
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) == NULL && work.vm.shift[0] == 12 && lga_gpu_work_queues(&work) == NULL && fw.wrong == 0);
}

static void
test_memory_ill(void)
{
	fresh();
	phone.ranges[0] = 0xb800000000 >> 21 | (uint64_t)(0xbfffffffff >> 21) << 19 | 3ull << 38;
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) != NULL && fw.forgets == 0);
	/* it never says that it forgot */
	fresh();
	fw.hold_forget = true;
	{
		const char *why = lga_gpu_work_memory(&work, &whw, &boot);
		CHECK(why != NULL && strstr(why, "did not say") != NULL && work.forget_ms == LGA_GPU_FORGET_MS && phone.naps > LGA_GPU_FORGET_MS && work.vm.heap[0].first != NULL);
	}
	CHECK(fw.wrong == 0);
	/* trouble meanwhile: not waited on, and the firmware restarted */
	fresh();
	fw.hold_forget = true;
	phone.say_at = phone.now + 5; phone.say_times = 1; phone.say_n = 1; phone.say[0] = PVR71_MSG_RESTART;
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) != NULL && work.forget_ms < 10 && phone.starts == 2 && phone.said == 1 && work.recovery.health == PVR_UP);
	CHECK(fw.wrong == 0);
}

static void
hang(uint32_t flags, uint32_t context)
{
	const uint32_t say[7] = { PVR71_MSG_RESET, 0, context, 1, 0, 2, flags };
	fw.hang_job = 0x10002;
	memcpy(phone.say, say, sizeof(say));
	phone.say_n = 7; phone.say_on_hang = true; phone.say_times = 1;
}

static void
test_hang(void)
{
	uint32_t before;
	/* one context: killed, checked, and the GPU is there for the next try */
	fresh();
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) == NULL);
	hang(0, 1);
	before = phone.now;
	CHECK(lga_gpu_work_queues(&work) != NULL && work.queue[0].dead && !work.queue[1].dead && work.failed == 2 && phone.starts == 1 && work.jobs_ms < 10);
	CHECK(work.recovery.mends == 1 && work.recovery.health == PVR_UP && phone.now - before >= LGA_GPU_SETTLE_MS && phone.said == 1);
	CHECK(pvr_queue_job(&work.queue[0], 1) == PVR_JOB_DONE && pvr_queue_job(&work.queue[0], 2) == PVR_JOB_FAILED);
	CHECK(fw.wrong == 0);
	/* everyone's */
	fresh();
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) == NULL);
	hang(PVR71_MR_EVERYONE, 1);
	CHECK(lga_gpu_work_queues(&work) != NULL && work.queue[0].dead && work.queue[1].dead && work.failed == 3 && work.recovery.health == PVR_UP);
	CHECK(lga_gpu_work_queues(&work) == NULL && fw.n_ran == 5 && phone.starts == 1);
	/* and at once again: restarted, and that works */
	hang(PVR71_MR_EVERYONE, 1);
	CHECK(lga_gpu_work_queues(&work) != NULL && phone.starts == 2 && work.recovery.generation == 2 && work.recovery.health == PVR_UP);
	CHECK(lga_gpu_work_queues(&work) == NULL && fw.wrong == 0);
	/* the firmware's own word after the reset is not good */
	fresh();
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) == NULL);
	hang(PVR71_MR_EVERYONE, 1);
	mem[(boot.share.sysdata + PVR71_SD_STATE) / 4] = PVR71_STATE_LOCKUP;
	CHECK(lga_gpu_work_queues(&work) != NULL && phone.starts == 2 && phone.stops == 1 && fw.wrong == 0);
	/* silent after the reset: restarted without asking it first */
	fresh();
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) == NULL);
	hang(PVR71_MR_EVERYONE, 1);
	phone.die_after_reset = true;
	CHECK(lga_gpu_work_queues(&work) != NULL && phone.starts == 2 && work.recovery.health == PVR_UP && lga_gpu_work_queues(&work) == NULL && fw.wrong == 0);
	/* no message at all: given up after a time, nothing touched */
	fresh();
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) == NULL);
	fw.hold_jobs = true;
	CHECK(lga_gpu_work_queues(&work) != NULL && work.jobs_ms == LGA_GPU_JOB_MS && phone.now >= LGA_GPU_JOB_MS && !work.queue[0].dead && phone.starts == 1);
	CHECK(lga_gpu_work_queues(&work) != NULL && work.queue[0].sent == 3 && fw.wrong == 0);         /* not opened over the old ones */
	/* the messages' ring says nonsense */
	fresh();
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) == NULL);
	mem[boot.share.fwccb_ctl / 4] = 77;
	CHECK(!lga_gpu_work_listen(&work) && phone.starts == 2 && lga_gpu_work_listen(&work) && lga_gpu_work_queues(&work) == NULL && fw.wrong == 0);
}

static void
test_lost(void)
{
	/* it does not start again: off for good, and nothing more is tried */
	fresh();
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) == NULL && lga_gpu_work_queues(&work) == NULL);
	phone.no_start = 5;
	CHECK(lga_gpu_work_restart(&work) != NULL && work.recovery.health == PVR_LOST && phone.starts == 2 && !phone.power);
	CHECK(!lga_gpu_work_listen(&work) && lga_gpu_work_restart(&work) != NULL && phone.starts == 2 && lga_gpu_work_queues(&work) != NULL);
	CHECK(fw.wrong == 0);
	/* the monitor will not stop it: the core is left on */
	fresh();
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) == NULL && lga_gpu_work_queues(&work) == NULL);
	phone.no_stop = 9;
	CHECK(lga_gpu_work_restart(&work) != NULL && phone.offs == 0 && phone.power && phone.starts == 1 && work.recovery.health == PVR_LOST && boot.refused == 9);
	CHECK(fw.wrong == 0);
	/* it starts and says nothing */
	fresh();
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) == NULL && lga_gpu_work_queues(&work) == NULL);
	phone.silent_starts = 1;
	CHECK(lga_gpu_work_restart(&work) != NULL && work.recovery.health == PVR_LOST && work.queue[0].dead && work.queue[1].dead && fw.wrong == 0);
	/* one that talks without end is not listened to without end, and messages that mean nothing stop nobody */
	fresh();
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) == NULL);
	phone.say_times = 1000; phone.say_n = 1; phone.say[0] = PVR71_MSG_STATS;
	wait_ms(NULL, 3);
	CHECK(lga_gpu_work_queues(&work) == NULL && phone.said > 0);
	mem[boot.share.fwccb_ctl / 4] = (m(boot.share.fwccb_ctl + 4) + 31) & 31;
	phone.said = 0;
	CHECK(lga_gpu_work_listen(&work) == false || phone.said == 31);
}

/* everything before the shader, and a core that can run it */
static void
fresh_core(void)
{
	fresh();
	memset(&compute, 0, sizeof(compute));
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) == NULL && lga_gpu_work_queues(&work) == NULL);
	core_there();
}

static void
test_shader(void)
{
	uint32_t taken;
	const char *why;
	fresh_core();
	taken = work.pool.taken;
	why = lga_gpu_compute_run(&work, &compute);
	CHECK(why == NULL);
	if (why != NULL) printf("lga_gpu_work_test: %s (core %u, firmware %u)\n", why, core.wrong, fw.wrong);
	CHECK(core.dispatches == 1 && core.setups == 1 && core.stores == 1 && core.fences == 2 && core.tasks == 2);
	CHECK(compute.found[0] == 0x5c102ab1 && compute.found[1] == 0x1a7e57ed && core.wrong == 0 && fw.wrong == 0);
	/* the queue and the tables stay, the memory went back */
	CHECK(work.pool.taken <= taken + PVR_QUEUE_PAGES + 4 && work.vm.heap[0].first == NULL && work.vm.heap[1].first == NULL && work.vm.heap[2].first == NULL);
	taken = work.pool.taken;
	CHECK(lga_gpu_compute_run(&work, &compute) == NULL && work.pool.taken == taken && core.stores == 2 && core.wrong == 0 && fw.wrong == 0);
	CHECK(lga_gpu_work_restart(&work) == NULL && lga_gpu_compute_run(&work, &compute) == NULL && core.stores == 3 && core.wrong == 0 && fw.wrong == 0);
	/* 4 KiB pages */
	fresh();
	memset(phone.ranges, 0, sizeof(phone.ranges));
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) == NULL && lga_gpu_work_queues(&work) == NULL);
	core_there();
	core.shift = 12;
	CHECK(lga_gpu_compute_run(&work, &compute) == NULL && core.stores == 1 && core.wrong == 0 && fw.wrong == 0);
}

static bool
beside(uint32_t cx, uint32_t body, uint32_t size)
{
	const bool done = core_compute(cx, body, size);
	core.cached[core.n_cached][0] = compute.seen[LGA_GPU_RESULT].off + LGA_GPU_COMPUTE_TARGET + 0x40;
	core.cached[core.n_cached++][1] = 1;
	return done;
}

static bool
half(uint32_t cx, uint32_t body, uint32_t size)
{
	const bool done = core_compute(cx, body, size);
	core.n_cached = 1;
	return done;
}

static void
test_shader_ill(void)
{
	uint32_t taken;
	const char *why;
	/* said to be done, and nothing there; half of it; something beside it */
	fresh_core();
	core.lazy = true;
	why = lga_gpu_compute_run(&work, &compute);
	CHECK(why != NULL && strstr(why, "wrote nothing") != NULL && fw.wrong == 0);
	fresh_core();
	fw.compute = half;
	why = lga_gpu_compute_run(&work, &compute);
	CHECK(why != NULL && strstr(why, "something else") != NULL && fw.wrong == 0);
	/* the next one gives back what that one left */
	fw.compute = core_compute;
	taken = work.pool.taken;
	CHECK(compute.memory != 0 && lga_gpu_compute_run(&work, &compute) == NULL && work.pool.taken + compute.pages == taken && work.vm.heap[0].first == NULL);
	fresh_core();
	fw.compute = beside;
	why = lga_gpu_compute_run(&work, &compute);
	CHECK(why != NULL && strstr(why, "beside") != NULL && fw.wrong == 0);
	/* it never finishes: given up, and the memory not given back */
	fresh_core();
	fw.hang_job = 0x30001;
	why = lga_gpu_compute_run(&work, &compute);
	CHECK(why != NULL && strstr(why, "did not finish") != NULL && compute.ms == LGA_GPU_JOB_MS && work.vm.heap[0].first != NULL && fw.wrong == 0);
	why = lga_gpu_compute_run(&work, &compute);
	CHECK(why != NULL && strstr(why, "still in use") != NULL);
	/* reset for it: the queue is dead, and another can be opened */
	fresh_core();
	hang(0, 3);
	fw.hang_job = 0x30001;
	why = lga_gpu_compute_run(&work, &compute);
	CHECK(why != NULL && strstr(why, "trouble") != NULL && work.queue[LGA_GPU_COMPUTE].dead && !work.queue[0].dead && work.failed == 1);
	why = lga_gpu_compute_run(&work, &compute);
	CHECK(why != NULL && strstr(why, "until the GPU is restarted") != NULL);
	taken = work.pool.taken;
	fw.hang_job = 0;
	CHECK(lga_gpu_work_restart(&work) == NULL);
	why = lga_gpu_compute_run(&work, &compute);
	CHECK(why == NULL && work.pool.taken + compute.pages == taken && core.wrong == 0 && fw.wrong == 0);
	if (why != NULL) printf("lga_gpu_work_test: %s\n", why);
	/* the cache is never written back */
	fresh_core();
	fw.hold_write_back = true;
	why = lga_gpu_compute_run(&work, &compute);
	CHECK(why != NULL && strstr(why, "in time") != NULL && core.stores == 1 && fw.wrong == 0);
}

int
main(void)
{
	mem = malloc(PVR71_RAW_SIZE);
	test_well();
	test_memory_ill();
	test_hang();
	test_lost();
	test_shader();
	test_shader_ill();
	free(mem);
	printf("lga_gpu_work_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
