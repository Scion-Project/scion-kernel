/*
 * SmartDV's SPMI master, polled, in plain C with no kernel headers, so that tools/smartdv_spmi_test.c runs it
 * against a model of the block on a computer (tools/smartdv-spmi-test.sh). It keeps no state and says nothing. A
 * SoC's driver fills in struct smartdv_spmi and calls:
 *
 *   smartdv_spmi_control()  the block's settings as its CONTROL word; false for a setting the word does not hold
 *   smartdv_spmi_start()    the block's interrupts masked (commands are polled) and the settings written
 *   smartdv_spmi_read()     1 to 16 bytes read from a device's registers (1 to 8 above address 0xff)
 *
 * There is no write here: a power chip's registers are not this kernel's to change, and the test holds this header to
 * that (every command the model is given by it is one of the two extended reads). The one device that takes writes, a
 * USB-C port controller, has them in a header of its own, hakios.smartdv_spmi_write.h.
 *
 * One command: the answer's registers cleared, the master enabled, the command given, its end polled for (100 ms at
 * most), the status cleared, the master disabled again whatever happened, and only then the bytes taken, and only
 * from a command that ended without an error. Callers serialise.
 *
 * Sources: hakios.smartdv_spmi_regs.h. Written for Scion; no driver's code was taken. Not yet run on a phone.
 */
#ifndef _HAKIOS_SMARTDV_SPMI_H_
#define _HAKIOS_SMARTDV_SPMI_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "hakios.smartdv_spmi_regs.h"

#define SDV_SPMI_TIMEOUT_US     100000u         /* a command that has not ended by then has failed */
#define SDV_SPMI_MAX_BYTES      16u
#define SDV_SPMI_MAX_BYTES_LONG 8u

struct smartdv_spmi {
	uint32_t (*rd32)(void *ctx, uint32_t off);
	void (*wr32)(void *ctx, uint32_t off, uint32_t v);
	void (*wait_us)(void *ctx, uint32_t us);
	void *ctx;
	uint32_t control;                               /* smartdv_spmi_control()'s word */
	uint32_t poll_us;                               /* more than 0 */
};

/* the device tree's properties of the block, by their meaning */
struct smartdv_spmi_cfg {
	bool arbitration;                               /* master_arb_en */
	uint8_t master_id;                              /* 0 to 3 */
	uint8_t version;                                /* spmi_ver, 0 to 3 */
	uint8_t arb_retries;                            /* arb_retry_limit */
	uint16_t prescaler;                             /* prescalar: 0 to 255 here */
	uint8_t read_latency;                           /* read_latancy */
	uint8_t ssc_delay;                              /* arb_scl_delay, 0 to 3 */
};

static inline bool
smartdv_spmi_control(const struct smartdv_spmi_cfg *c, uint32_t *control)
{
	if (c->master_id > 3 || c->version > 3 || c->ssc_delay > 3 || c->prescaler > 0xff) {
		return false;
	}
	*control = (c->arbitration ? SDV_SPMI_ARB_EN : 0) | SDV_SPMI_MASTER_ID(c->master_id) |
	    SDV_SPMI_VERSION(c->version) | SDV_SPMI_ARB_RETRIES(c->arb_retries) | SDV_SPMI_PRESCALER(c->prescaler) |
	    SDV_SPMI_RD_LATENCY(c->read_latency) | SDV_SPMI_SSC_DELAY(c->ssc_delay);
	return true;
}

static inline void
smartdv_spmi_start(const struct smartdv_spmi *s)
{
	s->wr32(s->ctx, SDV_SPMI_IRQ_ENABLE, 0);
	s->wr32(s->ctx, SDV_SPMI_CONTROL, s->control);
}

/* why a command that ended with these status bits failed; NULL if it did not */
static inline const char *
smartdv_spmi_error(uint32_t status)
{
	if (status & SDV_SPMI_IRQ_NO_RESPONSE) {
		return "no device answered at that address";
	}
	if (status & SDV_SPMI_IRQ_NACK) {
		return "the device refused the command";
	}
	if (status & SDV_SPMI_IRQ_READ_PARITY) {
		return "the bytes read failed their parity";
	}
	if (status & SDV_SPMI_IRQ_BUS_TIMEOUT) {
		return "the SPMI bus timed out";
	}
	if (status & SDV_SPMI_IRQ_ERRORS) {
		return "the SPMI command was aborted or lost its parity";
	}
	return NULL;
}

/* one command from its start to its end, the data registers already as it needs them: NULL when it ended without an error */
static inline const char *
smartdv_spmi_run(const struct smartdv_spmi *s, uint32_t opcode, uint8_t device, uint16_t addr, size_t n)
{
	uint32_t status = 0, waited = 0;
	/* what an earlier command left behind is not this command's end */
	s->wr32(s->ctx, SDV_SPMI_IRQ_STATUS, s->rd32(s->ctx, SDV_SPMI_IRQ_STATUS));
	s->wr32(s->ctx, SDV_SPMI_CONTROL, s->control | SDV_SPMI_MASTER_EN);
	s->wr32(s->ctx, SDV_SPMI_REQ_COMMAND, SDV_SPMI_CMD_NEW | SDV_SPMI_CMD_PRIMARY_ARB | SDV_SPMI_CMD_OPCODE(opcode) |
	    SDV_SPMI_CMD_DEVICE(device) | SDV_SPMI_CMD_COUNT((uint32_t)n) | SDV_SPMI_CMD_ADDRESS(addr));
	for (;;) {
		status = s->rd32(s->ctx, SDV_SPMI_IRQ_STATUS);
		if ((status & SDV_SPMI_IRQ_DONE) || waited >= SDV_SPMI_TIMEOUT_US) {
			break;
		}
		s->wait_us(s->ctx, s->poll_us);
		waited += s->poll_us;
	}
	s->wr32(s->ctx, SDV_SPMI_IRQ_STATUS, status);
	s->wr32(s->ctx, SDV_SPMI_CONTROL, s->control);
	if (!(status & SDV_SPMI_IRQ_DONE)) {
		return "the SPMI command did not end";
	}
	return smartdv_spmi_error(status);
}

/* NULL with n bytes of the device's registers from addr in buf; else why not, and buf as it was */
static inline const char *
smartdv_spmi_read(const struct smartdv_spmi *s, uint8_t device, uint16_t addr, uint8_t *buf, size_t n)
{
	bool is_long = addr > 0xff;
	uint32_t word = 0;
	const char *why;
	if (device > 15) {
		return "no such SPMI device";
	}
	if (n == 0 || n > (is_long ? SDV_SPMI_MAX_BYTES_LONG : SDV_SPMI_MAX_BYTES)) {
		return "more bytes than one SPMI read holds, or none";
	}
	if ((uint32_t)addr + n - 1 > (is_long ? 0xffffu : 0xffu)) {
		return "the read runs past the end of the device's registers";
	}
	if (s->poll_us == 0) {
		return "the SPMI bus has no poll interval";
	}
	for (unsigned i = 0; i < SDV_SPMI_REQ_DATA_WORDS; i++) {
		s->wr32(s->ctx, SDV_SPMI_REQ_DATA0 + 4 * i, 0);
	}
	s->wr32(s->ctx, SDV_SPMI_REQ_RD_STATUS, 0);
	why = smartdv_spmi_run(s, is_long ? SDV_SPMI_OP_EXT_READ_LONG : SDV_SPMI_OP_EXT_READ, device, addr, n);
	if (why != NULL) {
		return why;
	}
	for (size_t i = 0; i < n; i++) {
		if (i % 4 == 0) {
			word = s->rd32(s->ctx, SDV_SPMI_REQ_DATA0 + (uint32_t)i);
		}
		buf[i] = (uint8_t)(word >> (8 * (i % 4)));
	}
	return NULL;
}

#endif /* _HAKIOS_SMARTDV_SPMI_H_ */
