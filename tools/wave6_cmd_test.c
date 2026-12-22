// SPDX-License-Identifier: MIT-0
/* tools/wave6_cmd_test.c: drivers/media/wave6/hakios.wave6_cmd.h against the model block (tools/wave6/model.h) */
#include "model.h"

static struct wave6_block b;

static int
up(const char *name)
{
	current = name;
	model_reset();
	memset(&b, 0, sizeof(b));
	return wave6_init(&b, &io, &chip, TEMP_BASE);
}

static void
clean(void)
{
	CHECK(M.violations == 0);
	if (M.violations != 0) {
		printf("  the model: %s\n", M.why);
	}
}

static void
start(void)
{
	CHECK(up("start") == VCODEC_OK && b.state == W6_AWAKE);
	CHECK(strcmp(b.info.product, "WAV6") == 0 && b.info.version == 0x6670 && b.info.firmware == 1234 && b.info.revision == 5678);
	CHECK((M.reg[W6_VINT_ENABLE / 4] & (W6_INT_PICTURE | W6_INT_INIT_SEQ | W6_INT_ENC_SET_PARAM | W6_INT_SLEEP_IDLE)) ==
	    (W6_INT_PICTURE | W6_INT_INIT_SEQ | W6_INT_ENC_SET_PARAM | W6_INT_SLEEP_IDLE));
	CHECK(wave6_init(&b, &io, &chip, TEMP_BASE) == VCODEC_E_STATE);
	clean();

	current = "a name that is no text";
	model_reset();
	memset(&b, 0, sizeof(b));
	M.forget_product = true;
	CHECK(wave6_init(&b, &io, &chip, TEMP_BASE) == VCODEC_OK && strcmp(b.info.product, "????") == 0);

	current = "another family";
	model_reset();
	memset(&b, 0, sizeof(b));
	M.version = 0x5210;
	CHECK(wave6_init(&b, &io, &chip, TEMP_BASE) == VCODEC_E_NOTSUP);

	current = "scratch memory that cannot be";
	model_reset();
	memset(&b, 0, sizeof(b));
	CHECK(wave6_init(&b, &io, &chip, 0) == VCODEC_E_ARG && wave6_init(&b, &io, &chip, TEMP_BASE + 16) == VCODEC_E_ARG);
	CHECK(!M.running);

	current = "a processor that does not come up";
	M.boot_fails = true;
	CHECK(wave6_init(&b, &io, &chip, TEMP_BASE) == VCODEC_E_DEAD && b.state == W6_DEAD);
	CHECK(M.n_naps > 1000 && said[0] != 0);
	CHECK(wave6_query(&b, 0, 0, W6_QUERY_INFO) == VCODEC_E_DEAD && M.n_cmds == 0);
	CHECK(wave6_sleep(&b) == VCODEC_E_DEAD && wave6_wake(&b) == VCODEC_E_DEAD);
	M.boot_fails = false;
	CHECK(wave6_init(&b, &io, &chip, TEMP_BASE) == VCODEC_OK);      /* after its power was cycled */
	clean();
}

static void
power(void)
{
	CHECK(up("sleep and wake") == VCODEC_OK);
	CHECK(wave6_wake(&b) == VCODEC_E_STATE);
	CHECK(wave6_sleep(&b) == VCODEC_OK && b.state == W6_ASLEEP && M.asleep);
	CHECK(wave6_query(&b, 0, 0, W6_QUERY_INFO) == VCODEC_E_STATE && wave6_sleep(&b) == VCODEC_E_STATE);
	CHECK(wave6_wake(&b) == VCODEC_OK && b.state == W6_AWAKE && !M.asleep);
	CHECK(wave6_query(&b, 0, 0, W6_QUERY_INFO) == VCODEC_OK);
	clean();

	CHECK(up("a sleep refused twice") == VCODEC_OK);
	M.refuse_cmd = W6_CMD_SLEEP;
	M.refuse_why = W6_WHY_RUNNING;
	M.refuse_times = 2;
	CHECK(wave6_sleep(&b) == VCODEC_OK && b.state == W6_ASLEEP);

	CHECK(up("a sleep refused for good") == VCODEC_OK);
	M.refuse_cmd = W6_CMD_SLEEP;
	M.refuse_why = W6_WHY_RUNNING;
	M.refuse_times = 1000;
	CHECK(wave6_sleep(&b) == VCODEC_E_BUSY && b.state == W6_AWAKE);
	M.refuse_why = W6_WHY_COMMAND;
	M.refuse_times = 1;
	CHECK(wave6_sleep(&b) == VCODEC_E_BROKEN && b.state == W6_AWAKE);

	CHECK(up("asleep and still busy") == VCODEC_OK);
	M.reg[W6_VPU_BUSY / 4] = 1;
	CHECK(wave6_sleep(&b) == VCODEC_E_DEAD && b.state == W6_DEAD);
	clean();
}

static void
commands(void)
{
	uint32_t instances = 77;

	CHECK(up("a command refused") == VCODEC_OK);
	CHECK(wave6_query(&b, 0, 0, W6_QUERY_INFO) == VCODEC_OK && b.why == 0);
	M.refuse_cmd = W6_CMD_QUERY;
	M.refuse_why = W6_WHY_QUERY;
	M.refuse_times = 1;
	CHECK(wave6_query(&b, 0, 0, W6_QUERY_INFO) == VCODEC_E_STREAM && b.why == W6_WHY_QUERY && b.state == W6_AWAKE);
	CHECK(wave6_query(&b, 0, 0, W6_QUERY_INFO) == VCODEC_OK && b.why == 0);

	current = "the interrupt handler";
	CHECK(wave6_interrupt(&io, &instances) == 0 && instances == 0);
	M.id = 9;
	interrupt_raise(W6_INT_PICTURE);
	CHECK(wave6_interrupt(&io, &instances) == W6_INT_PICTURE && instances == 1u << 9);
	CHECK(M.reg[W6_VINT_REASON / 4] == 0 && M.reg[W6_CMD_DONE_INST / 4] == 0);
	CHECK(wave6_interrupt(&io, &instances) == 0 && instances == 0);

	current = "waiting";
	interrupt_raise(W6_INT_PICTURE);
	CHECK(wave6_wait(&b, W6_INT_PICTURE, 9) == VCODEC_OK);
	CHECK(wave6_wait(&b, W6_INT_PICTURE, 9) == VCODEC_E_DEAD && b.state == W6_DEAD);

	CHECK(up("a command never taken") == VCODEC_OK);
	M.hang_cmd = true;
	CHECK(wave6_query(&b, 0, 0, W6_QUERY_INFO) == VCODEC_E_DEAD && b.state == W6_DEAD);
	clean();

	current = "reasons";
	CHECK(strcmp(wave6_why(0), "no reason given") == 0 && strcmp(wave6_why(W6_WHY_RUNNING), "still running") == 0);
	CHECK(strcmp(wave6_why(W6_WHY_WATCHDOG | W6_WHY_RUNNING), "the block's own watchdog") == 0);
	CHECK(strcmp(wave6_why(1u << 31), "a reason with no name here") == 0);
}

static void
abilities(void)
{
	CHECK(up("abilities") == VCODEC_OK);
	CHECK(wave6_has(&b, W6_STD_HEVC_DEC, true) && wave6_has(&b, W6_STD_H264_DEC, true));
	CHECK(wave6_has(&b, W6_STD_HEVC_ENC, true) && !wave6_has(&b, W6_STD_H264_ENC, true) && wave6_has(&b, W6_STD_H264_ENC, false));
	CHECK(!wave6_has(&b, 4, false) && !wave6_has(&b, 1000, false));
	b.info.feature = W6_FEATURE_H264_10_ENC;
	CHECK(!wave6_has(&b, W6_STD_HEVC_ENC, true) && wave6_has(&b, W6_STD_H264_ENC, true));
	for (uint32_t std = 0; std < 4; std++) {
		static const uint32_t bit[4] = { W6_STD1_HEVC_DEC, W6_STD1_HEVC_ENC, W6_STD1_H264_DEC, W6_STD1_H264_ENC };
		static const uint32_t number[4] = { W6_STD_HEVC_DEC, W6_STD_HEVC_ENC, W6_STD_H264_DEC, W6_STD_H264_ENC };

		for (uint32_t other = 0; other < 4; other++) {
			b.info.std1 = bit[std];
			CHECK(wave6_has(&b, number[other], false) == (other == std));
		}
	}
	b.info.std1 = 0;
	CHECK(wave6_has(&b, W6_STD_HEVC_DEC, false));
}

static void
destroy(void)
{
	CHECK(up("destroy") == VCODEC_OK);
	M.open = true;
	M.std = W6_STD_HEVC_DEC;
	M.id = 5;
	CHECK(wave6_destroy(&b, W6_STD_HEVC_DEC, 5) == VCODEC_OK && !M.open);
	M.open = M.result = true;       /* a result nobody read keeps it running */
	CHECK(wave6_destroy(&b, W6_STD_HEVC_DEC, 5) == VCODEC_OK && !M.open);
	M.open = true;
	M.refuse_cmd = W6_CMD_DESTROY;
	M.refuse_why = W6_WHY_RUNNING;
	M.refuse_times = 1000;
	CHECK(wave6_destroy(&b, W6_STD_HEVC_DEC, 5) == VCODEC_E_BROKEN);
	M.refuse_why = W6_WHY_COMMAND;
	M.n_cmds = 0;
	CHECK(wave6_destroy(&b, W6_STD_HEVC_DEC, 5) == VCODEC_E_BROKEN && M.n_cmds == 1);
	clean();
}

int
main(void)
{
	start();
	power();
	commands();
	abilities();
	destroy();
	return finish("wave6-cmd");
}
