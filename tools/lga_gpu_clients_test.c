/* SPDX-License-Identifier: MIT-0 */
/*
 * drivers/soc/lga/gpu/hakios.lga_gpu_clients.h on a computer: several programs over one firmware that works, hangs,
 * stands still or has to be started again, on the phone of tools/lga_gpu_phone_model.h with tools/pvr_draw_model.h's
 * core. tools/lga-gpu-clients-test.sh builds and runs it, and again against headers with one mistake in each.
 */
#include <stdio.h>

static int checks, failed;
#define CHECK(x) do { checks++; if (!(x)) { failed++; if (failed < 20) printf("lga_gpu_clients_test: FAILED line %d: %s\n", __LINE__, #x); } } while (0)

#include "lga_gpu_phone_model.h"
#include "pvr_program_model.h"
#include "hakios.lga_gpu_clients.h"

#define P(n) PVR_USER_JOB(PVR_USER_PICTURES, n)
#define G(n) PVR_USER_JOB(PVR_USER_COMPUTE, n)
#define PROGRAMS 3

static struct lga_gpu_clients all;
static struct pvr_client c[PROGRAMS];
static struct pvr_client_memory memory[PROGRAMS][PVR_CLIENT_MEMORIES];
static uint32_t gone_count;

static void
gone(void *ctx, struct pvr_client *one)
{
	(void)ctx;
	CHECK(one >= c && one < c + PROGRAMS && one->bytes == 0 && one->held == 0);
	memset(one, 0xa5, sizeof(*one));                /* the caller may do as it likes with it */
	gone_count++;
}

static const struct lga_gpu_clients_io cio = { { take, address, give, NULL }, { where, back, NULL }, gone, NULL };

static void
draw_forget(void)
{
	draw_there(&boot.share, is_page, 14);
}

static int
open_one(int i, bool trusted)
{
	memset(memory[i], 0, sizeof(memory[i]));
	return lga_gpu_clients_open(&all, &c[i], memory[i], trusted);
}

static void
fresh_clients(bool guarded)
{
	fresh();
	memset(piece, 0, sizeof(piece));
	pages_out = page_next = pieces_back = gone_count = 0; no_pages = false;
	phone.ranges[0] = 1ull << 38 | 0x7ffffull << 19;                /* 16 KiB everywhere, as the model has it */
	mem[(boot.share.osdata + PVR71_OD_FIRMWARE) / 4] = guarded ? PVR71_OD_FW_TWO : 0;
	CHECK(lga_gpu_work_memory(&work, &whw, &boot) == NULL && lga_gpu_work_queues(&work) == NULL && work.guarded == guarded);
	draw_forget();
	phone.restarted = draw_forget;
	fw.compute = core_grid;
	grids = 0;
	lga_gpu_clients_init(&all, &work, &cio);
	for (int i = 0; i < PROGRAMS; i++) CHECK(open_one(i, false) == 0);
}

/* as the kernel's thread does it: for as long as there is something to look for, at most `ms`. How long */
static uint32_t
looks(uint32_t ms)
{
	const uint32_t start = phone.now;
	while (lga_gpu_clients_look(&all) && phone.now - start < ms) nap(NULL);
	CHECK(fw.unflushed == 0);
	return phone.now - start;
}

static int
submit(int i, struct pvr_user_job *j)
{
	int why = 0;
	for (int n = 0; n < 60; n++) {
		why = lga_gpu_clients_submit(&all, &c[i], j);
		CHECK(fw.unflushed == 0);
		if (why != PVR_CLIENT_LATER) break;
		nap(NULL);
		(void)lga_gpu_clients_look(&all);
	}
	return why;
}

static void
the_end(void)
{
	const uint32_t before = gone_count;
	uint32_t n = 0;
	for (struct pvr_client *one = all.first; one != NULL; one = one->next) { lga_gpu_clients_end(&all, one); n++; }
	CHECK(looks(1000) < 100);
	CHECK(all.first == NULL && gone_count == before + n && pages_out == 0 && work.lists.first == NULL);
	for (int i = 0; i < 16; i++) CHECK(!piece[i].out);
	CHECK(fw.wrong == 0 && draw.wrong == 0);
}

static void
test_well(void)
{
	struct pvr_user_job j = a_picture(1080, 2424), k = a_grid();
	uint32_t h;
	fresh_clients(true);
	CHECK(!lga_gpu_clients_busy(&all) && !lga_gpu_clients_look(&all));
	CHECK(pvr_client_add(&c[0], 0, 0x10000, false, a_piece(0, 0x10000, 0x4000), &h) == 0 && lga_gpu_clients_busy(&all));
	CHECK(submit(0, &j) == 0 && submit(1, &j) == 0 && submit(2, &k) == 0 && submit(1, &k) == 0);
	CHECK(c[0].draw.geometry.id == 4 && c[0].draw.fragment.id == 5 && c[1].draw.geometry.id == 6 && c[2].compute.queue.id == 8);
	CHECK(looks(1000) < 20 && !lga_gpu_clients_busy(&all));
	CHECK(pvr_client_job(&c[0], P(1)) == PVR_USER_DONE && pvr_client_job(&c[1], P(1)) == PVR_USER_DONE && pvr_client_job(&c[1], G(1)) == PVR_USER_DONE && pvr_client_job(&c[2], G(1)) == PVR_USER_DONE);
	CHECK(draw.coloured == 2 && grids == 2 && work.heard == 0);
	/* a picture whose triangles need more pages than there are: asked for, given, and the firmware told at once */
	draw.want = 3000;
	CHECK(submit(0, &j) == 0);
	CHECK(looks(1000) < 60 && pvr_client_job(&c[0], P(2)) == PVR_USER_DONE && draw.grown > 0 && draw.answers == draw.grown && work.heard == draw.grown && phone.said == 0);
	CHECK(work.recovery.generation == 1 && work.recovery.mends == 0);
	/* ... also when nothing else is sent in the same breath */
	draw.want = 6000;
	CHECK(submit(0, &j) == 0);
	for (uint32_t before = draw.grown; draw.grown == before; ) { nap(NULL); if (draw.grown == before) (void)lga_gpu_clients_look(&all); }
	phone.rung = false;
	CHECK(lga_gpu_work_listen(&work) && phone.rung);
	CHECK(looks(1000) < 60 && pvr_client_job(&c[0], P(3)) == PVR_USER_DONE);
	draw.want = 0;
	/* one goes in the middle of its work, the others stay */
	CHECK(submit(1, &j) == 0 && submit(0, &j) == 0);
	lga_gpu_clients_end(&all, &c[1]);
	CHECK(lga_gpu_clients_submit(&all, &c[1], &j) == PVR_CLIENT_ENDED);
	CHECK(looks(1000) < 50 && gone_count == 1 && all.first == &c[2] && c[2].next == &c[0] && c[0].next == NULL);
	CHECK(open_one(1, false) == 0 && submit(1, &j) == 0 && looks(1000) < 50 && pvr_client_job(&c[1], P(1)) == PVR_USER_DONE);
	/* nothing to do: nobody is woken */
	phone.rung = false;
	CHECK(!lga_gpu_clients_look(&all) && !phone.rung);
	/* a long rest is not a standstill */
	phone.now += 100000;
	CHECK(submit(0, &j) == 0 && looks(1000) < 20 && phone.starts == 1 && all.stills == 0);
	the_end();
	CHECK(phone.starts == 1 && piece[0].back == 1);
	/* the kernel's own, on a firmware without the second catalogue */
	fresh_clients(false);
	CHECK(submit(0, &j) == PVR_CLIENT_BAD);
	lga_gpu_clients_end(&all, &c[1]);
	(void)looks(100);
	CHECK(open_one(1, true) == 0 && submit(1, &j) == 0 && looks(100) < 20 && pvr_client_job(&c[1], P(1)) == PVR_USER_DONE);
	the_end();
	/* no room for one more: nothing of it is in the list */
	fresh_clients(true);
	lga_gpu_clients_end(&all, &c[0]);
	(void)looks(100);
	{
		uint32_t at[8000], n = 0;
		while (n < 8000 && (at[n] = pvr_pool_take(&work.pool, 1)) != 0) n++;
		CHECK(n > 1000 && open_one(0, false) == PVR_CLIENT_NO_ROOM && all.first == &c[2]);
		while (n != 0) CHECK(pvr_pool_give(&work.pool, at[--n], 1) == 0);
	}
	CHECK(open_one(0, false) == 0);
	the_end();
}

/* the firmware resets for the job `context` << 16 | number, and says so */
static void
hang(uint32_t reason, uint32_t flags, uint32_t context, uint32_t number)
{
	const uint32_t say[7] = { PVR71_MSG_RESET, 0, context, reason, 0, 2, flags };
	fw.hang_job = context << 16 | number;
	memcpy(phone.say, say, sizeof(say));
	phone.say_n = 7; phone.say_on_hang = true; phone.say_times = 1;
}

static void
test_hang(void)
{
	struct pvr_user_job j = a_picture(64, 64), k = a_grid();
	fresh_clients(true);
	for (int i = 0; i < 3; i++) CHECK(submit(i, &j) == 0);
	(void)looks(100);
	/* one hangs: its job has failed, the others' go on */
	hang(1, 0, c[1].draw.fragment.id, 2);
	CHECK(submit(1, &j) == 0 && submit(0, &j) == 0 && submit(2, &k) == 0);
	CHECK(looks(2000) < 1000);
	CHECK(pvr_client_job(&c[1], P(2)) == PVR_USER_FAILED && pvr_client_job(&c[0], P(2)) == PVR_USER_DONE && pvr_client_job(&c[2], G(1)) == PVR_USER_DONE);
	CHECK(c[1].hangs == 1 && c[0].hangs == 0 && c[2].hangs == 0 && work.recovery.mends == 1 && phone.starts == 1 && phone.said == 1 && work.culprit == 0);
	CHECK(submit(1, &j) == 0 && looks(100) < 50 && pvr_client_job(&c[1], P(3)) == PVR_USER_DONE);
	/* everybody's go, one is to blame; soon after the last one, so the firmware is started again */
	hang(24, PVR71_MR_EVERYONE, c[0].draw.fragment.id, 3);
	CHECK(submit(0, &j) == 0 && submit(2, &j) == 0);
	CHECK(looks(5000) < 4000);
	CHECK(phone.starts == 2 && work.recovery.generation == 2 && c[0].hangs == 1 && c[1].hangs == 1 && c[2].hangs == 0 && pvr_client_job(&c[0], P(3)) == PVR_USER_FAILED);
	for (int i = 0; i < 3; i++) CHECK(submit(i, &j) == 0 && submit(i, &k) == 0);
	CHECK(looks(100) < 50 && pvr_client_job(&c[0], j.number) != PVR_USER_NOT_YET);
	for (int i = 0; i < 3; i++) CHECK(pvr_client_job(&c[i], P(c[i].line[0].sent)) == PVR_USER_DONE && pvr_client_job(&c[i], G(c[i].line[1].sent)) == PVR_USER_DONE);
	/* reset for somebody else's sake: nobody's fault */
	phone.now += 20000;
	hang(2, 0, c[2].draw.fragment.id, (uint32_t)(c[2].draw.fragment.sent + 1));
	CHECK(submit(2, &j) == 0 && looks(2000) < 1000 && c[2].hangs == 0 && work.recovery.mends == 2);
	the_end();
	CHECK(phone.starts == 2);
}

static void
test_still(void)
{
	struct pvr_user_job j = a_picture(64, 64), k = a_grid();
	uint32_t start;
	/* a firmware that does nothing and says nothing: started again, and then it works */
	fresh_clients(true);
	CHECK(submit(0, &j) == 0 && submit(1, &k) == 0 && looks(100) < 20);
	fw.hold_jobs = true;
	CHECK(submit(0, &j) == 0);
	start = phone.now;
	while (phone.starts == 1 && phone.now - start < 3 * LGA_GPU_STILL_MS) { (void)lga_gpu_clients_look(&all); nap(NULL); }
	CHECK(phone.starts == 2 && all.stills == 1 && phone.now - start >= LGA_GPU_STILL_MS && phone.now - start < LGA_GPU_STILL_MS + 5000);
	fw.hold_jobs = false;
	CHECK(pvr_client_job(&c[0], P(2)) == PVR_USER_FAILED && c[0].hangs == 0);
	CHECK(submit(0, &j) == 0 && looks(100) < 50 && pvr_client_job(&c[0], P(3)) == PVR_USER_DONE);
	/* something moves, though slowly: left alone */
	fw.hang_job = c[0].draw.fragment.id << 16 | (c[0].draw.fragment.sent + 1);
	CHECK(submit(0, &j) == 0);
	for (int i = 0; i < 4; i++) {
		start = phone.now;
		while (phone.now - start < LGA_GPU_STILL_MS * 3 / 4) { (void)lga_gpu_clients_look(&all); nap(NULL); }
		CHECK(submit(1, &k) == 0);
	}
	CHECK(phone.starts == 2 && all.stills == 1 && fw.hung);
	fw.hang_job = 0;
	CHECK(looks(100) < 50);
	/* it does not let go of a context: the same */
	fw.stubborn = true;
	lga_gpu_clients_end(&all, &c[0]);
	start = phone.now;
	while (phone.starts == 2 && phone.now - start < 3 * LGA_GPU_STILL_MS) { (void)lga_gpu_clients_look(&all); nap(NULL); }
	CHECK(phone.starts == 3);
	fw.stubborn = false;
	CHECK(looks(100) < 50 && gone_count == 1);
	/* or it says it does not know that context: nothing to wait for */
	CHECK(submit(1, &j) == 0 && looks(100) < 50 && all.stills == 2);
	fw.confused = true;
	lga_gpu_clients_end(&all, &c[1]);
	start = phone.now;
	while (phone.starts == 3 && phone.now - start < 1000) { (void)lga_gpu_clients_look(&all); nap(NULL); }
	CHECK(phone.starts == 4 && all.stills == 2);
	fw.confused = false;
	CHECK(looks(100) < 50 && gone_count == 2);
	the_end();
	/* a message about a list nobody has: only a restart helps */
	fresh_clients(true);
	CHECK(submit(0, &j) == 0 && looks(100) < 20);
	{
		const uint32_t say[4] = { PVR71_MSG_LIST_GROW, 0, 999, 0 };
		CHECK(fw_say(&boot.share, say, 4));
	}
	(void)looks(100);
	CHECK(phone.starts == 2 && submit(0, &j) == 0 && looks(100) < 50 && pvr_client_job(&c[0], P(2)) == PVR_USER_DONE);
	the_end();
}

static void
test_lost(void)
{
	struct pvr_user_job j = a_picture(64, 64);
	uint32_t h;
	fresh_clients(true);
	CHECK(pvr_client_add(&c[0], 0, 0x4000, false, a_piece(0, 0x4000, 0x4000), &h) == 0 && submit(0, &j) == 0 && looks(100) < 20);
	fw.hold_jobs = true;
	CHECK(submit(0, &j) == 0);
	phone.no_start = 5;
	for (uint32_t start = phone.now; phone.now - start < 2 * LGA_GPU_STILL_MS && lga_gpu_clients_look(&all);) nap(NULL);
	CHECK(work.recovery.health == PVR_LOST && phone.starts == 2);
	CHECK(pvr_client_job(&c[0], P(2)) == PVR_USER_FAILED && pvr_client_job(&c[0], P(1)) == PVR_USER_DONE);
	/* no work, nobody new, and the memory stays where it is */
	CHECK(lga_gpu_clients_submit(&all, &c[0], &j) == PVR_CLIENT_ENDED && lga_gpu_clients_submit(&all, &c[1], &j) == PVR_CLIENT_ENDED);
	lga_gpu_clients_end(&all, &c[1]);
	lga_gpu_clients_end(&all, &c[0]);
	for (int i = 0; i < 20; i++) CHECK(!lga_gpu_clients_look(&all));
	CHECK(gone_count == 0 && piece[0].out && pages_out != 0 && phone.starts == 2);
	{
		struct pvr_client late;
		static struct pvr_client_memory none[PVR_CLIENT_MEMORIES];
		CHECK(lga_gpu_clients_open(&all, &late, none, false) == PVR_CLIENT_ENDED && all.first == &c[2]);
	}
	CHECK(fw.wrong == 0);
}

int
main(void)
{
	mem = malloc(PVR71_RAW_SIZE);
	test_well();
	test_hang();
	test_still();
	test_lost();
	free(mem);
	printf("lga_gpu_clients_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
