/*
 * The messages the Tensor G5's application processor exchanges with its power-management processor (the CPM), in plain
 * C with no kernel headers, so that tools/lga_cpm_test.c checks them on a computer (tools/lga-cpm-test.sh). Nothing in
 * here touches hardware or keeps state. The CPM owns the SoC's power domains, and the resets and clocks of the blocks
 * in them: a driver that wants a block on asks it.
 *
 *   a message     four 32-bit words: a header and three words of payload
 *   the header    bit 31 valid; 30:29 type (0 one-way, 1 request, 2 response); 23:20 a token the response carries
 *                 back; 19:16 a sequence number, 1 to 13; 15:8 the sender's service; 7:0 the receiver's
 *   the services  5 "LPB", the power domains by name (a subsystem's state asked for or set); 8 "LPCM", the domains,
 *                 clocks and resets inside a subsystem, by its number and theirs
 *   cpm_reply_error()  what is wrong with a response to a request, NULL if nothing: not trusted because it arrived
 *
 * Sources, read for the facts, no code taken (GPL-2.0, Google's kernel modules for the Pixel 10, soc/rdo, as
 * LineageOS/android_kernel_google_gs-6.6_google-modules has them): include/soc/google/goog_mba_q_xport.h (the
 * header), goog_cpm_service_ids.h, include/mailbox/protocols/mba/cpm/common/lpb/lpb_service.h (LPB's commands, the
 * subsystems' numbers, its results), power-controller/power_controller_main.c, drivers/rst/google/rst-cpm.h and
 * drivers/clk/google/clk-cpm.c (LPCM's word). Subsystem 23 for the first PCIe port agrees with the phone's own device
 * tree (hsio_n_pcie_pd: sswrp-id 0x17). Not yet run against a CPM.
 */
#ifndef _HAKIOS_CPM_MSG_H_
#define _HAKIOS_CPM_MSG_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define CPM_MSG_WORDS           4
#define CPM_PAYLOAD_WORDS       3

#define CPM_HDR_VALID           (1u << 31)
#define CPM_HDR_TYPE(h)         (((h) >> 29) & 3)
#define CPM_HDR_TOKEN(h)        (((h) >> 20) & 0xf)
#define CPM_HDR_SEQ(h)          (((h) >> 16) & 0xf)
#define CPM_HDR_SRC(h)          (((h) >> 8) & 0xff)
#define CPM_HDR_DST(h)          ((h) & 0xff)

#define CPM_TYPE_ONEWAY         0
#define CPM_TYPE_REQUEST        1
#define CPM_TYPE_RESPONSE       2

#define CPM_SEQ_FIRST           1
#define CPM_SEQ_LAST            13
#define CPM_TOKENS              16

/* the first word of the message that starts the queue protocol over; not a header (bit 31 is clear) */
#define CPM_INIT_PROTO          0x100u

#define CPM_SVC_LPB             0x5
#define CPM_SVC_LPCM            0x8
/* this side's services, as a message's sender: 0 for one that expects nothing sent to it; 7 the power controller, which
 * the CPM sends the end of a power-up or power-down to (payload 0 the subsystem, payload 1: 0 it is on, 1 it is off) */
#define CPM_AP_NONE             0x0
#define CPM_AP_POWER            0x7
#define CPM_AP_THERMAL          0x6f            /* temperatures: requests, and the CPM's notices when it is hot */
#define CPM_THERMAL_NOTICE_CPU  3               /* in payload 0, 7:0 of a notice */
#define CPM_LPB_EVENT_ON        0
#define CPM_LPB_EVENT_OFF       1

/* LPB: payload 0 the command, 1 the subsystem, 2 on or off (for a set) */
#define CPM_LPB_STATE_SET       2
#define CPM_LPB_STATE_GET       3
#define CPM_LPB_OK              0xf             /* in payload 0 of the response: the command was taken */
#define CPM_LPB_FAIL            0x10
#define CPM_LPB_PWRDN_STARTED   0x11            /* in payload 1 of a set's response: the result follows in a message */
#define CPM_LPB_PWRUP_STARTED   0x12            /* of its own, from the CPM */
#define CPM_LPB_NO_EFFECT       0x13
#define CPM_LPB_SUBSYSTEMS      33

/* the subsystems this kernel names; the rest of the 33 are in the source the head names */
#define CPM_SS_AOC              0
#define CPM_SS_CODEC_3P         2               /* the video codec */
#define CPM_SS_DPU              5
#define CPM_SS_GPU              20
#define CPM_SS_HSIO_N           23              /* PCIe port 0 (the modem), UFS's neighbours */
#define CPM_SS_HSIO_S           24              /* PCIe port 1 (Wi-Fi), UFS */
#define CPM_SS_ISPFE            27              /* the cameras' front end */
#define CPM_SS_LSIO_E           28              /* the camera's I2C buses, among them the flash's */
#define CPM_SS_LSIO_N           29              /* seven of the SPI buses, among them the modem's boot bus */
#define CPM_SS_LSIO_S           30              /* the flash's enable pad, the rear cameras' buses */

/* the subsystems whose inner power domains LPCM switches, by LPCM's own numbers (they are not the LPB's) */
#define CPM_PD_DPU              0
#define CPM_PD_HSIO_S           1
#define CPM_PD_HSIO_N           2
#define CPM_PD_LSIO_S           3
#define CPM_PD_LSIO_N           4
#define CPM_PD_LSIO_E           5
#define CPM_PD_ISPFE            8
#define CPM_PD_ISPFE_PIPE       1               /* the front end's own two domains */
#define CPM_PD_ISPFE_CSIS       2
#define CPM_PD_LSIO_CLI         0               /* the serial blocks' and pads' domain in an LSIO subsystem */
#define CPM_PD_HSIO_PCIE        1               /* the PCIe port's domain, in HSIO_N and in HSIO_S alike */
/* LPCM: payload 0 = command | subsystem << 8 | id << 16 | operation << 24 */
#define CPM_LPCM_SET_LEVEL      0               /* id: the level a block runs at, 0 the fastest */
#define CPM_LPCM_ISPFE          26              /* the cameras' front end, in LPCM's list of blocks with levels */
#define CPM_LPCM_SET_PD         1               /* operation: 1 on, 0 off */
#define CPM_LPCM_SET_CLK        2               /* operation: 0 prepare, 1 unprepare, 2 is it on */
#define CPM_CLK_PREPARE         0
#define CPM_CLK_UNPREPARE       1
#define CPM_CLK_GATE            1               /* payload 1 of a prepare or unprepare: the gate itself, */
#define CPM_CLK_AUTO_GATE       2               /* or the CPM gating the clock by itself while unused */
#define CPM_LPCM_SET_RST        4               /* operation: 0 assert, 1 deassert */
#define CPM_LPCM_WORD(cmd, ss, id, op) \
	((uint32_t)(cmd) | ((uint32_t)(ss) << 8) | ((uint32_t)(id) << 16) | ((uint32_t)(op) << 24))

static inline uint32_t
cpm_hdr(uint8_t src, uint8_t dst, uint8_t seq, uint8_t token, uint8_t type)
{
	return CPM_HDR_VALID | ((uint32_t)(type & 3) << 29) | ((uint32_t)(token & 0xf) << 20) |
	       ((uint32_t)(seq & 0xf) << 16) | ((uint32_t)src << 8) | dst;
}

/* the sequence number after this one: 1 to 13, round and round (0 and 14, 15 are never sent) */
static inline uint8_t
cpm_seq_next(uint8_t seq)
{
	return seq >= CPM_SEQ_FIRST && seq < CPM_SEQ_LAST ? (uint8_t)(seq + 1) : CPM_SEQ_FIRST;
}

static inline void
cpm_request(uint32_t msg[CPM_MSG_WORDS], uint8_t src, uint8_t dst, uint8_t seq, uint8_t token, uint32_t p0, uint32_t p1,
    uint32_t p2)
{
	msg[0] = cpm_hdr(src, dst, seq, token, CPM_TYPE_REQUEST);
	msg[1] = p0;
	msg[2] = p1;
	msg[3] = p2;
}

/* a message the CPM sent that is the response to this request: NULL; else what is wrong with it */
static inline const char *
cpm_reply_error(const uint32_t req[CPM_MSG_WORDS], const uint32_t msg[CPM_MSG_WORDS])
{
	if (!(msg[0] & CPM_HDR_VALID)) {
		return msg[0] == CPM_INIT_PROTO ? "the CPM started the queue protocol over" : "not a message";
	}
	if (CPM_HDR_TYPE(msg[0]) != CPM_TYPE_RESPONSE) {
		return "not a response";
	}
	if (CPM_HDR_TOKEN(msg[0]) != CPM_HDR_TOKEN(req[0])) {
		return "a response to another request";
	}
	if (CPM_HDR_SRC(msg[0]) != CPM_HDR_DST(req[0])) {
		return "a response from another service";
	}
	return NULL;
}

/* LPB's and LPCM's result words as text, for the log; NULL for one this file does not know */
static inline const char *
cpm_lpb_result(uint32_t v)
{
	switch (v) {
	case CPM_LPB_OK:            return "ok";
	case CPM_LPB_FAIL:          return "failed";
	case CPM_LPB_PWRDN_STARTED: return "power-down started";
	case CPM_LPB_PWRUP_STARTED: return "power-up started";
	case CPM_LPB_NO_EFFECT:     return "no effect";
	default:                    return NULL;
	}
}

static inline const char *
cpm_lpcm_result(int32_t v)
{
	switch (v) {
	case 0:   return "ok";
	case -1:  return "failed";
	case -3:  return "unavailable";
	case -8:  return "invalid arguments";
	case -13: return "timed out";
	case -24: return "not supported";
	default:  return NULL;
	}
}

#endif /* _HAKIOS_CPM_MSG_H_ */
