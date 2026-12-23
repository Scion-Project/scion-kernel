// SPDX-License-Identifier: MIT-0
/*
 * drivers/soc/lga/gpu/hakios.lga_gpu_seq.h and drivers/gpu/pvr/hakios.pvr_core.h on a computer (tools/lga-gpu-test.sh,
 * under the sanitizers): a model of the Tensor G5's GPU subsystem that counts what the real one would not forgive:
 * any access inside the subsystem while it is off, the gate's register read before it was written, the core touched
 * with the gate closed or before the clock's state was read as valid, any write other than the gate's two values and the
 * shared cache's table to 0 behind an open gate.
 * The model is of what Android's drivers and the Pixel 10 Pro port's run say the hardware does; passing here says
 * the code keeps the order, not that a GPU answers.
 */
#include <stdio.h>
#include <string.h>
#include "hakios.lga_gpu_seq.h"
#include "hakios.lga_gpu_ta.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static bool
is(const char *why, const char *text)
{
	return why != NULL && strcmp(why, text) == 0;
}

/* said here again: the header's own numbers are what is tested */
#define CORE_ID 0x00470002099004bcULL

static struct model {
	bool on, gate_open, gate_written, pfsm_seen_valid;
	uint32_t pfsm;
	uint64_t id, id_second;         /* id_second: what the second read gives, if not 0 */
	unsigned id_reads;
	uint64_t timer, rate;           /* ticks per microsecond */
	unsigned tear;                  /* the timer's high word changes under this many reads */
	unsigned high_reads;
	unsigned ack_after;             /* polls before the gate acknowledges; ~0u: never */
	unsigned polls;
	const char *refuse_on, *refuse_off;
	/* seen */
	unsigned off_access, early_gate_read, early_core, bad_write, votes_on, votes_off, control_writes;
	uint32_t last_gate;
	uint32_t slc[0x400];            /* the shared cache's table: 128 words, 0x20 apart */
	uint64_t waited;
} m;

static void
model_init(void)
{
	memset(&m, 0, sizeof(m));
	m.pfsm = 1u << 5;
	m.id = CORE_ID;
	m.timer = 0xfffffff0ULL;        /* about to carry into the high word */
	m.rate = 38;
	m.ack_after = 2;
	for (unsigned i = 0; i < 0x1000 / 4; i++) {
		m.slc[i] = 0xa5a50000u + i;     /* whatever the power-on left */
	}
}

static uint32_t
m_rd(void *ctx, enum lga_gpu_space space, uint32_t off)
{
	(void)ctx;
	if (!m.on) {
		m.off_access++;
		return 0;
	}
	switch (space) {
	case LGA_GPU_CONTROL:
		if (!m.gate_written) {
			m.early_gate_read++;
		}
		if (m.ack_after == ~0u || m.polls++ < m.ack_after) {
			return m.last_gate;
		}
		return m.last_gate | (m.gate_open ? 1u : 2u);
	case LGA_GPU_PFSM:
		if (off == 0x8) {
			if ((m.pfsm & (1u << 5)) && !(m.pfsm & 0x300)) {
				m.pfsm_seen_valid = true;
			}
			return m.pfsm;
		}
		return 0;
	case LGA_GPU_RGX:
		if (!m.gate_open || !m.pfsm_seen_valid) {
			m.early_core++;
			return 0;
		}
		if (off == 0x20 || off == 0x24) {
			uint64_t id = (m.id_second && m.id_reads >= 2) ? m.id_second : m.id;
			m.id_reads++;
			return off == 0x24 ? (uint32_t)(id >> 32) : (uint32_t)id;
		}
		if (off == 0x164) {
			if (m.high_reads++ % 2 == 1 && m.tear) {  /* between a read's two looks at the high word */
				m.tear--;
				m.timer += 0x100000000ULL;
			}
			return (uint32_t)(m.timer >> 32) | 0x80000000u;        /* a flag bit above the count */
		}
		if (off == 0x160) {
			return (uint32_t)m.timer;
		}
		return 0x1000u + off;
	default:
		return 0;
	}
	return 0;
}

static void
m_wr(void *ctx, enum lga_gpu_space space, uint32_t off, uint32_t v)
{
	(void)ctx;
	if (!m.on) {
		m.off_access++;
		return;
	}
	if (space == LGA_GPU_SLC) {
		if (!m.gate_open || !m.pfsm_seen_valid || off % 0x20 != 0 || off >= 0x1000 || v != 0) {
			m.bad_write++;
			return;
		}
		m.slc[off / 4] = v;
		return;
	}
	if (space != LGA_GPU_CONTROL || off != 0 || (v != 0 && v != 8)) {
		m.bad_write++;
		return;
	}
	m.control_writes++;
	m.gate_written = true;
	m.last_gate = v;
	m.polls = 0;
	if (m.ack_after != ~0u) {
		m.gate_open = v == 0;
	}
}

static const char *
m_power(void *ctx, bool on)
{
	(void)ctx;
	if (on) {
		m.votes_on++;
		if (m.refuse_on != NULL) {
			return m.refuse_on;
		}
	} else {
		m.votes_off++;
		if (m.gate_open) {
			m.bad_write++;          /* the subsystem cut with the core's gate still open */
		}
		if (m.refuse_off != NULL) {
			return m.refuse_off;
		}
		m.gate_written = false;
		m.pfsm_seen_valid = false;
	}
	m.on = on;
	return NULL;
}

static void
m_wait(void *ctx, uint32_t us)
{
	(void)ctx;
	m.waited += us;
	m.timer += m.rate * us;
}

static const struct lga_gpu_hw hw = { m_rd, m_wr, m_power, m_wait, NULL };

static bool
clean(void)
{
	return m.off_access == 0 && m.early_gate_read == 0 && m.early_core == 0 && m.bad_write == 0;
}

static void
identity(void)
{
	struct pvr_bvnc b = pvr_bvnc(CORE_ID);
	CHECK(b.branch == 71 && b.version == 2 && b.config == 2448 && b.core == 1212, "the Tensor G5's identity is 71.2.2448.1212");
	CHECK(pvr_core_known(CORE_ID) != NULL && strstr(pvr_core_known(CORE_ID)->name, "DXT") != NULL, "and is known, by name");
	CHECK(pvr_core_known(CORE_ID ^ 1) == NULL, "a core one number away is not");
	CHECK(pvr_core_known(CORE_ID ^ (1ULL << 16)) == NULL, "nor a config away");
	CHECK(pvr_core_known(CORE_ID ^ (1ULL << 32)) == NULL, "nor a version away");
	CHECK(pvr_core_known(CORE_ID ^ (1ULL << 48)) == NULL, "nor a branch away");
	for (size_t i = 0; i < PVR_SURVEY_REGS; i++) {
		CHECK(pvr_survey[i].off % 4 == 0 && pvr_survey[i].off + (pvr_survey[i].wide ? 8u : 4u) <= PVR_SURVEY_BYTES,
		    "every surveyed register is aligned and inside the view");
		for (size_t j = 0; j < i; j++) {
			CHECK(pvr_survey[i].off != pvr_survey[j].off, "and named once");
		}
	}
	CHECK(PVR_SURVEY_REGS == 18, "eighteen of them, as were read on the phone");
}

static void
up_and_down(void)
{
	struct lga_gpu_state s;
	struct pvr_io io = lga_gpu_core_io(&hw);
	uint64_t ticks = 0;

	model_init();
	memset(&s, 0, sizeof(s));
	CHECK(lga_gpu_power_on(&hw, &s) == NULL, "a GPU that does as Android's drivers say comes up");
	CHECK(m.on && m.gate_open && m.votes_on == 1 && m.votes_off == 0 && m.control_writes == 1, "subsystem on, gate opened once, nothing else");
	CHECK(s.id == CORE_ID && s.core != NULL && (s.control & 3) && s.pfsm == (1u << 5), "and its state is what was read");
	for (unsigned i = 0; i < 128; i++) {
		CHECK(m.slc[i * 8] == 0, "no request of the core's goes through the shared cache");
	}
	CHECK(pvr_clock_ticks(&io, 1000, &ticks) == NULL && ticks == 38000, "its timer moves, counted across a carry into the high word");
	{
		uint64_t count = 0, was = m.timer;
		CHECK(pvr_timer(&io, &count) == NULL && count == was, "the timer's count is its 48 bits, without the flag above them");
	}
	m.tear = 1;
	m.high_reads = 0;
	CHECK(pvr_clock_ticks(&io, 1000, &ticks) == NULL && ticks == 38000, "a high word that changes under one read is read again");
	m.tear = 2;
	m.high_reads = 0;
	CHECK(pvr_clock_ticks(&io, 1000, &ticks) == NULL && ticks == 38000, "and a third time");
	m.tear = 100;
	m.high_reads = 0;
	CHECK(is(pvr_clock_ticks(&io, 1000, &ticks), "the GPU core's timer would not hold still to be read"), "one that never holds still is said");
	m.tear = 0;
	m.rate = 0;
	ticks = 5;
	CHECK(pvr_clock_ticks(&io, 1000, &ticks) == NULL && ticks == 0, "a timer that stands still is 0 ticks, not an error");
	CHECK(pvr_rd64(&io, 0xe150) == (((uint64_t)(0x1000 + 0xe154)) << 32 | (0x1000 + 0xe150)), "a wide register is its two words, the high one from +4");
	CHECK(lga_gpu_power_off(&hw, &s) == NULL, "and it goes down");
	CHECK(!m.on && !m.gate_open && m.votes_off == 1 && m.control_writes == 2 && m.last_gate == 8, "gate closed, then the subsystem off");
	CHECK(clean(), "with nothing touched out of order");

	/* a gate that takes nearly all its time */
	model_init();
	m.ack_after = 99;
	CHECK(lga_gpu_power_on(&hw, &s) == NULL && m.waited >= 9900 && m.waited <= 10000, "a gate that acknowledges at the last poll is waited for");
	CHECK(clean(), "in order");
}

static void
refusals(void)
{
	struct lga_gpu_state s;

	model_init();
	memset(&s, 0, sizeof(s));
	m.refuse_on = "the CPM said no";
	CHECK(is(lga_gpu_power_on(&hw, &s), "the CPM said no"), "a subsystem the CPM refuses: its reason");
	CHECK(m.control_writes == 0 && m.votes_off == 0 && clean(), "and nothing in it touched, nothing switched off");

	model_init();
	m.ack_after = ~0u;
	CHECK(is(lga_gpu_power_on(&hw, &s), "the GPU's power gate did not acknowledge opening: nothing more is written, its subsystem is left on"),
	    "a gate that never acknowledges");
	CHECK(m.control_writes == 1 && m.votes_off == 0 && m.on && clean(), "one write, the subsystem left on, the core never read");
	CHECK(m.waited == 10000, "after 10 ms");

	static const uint32_t bad_pfsm[] = { 0, 1u << 5 | 1u << 8, 1u << 5 | 1u << 9, 1u << 8, 0xffffffdf };
	for (unsigned i = 0; i < sizeof(bad_pfsm) / sizeof(bad_pfsm[0]); i++) {
		model_init();
		m.pfsm = bad_pfsm[i];
		CHECK(is(lga_gpu_power_on(&hw, &s), "the GPU's clock is not in a valid state: the core is not read"), "no valid clock state");
		CHECK(!m.on && m.votes_off == 1 && m.last_gate == 8 && clean(), "the core not read, the gate closed and the subsystem off again");
	}

	model_init();
	m.id = 0x00470002099004bdULL;
	s.core = NULL;
	CHECK(is(lga_gpu_power_on(&hw, &s), "the GPU core is not one this kernel knows") && s.id == m.id, "another core: said, with what it is");
	CHECK(!m.on && m.votes_off == 1 && clean(), "and switched off in order");
	CHECK(m.slc[0] == 0xa5a50000u, "with nothing written for a core that is not known");

	model_init();
	m.id_second = CORE_ID ^ 0x100;
	CHECK(is(lga_gpu_power_on(&hw, &s), "the GPU core's identity did not read the same twice"), "an identity that changes between two reads");
	CHECK(!m.on && clean(), "switched off in order");
	model_init();
	m.id = 0;
	CHECK(is(lga_gpu_power_on(&hw, &s), "nothing answers where the GPU core is"), "a core that reads zero");
	model_init();
	m.id = ~0ULL;
	CHECK(is(lga_gpu_power_on(&hw, &s), "nothing answers where the GPU core is") && !m.on && clean(), "or all ones");

	/* going down */
	model_init();
	CHECK(lga_gpu_power_on(&hw, &s) == NULL, "up, to go down");
	m.ack_after = ~0u;
	CHECK(is(lga_gpu_power_off(&hw, &s), "the GPU's power gate did not acknowledge closing: its subsystem is left on"), "a gate that does not close");
	CHECK(m.on && m.votes_off == 0 && clean(), "the subsystem is not cut under an open gate");
	model_init();
	CHECK(lga_gpu_power_on(&hw, &s) == NULL, "up again");
	m.refuse_off = "the CPM would not switch it off";
	CHECK(is(lga_gpu_power_off(&hw, &s), "the CPM would not switch it off") && m.last_gate == 8, "the CPM's refusal to switch off is passed on, the gate closed first");
}

/* The GPU's service in Trusty: its ping and its answers, the bytes restated. */
static void
service(void)
{
	uint8_t req[8], ok[8] = { 0, 0, 0, 0, 0, 0, 0, 0 }, refused[8] = { 0, 0, 0, 0, 0x34, 0x12, 0, 0x80 }, other[8] = { 1, 0, 0, 0, 0, 0, 0, 0 };
	uint32_t result = 99;

	memset(req, 0xff, sizeof(req));
	lga_gpu_ta_ping(req);
	CHECK(memcmp(req, ok, 8) == 0, "a ping is eight zero bytes");
	CHECK(strcmp(LGA_GPU_TA_PORT, "com.android.trusty.pixel_gpu") == 0, "the service's port");
	CHECK(lga_gpu_ta_answer(0, ok, 8, &result) == NULL && result == 0, "an answer to the ping");
	CHECK(lga_gpu_ta_answer(0, refused, 8, &result) == NULL && result == 0x80001234, "a refusal's result, all four bytes");
	result = 99;
	CHECK(lga_gpu_ta_answer(0, other, 8, &result) != NULL && result == 99, "an answer to another command");
	CHECK(lga_gpu_ta_answer(1, other, 8, &result) == NULL, "the command asked is the one compared");
	CHECK(lga_gpu_ta_answer(0, ok, 7, &result) != NULL && lga_gpu_ta_answer(0, ok, 12, &result) != NULL, "an answer of another length");
}

int
main(void)
{
	service();
	identity();
	up_and_down();
	refusals();
	printf("lga_gpu_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
