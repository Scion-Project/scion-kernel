// SPDX-License-Identifier: MIT-0
/* tools/wave6/model.c: the block and its firmware's envelope (tools/wave6/model.h says what the model is) */
#include "model.h"

unsigned long checks, failed;
const char *current = "";
struct model M;
char said[200];

static const struct vcodec_cap rows[] = {
	{ VCODEC_H264, false, 1u << VCODEC_NV12 | 1u << VCODEC_P010, 64, 64, 4096, 4096 },
	{ VCODEC_HEVC, false, 1u << VCODEC_NV12 | 1u << VCODEC_P010, 64, 64, 4096, 4096 },
	{ VCODEC_H264, true, 1u << VCODEC_NV12 | 1u << VCODEC_P010, 256, 128, 4096, 4096 },
	{ VCODEC_HEVC, true, 1u << VCODEC_NV12 | 1u << VCODEC_P010, 256, 128, 4096, 4096 },
};
static const struct vcodec_caps caps = { "the model", rows, 4 };
const struct wave6_chip chip = { "the model", 0x100000, 0x80000, 0x300000, 0x100000, 32, true, &caps };

void
violation(const char *what)
{
	if (M.violations++ == 0) {
		snprintf(M.why, sizeof(M.why), "%s", what);
	}
}

uint8_t *
mem_at(uint64_t at, uint64_t bytes)
{
	static uint8_t nowhere[4096];

	if (at < MEM_BASE || bytes > MEM_BYTES || at - MEM_BASE > MEM_BYTES - bytes) {
		violation("an address outside the block's memory");
		return nowhere;
	}
	return M.mem + (at - MEM_BASE);
}

uint64_t
frame_y(int f)
{
	return FRAMES_BASE + (uint64_t)f * FRAME_STEP;
}

uint64_t
frame_uv(int f, const struct vcodec_layout *l)
{
	return frame_y(f) + l->y_bytes;
}

void
claim(uint32_t at, uint32_t bytes, const char *what)
{
	uint32_t low = (uint32_t)MEM_BASE;

	if (bytes == 0 || at < low || at - low >= MEM_BYTES || bytes > MEM_BYTES - (at - low) || (at & 15) != 0) {
		violation(what);
		return;
	}
	for (uint32_t i = 0; i < M.nused; i++) {
		if (at < M.used[i].at + M.used[i].bytes && M.used[i].at < at + bytes) {
			violation(what);
			return;
		}
	}
	if (M.nused < 256) {
		M.used[M.nused++] = (struct range){ at, bytes };
	}
}

void
interrupt_raise(uint32_t reason)
{
	if (!M.no_interrupt && (M.reg[W6_VINT_ENABLE / 4] & reason)) {
		M.reg[W6_VINT_REASON / 4] |= reason;
		M.reg[W6_CMD_DONE_INST / 4] |= 1u << (M.id & 31);
	}
}

static void
info(void)
{
	M.reg[W6_INFO_PRODUCT / 4] = M.forget_product ? 0x01020304 : 'W' << 24 | 'A' << 16 | 'V' << 8 | '6';
	M.reg[W6_INFO_VERSION / 4] = M.version;
	M.reg[W6_INFO_FW_VERSION / 4] = 1234;
	M.reg[W6_INFO_REVISION / 4] = 5678;
	M.reg[W6_INFO_STD1 / 4] = M.std1;
	M.reg[W6_INFO_FEATURE / 4] = M.feature;
}

static void
answer(bool taken, uint32_t why)
{
	M.reg[W6_RET_SUCCESS / 4] = taken;
	M.reg[W6_RET_FAIL_REASON / 4] = taken ? 0 : why;
	M.reg[W6_CMD_BUSY / 4] = 0;
}

static bool
query(void)
{
	uint32_t option = M.reg[W6_OPTION / 4];

	if (option == W6_QUERY_INFO) {
		info();
		return true;
	}
	if (option == W6_QUERY_FLUSHED && M.flushed) {
		return true;
	}
	if (option != W6_QUERY_RESULT || !M.result) {
		return false;
	}
	M.result = false;
	if (M.std == W6_STD_HEVC_DEC || M.std == W6_STD_H264_DEC) {
		model_dec_result();
	} else {
		model_enc_result();
	}
	return true;
}

/* a command of an instance's */
static void
request(void)
{
	uint32_t cmd = M.reg[W6_COMMAND / 4], who = M.reg[W6_INSTANCE / 4];
	bool taken;

	M.n_cmds++;
	if (!M.running || M.asleep) {
		violation("a command to a block that is not running");
		return;
	}
	if (M.reg[W6_CMD_BUSY / 4] != 1) {
		violation("a command without the busy flag set first");
	}
	if (M.hang_cmd) {
		return;
	}
	if (M.refuse_times > 0 && (cmd & M.refuse_cmd)) {
		M.refuse_times--;
		answer(false, M.refuse_why);
		return;
	}
	if (cmd == W6_CMD_SLEEP) {
		answer(true, 0);
		M.asleep = true;
		return;
	}
	if (cmd == W6_CMD_CREATE) {
		M.std = who >> 16;
		M.id = M.id_next;
		M.reg[W6_RET_INSTANCE_ID / 4] = M.id;
	} else if (cmd != W6_CMD_QUERY || M.reg[W6_OPTION / 4] != W6_QUERY_INFO) {
		if (who != (M.std << 16 | M.id) || !M.open) {
			violation("a command for an instance that is not there");
		}
	}
	if (cmd == W6_CMD_QUERY) {
		answer(query(), W6_WHY_NOT_READY);
		return;
	}
	if (cmd == W6_CMD_DESTROY) {
		if (M.result) {
			answer(false, W6_WHY_RUNNING);
			return;
		}
		M.open = false;
		M.nused = 0;
		answer(true, 0);
		return;
	}
	taken = M.std == W6_STD_HEVC_DEC || M.std == W6_STD_H264_DEC ? model_dec_command(cmd) : model_enc_command(cmd);
	answer(taken, W6_WHY_NOT_SUPPORTED);
}

static void
boot(void)
{
	uint32_t cmd = M.reg[W6_COMMAND / 4];

	if (cmd == W6_CMD_INIT ? M.running : !(cmd == W6_CMD_WAKEUP && M.asleep)) {
		violation("a start of a block that cannot be started that way");
	}
	if (M.boot_fails) {
		return;                         /* busy for ever: nobody runs */
	}
	M.running = true;
	M.asleep = false;
	answer(true, 0);
}

static uint32_t
rd(void *ctx, uint32_t reg)
{
	(void)ctx;
	if ((reg & 3) != 0 || reg >= sizeof(M.reg)) {
		violation("a register that is not there");
		return 0;
	}
	return M.reg[reg / 4];
}

static void
wr(void *ctx, uint32_t reg, uint32_t value)
{
	(void)ctx;
	if ((reg & 3) != 0 || reg >= sizeof(M.reg)) {
		violation("a register that is not there");
		return;
	}
	if (reg == W6_VINT_REASON_CLR) {
		M.reg[W6_VINT_REASON / 4] &= ~value;
		return;
	}
	if (reg == W6_VINT_CLEAR) {
		if (M.reg[W6_VINT_REASON / 4] != 0) {
			violation("the interrupt line taken down with a reason standing");
		}
		M.reg[W6_CMD_DONE_INST / 4] = 0;
		return;
	}
	M.reg[reg / 4] = value;
	if (reg == W6_HOST_INT_REQ && value == 1) {
		request();
	} else if (reg == W6_CORE_START && value == 1) {
		boot();
	}
}

static void
nap(void *ctx, uint32_t us)
{
	(void)ctx;
	(void)us;
	M.n_naps++;
}

static uint32_t
wait_for(void *ctx, uint32_t reason, uint32_t instance, uint32_t ms)
{
	uint32_t instances = 0, seen = wave6_interrupt(&io, &instances);

	(void)ctx;
	(void)ms;
	M.reasons |= seen;
	M.instances |= instances;
	if (!(M.reasons & reason) || (instance != W6_ANY && !(M.instances & (1u << instance)))) {
		return 0;
	}
	seen = M.reasons & reason;
	M.reasons &= ~reason;
	M.instances = 0;
	return seen;
}

static void
say(void *ctx, const char *text)
{
	(void)ctx;
	snprintf(said, sizeof(said), "%s", text);
}

struct wave6_io io = { NULL, rd, wr, nap, wait_for, say };

void
model_reset(void)
{
	uint8_t *mem = M.mem;

	memset(&M, 0, sizeof(M));
	M.mem = mem != NULL ? mem : malloc(MEM_BYTES);
	M.version = 0x6670;
	M.std1 = W6_STD1_HEVC_ENC | W6_STD1_H264_ENC | W6_STD1_HEVC_DEC | W6_STD1_H264_DEC;
	M.feature = W6_FEATURE_HEVC10_ENC;
	M.id_next = 5;
	M.e_refs = 2;
	M.e_motion = 1;
	M.e_sources = 1;
	said[0] = 0;
}

int
finish(const char *name)
{
	free(M.mem);
	printf("%s: %lu checks, %lu failed\n", name, checks, failed);
	return failed != 0;
}
