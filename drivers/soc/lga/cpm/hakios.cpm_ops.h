/*
 * What a driver asks of the Tensor G5's CPM, each as one function over hakios.cpm_call.h: a subsystem's power read or
 * set, a reset asserted or released, a clock switched. Plain C with no kernel headers; tools/lga_cpm_test.c runs them
 * against a model of the CPM (tools/lga-cpm-test.sh). Each returns NULL when the CPM did it, else a sentence; nothing
 * is assumed to have happened because a message was sent.
 *
 * A power-up or power-down may end later than its response: the response then says "started", and the CPM reports the
 * end in a message of its own, which cpm_power_set() waits for. Reading a subsystem's state changes nothing.
 *
 * Sources: as hakios.cpm_msg.h. The state word of a "get" is given back as the CPM sent it: the source read for this
 * names two different values for "on" (2 in the protocol's header, 3 in the driver that compares it), so which it is
 * waits for a phone.
 */
#ifndef _HAKIOS_CPM_OPS_H_
#define _HAKIOS_CPM_OPS_H_

#include "hakios.cpm_call.h"

static inline const char *
cpm_power_get(struct cpm_client *c, uint8_t subsystem, uint32_t *state, uint32_t polls)
{
	const uint32_t p[CPM_PAYLOAD_WORDS] = { CPM_LPB_STATE_GET, subsystem, 0 };
	uint32_t r[CPM_PAYLOAD_WORDS];
	const char *why = subsystem < CPM_LPB_SUBSYSTEMS ? cpm_call(c, CPM_AP_POWER, CPM_SVC_LPB, p, r, polls) : "no such subsystem";
	if (why) {
		return why;
	}
	if (r[0] != CPM_LPB_OK) {
		return "the CPM refused to say the subsystem's state";
	}
	*state = r[1];
	return NULL;
}

static inline const char *
cpm_power_set(struct cpm_client *c, uint8_t subsystem, bool on, uint32_t polls, uint32_t end_polls)
{
	const uint32_t p[CPM_PAYLOAD_WORDS] = { CPM_LPB_STATE_SET, subsystem, on };
	uint32_t r[CPM_PAYLOAD_WORDS], msg[CPM_MSG_WORDS];
	const char *why = subsystem < CPM_LPB_SUBSYSTEMS ? cpm_call(c, CPM_AP_POWER, CPM_SVC_LPB, p, r, polls) : "no such subsystem";
	if (why) {
		return why;
	}
	if (r[0] != CPM_LPB_OK) {
		return "the CPM refused the power request";
	}
	if (r[1] == CPM_LPB_OK || r[1] == CPM_LPB_NO_EFFECT) {
		return NULL;
	}
	if (r[1] != (on ? CPM_LPB_PWRUP_STARTED : CPM_LPB_PWRDN_STARTED)) {
		return "the CPM could not switch the subsystem";
	}
	/* the end, in the CPM's own message; anything else it says meanwhile is not about this */
	while (cpm_event(c, msg, end_polls)) {
		if (CPM_HDR_DST(msg[0]) == CPM_AP_POWER && msg[1] == subsystem) {
			return msg[2] == (on ? CPM_LPB_EVENT_ON : CPM_LPB_EVENT_OFF) ? NULL : "the CPM reported the opposite of what was asked";
		}
	}
	return "the CPM started switching the subsystem and never reported the end";
}

static inline const char *
cpm_lpcm(struct cpm_client *c, uint8_t cmd, uint8_t lpcm, uint8_t id, uint8_t op, uint32_t param, uint32_t polls)
{
	const uint32_t p[CPM_PAYLOAD_WORDS] = { CPM_LPCM_WORD(cmd, lpcm, id, op), param, 0 };
	uint32_t r[CPM_PAYLOAD_WORDS];
	const char *why = cpm_call(c, CPM_AP_NONE, CPM_SVC_LPCM, p, r, polls);
	if (why) {
		return why;
	}
	if (r[0] != 0) {
		const char *said = cpm_lpcm_result((int32_t)r[0]);
		return said ? said : "the CPM answered with an error this kernel does not know";
	}
	return NULL;
}

/* a reset of block `lpcm`: held (asserted) or released */
static inline const char *
cpm_reset(struct cpm_client *c, uint8_t lpcm, uint8_t id, bool released, uint32_t polls)
{
	return cpm_lpcm(c, CPM_LPCM_SET_RST, lpcm, id, released ? 1 : 0, 0, polls);
}

/* how fast a block runs: 0 is the fastest; the CPM sets the voltage that goes with it */
static inline const char *
cpm_level(struct cpm_client *c, uint8_t lpcm, uint8_t level, uint32_t polls)
{
	return cpm_lpcm(c, CPM_LPCM_SET_LEVEL, lpcm, level, 0, 0, polls);
}

/* a power domain inside a subsystem: `group` is LPCM's own number of the subsystem (CPM_PD_*), not the LPB's */
static inline const char *
cpm_domain(struct cpm_client *c, uint8_t group, uint8_t id, bool on, uint32_t polls)
{
	return cpm_lpcm(c, CPM_LPCM_SET_PD, group, id, on ? 1 : 0, 0, polls);
}

/*
 * A clock of block `lpcm`. The second word says what is switched: the clock's gate (running or stopped), or the
 * CPM's own gating of it while it is not needed (allowed or not).
 */
static inline const char *
cpm_clock(struct cpm_client *c, uint8_t lpcm, uint8_t id, bool running, uint32_t polls)
{
	return cpm_lpcm(c, CPM_LPCM_SET_CLK, lpcm, id, running ? CPM_CLK_PREPARE : CPM_CLK_UNPREPARE, CPM_CLK_GATE, polls);
}

static inline const char *
cpm_clock_auto(struct cpm_client *c, uint8_t lpcm, uint8_t id, bool allowed, uint32_t polls)
{
	return cpm_lpcm(c, CPM_LPCM_SET_CLK, lpcm, id, allowed ? CPM_CLK_PREPARE : CPM_CLK_UNPREPARE, CPM_CLK_AUTO_GATE, polls);
}

#endif /* _HAKIOS_CPM_OPS_H_ */
