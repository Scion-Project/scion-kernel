// SPDX-License-Identifier: MIT-0
/*
 * drivers/soc/spmi/hakios.smartdv_spmi.h and the write beside it (hakios.smartdv_spmi_write.h) on a computer
 * (tools/smartdv-spmi-test.sh, under the sanitizers): a model
 * of SmartDV's SPMI master in front of sixteen devices of which one, at address 6, has registers. The model ends a
 * command a number of polls after it was given, and counts what a real bus would not forgive or this kernel has
 * promised not to do: a write that was not asked for, a command given with the master disabled or with an old answer
 * still in the data registers, the master left enabled, an interrupt left unmasked.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.smartdv_spmi.h"
#include "hakios.smartdv_spmi_write.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static bool
is(const char *why, const char *text)
{
	return why != NULL && strcmp(why, text) == 0;
}

#define DEVICE 6
/* the bus's two reads as the block numbers them, said here again: the header's own numbers are what is tested */
#define OP_READ 3u
#define OP_READ_LONG 5u
#define OP_WRITE 2u

struct model {
	uint32_t control, irq_enable, irq_status, data[4], rd_status;
	uint8_t reg[0x10000];           /* the device's registers */
	unsigned latency;               /* polls of IRQ_STATUS before a command ends; ~0u: never */
	unsigned pending;               /* polls left; 0: no command under way */
	uint32_t end_status;            /* what the command under way will end with */
	uint32_t fault;                 /* an error every command ends with */
	bool stale;                     /* DONE standing from before */
	bool may_write;                 /* the test asked for one */
	/* seen */
	unsigned commands, writes, disabled, dirty, reads_of_data_early;
	uint32_t last_cmd;
	uint64_t waited;
};

static void
model_init(struct model *m)
{
	memset(m, 0, sizeof(*m));
	for (unsigned i = 0; i < sizeof(m->reg); i++) {
		m->reg[i] = (uint8_t)(i * 7 + (i >> 8) + 3);
	}
	m->latency = 3;
	m->data[0] = m->data[1] = m->data[2] = m->data[3] = 0xdeadbeef;        /* an older answer */
	m->rd_status = 0xff;
}

static void
command(struct model *m, uint32_t cmd)
{
	unsigned op = (cmd >> 2) & 0x1f, dev = (cmd >> 7) & 0xf, n = ((cmd >> 11) & 0xf) + 1, addr = (cmd >> 15) & 0xffff;
	m->commands++;
	m->last_cmd = cmd;
	bool write = op == OP_WRITE && m->may_write;
	if (op != OP_READ && op != OP_READ_LONG && !write) {
		m->writes++;
		return;
	}
	if (!(m->control & SDV_SPMI_MASTER_EN)) {
		m->disabled++;
		return;                         /* nothing happens: the command never ends */
	}
	if (!write && (m->data[0] || m->data[1] || m->data[2] || m->data[3] || m->rd_status)) {
		m->dirty++;
	}
	if (m->latency == ~0u) {
		return;
	}
	m->pending = m->latency + 1;
	m->end_status = SDV_SPMI_IRQ_DONE | m->fault;
	if (dev != DEVICE) {
		m->end_status |= SDV_SPMI_IRQ_NO_RESPONSE;
	} else if (write) {
		for (unsigned i = 0; i < n && !(m->end_status & SDV_SPMI_IRQ_ERRORS); i++) {
			m->reg[(addr + i) & 0xffff] = (uint8_t)(m->data[i / 4] >> (8 * (i % 4)));
		}
	} else if (!(m->end_status & SDV_SPMI_IRQ_ERRORS)) {
		for (unsigned i = 0; i < n; i++) {
			m->data[i / 4] |= (uint32_t)m->reg[(addr + i) & 0xffff] << (8 * (i % 4));
		}
	} else {
		m->data[0] = 0x5a5a5a5a;        /* a failed read leaves rubbish */
	}
}

static uint32_t
m_rd(void *ctx, uint32_t off)
{
	struct model *m = ctx;
	switch (off) {
	case SDV_SPMI_CONTROL:
		return m->control;
	case SDV_SPMI_IRQ_STATUS:
		if (m->pending && --m->pending == 0) {
			m->irq_status |= m->end_status;
		}
		return m->irq_status;
	case SDV_SPMI_REQ_RD_STATUS:
		return m->rd_status;
	default:
		if (off >= SDV_SPMI_REQ_DATA0 && off < SDV_SPMI_REQ_DATA0 + 16) {
			if (m->control & SDV_SPMI_MASTER_EN) {
				m->reads_of_data_early++;
			}
			return m->data[(off - SDV_SPMI_REQ_DATA0) / 4];
		}
		return 0;
	}
}

static void
m_wr(void *ctx, uint32_t off, uint32_t v)
{
	struct model *m = ctx;
	switch (off) {
	case SDV_SPMI_CONTROL:
		m->control = v;
		break;
	case SDV_SPMI_IRQ_ENABLE:
		m->irq_enable = v;
		break;
	case SDV_SPMI_IRQ_STATUS:
		m->irq_status &= ~v;
		break;
	case SDV_SPMI_REQ_RD_STATUS:
		m->rd_status = v;
		break;
	case SDV_SPMI_REQ_COMMAND:
		if (v & SDV_SPMI_CMD_NEW) {
			command(m, v);
		}
		break;
	default:
		if (off >= SDV_SPMI_REQ_DATA0 && off < SDV_SPMI_REQ_DATA0 + 16) {
			m->data[(off - SDV_SPMI_REQ_DATA0) / 4] = v;
		}
		break;
	}
}

static void
m_wait(void *ctx, uint32_t us)
{
	((struct model *)ctx)->waited += us;
}

static struct model m;
static const struct smartdv_spmi_cfg frankel = { true, 0, 1, 6, 1, 0, 0 };

static struct smartdv_spmi
bus(void)
{
	struct smartdv_spmi s = { m_rd, m_wr, m_wait, &m, 0, 10 };
	CHECK(smartdv_spmi_control(&frankel, &s.control), "the Pixel 10's settings fit the word");
	return s;
}

static bool
clean(void)
{
	return m.writes == 0 && m.disabled == 0 && m.dirty == 0 && m.reads_of_data_early == 0 &&
	       !(m.control & SDV_SPMI_MASTER_EN) && m.irq_enable == 0 && !(m.irq_status & SDV_SPMI_IRQ_DONE);
}

static void
settings(void)
{
	uint32_t c = 0;
	struct smartdv_spmi_cfg x = frankel;
	CHECK(smartdv_spmi_control(&frankel, &c) && c == (0x2u | (1u << 4) | (6u << 6) | (1u << 14)), "the Pixel 10's word");
	x = (struct smartdv_spmi_cfg){ false, 3, 2, 0xff, 0xff, 0xff, 3 };
	CHECK(smartdv_spmi_control(&x, &c) && c == ((3u << 2) | (2u << 4) | (0xffu << 6) | (0xffu << 14) | (0xffu << 22) | (3u << 30)),
	    "every field at its largest, each in its place");
	x = frankel; x.prescaler = 0x100;
	CHECK(!smartdv_spmi_control(&x, &c), "a prescaler that would reach the latency's bits is refused");
	x = frankel; x.master_id = 4;
	CHECK(!smartdv_spmi_control(&x, &c), "a master id of 4 is refused");
	x = frankel; x.version = 4;
	CHECK(!smartdv_spmi_control(&x, &c), "a version of 4 is refused");
	x = frankel; x.ssc_delay = 4;
	CHECK(!smartdv_spmi_control(&x, &c), "a delay of 4 is refused");
}

static void
reads(void)
{
	uint8_t buf[20];
	model_init(&m);
	struct smartdv_spmi s = bus();
	m.irq_enable = 0xffff;
	m.control = 0xffffffff;
	smartdv_spmi_start(&s);
	CHECK(m.irq_enable == 0 && m.control == s.control, "the start masks the interrupts and writes the settings, the master disabled");

	for (unsigned n = 1; n <= 16; n++) {
		memset(buf, 0xee, sizeof(buf));
		const char *why = smartdv_spmi_read(&s, DEVICE, 0x1a, buf, n);
		CHECK(why == NULL && memcmp(buf, m.reg + 0x1a, n) == 0, "a read of 1 to 16 bytes gives the device's bytes in order");
		CHECK(buf[n] == 0xee, "and nothing past them");
		CHECK(((m.last_cmd >> 2) & 0x1f) == OP_READ && ((m.last_cmd >> 7) & 0xf) == DEVICE &&
		    ((m.last_cmd >> 11) & 0xf) == n - 1 && ((m.last_cmd >> 15) & 0xffff) == 0x1a && (m.last_cmd & 3) == 3,
		    "as one extended read of that device, count and address");
	}
	CHECK(smartdv_spmi_read(&s, DEVICE, 0xff, buf, 1) == NULL && buf[0] == m.reg[0xff], "the last register of the first 256");
	CHECK(smartdv_spmi_read(&s, DEVICE, 0xf0, buf, 16) == NULL && memcmp(buf, m.reg + 0xf0, 16) == 0, "sixteen bytes up to it");
	for (unsigned n = 1; n <= 8; n++) {
		CHECK(smartdv_spmi_read(&s, DEVICE, 0x1234, buf, n) == NULL && memcmp(buf, m.reg + 0x1234, n) == 0,
		    "a read above 0xff gives the device's bytes");
		CHECK(((m.last_cmd >> 2) & 0x1f) == OP_READ_LONG && ((m.last_cmd >> 15) & 0xffff) == 0x1234,
		    "as one long extended read");
	}
	CHECK(smartdv_spmi_read(&s, DEVICE, 0xfff8, buf, 8) == NULL && buf[7] == m.reg[0xffff], "the last register there is");
	CHECK(clean(), "nothing but reads, each with the master enabled for it alone and the answer's registers clean");

	unsigned before = m.commands;
	memset(buf, 0xee, sizeof(buf));
	CHECK(is(smartdv_spmi_read(&s, 16, 0, buf, 1), "no such SPMI device"), "device 16 is refused");
	CHECK(is(smartdv_spmi_read(&s, DEVICE, 0, buf, 0), "more bytes than one SPMI read holds, or none"), "no bytes are refused");
	CHECK(is(smartdv_spmi_read(&s, DEVICE, 0, buf, 17), "more bytes than one SPMI read holds, or none"), "17 bytes are refused");
	CHECK(is(smartdv_spmi_read(&s, DEVICE, 0x100, buf, 9), "more bytes than one SPMI read holds, or none"), "9 bytes above 0xff are refused");
	CHECK(is(smartdv_spmi_read(&s, DEVICE, 0xf1, buf, 16), "the read runs past the end of the device's registers"),
	    "a read across 0xff is refused");
	CHECK(is(smartdv_spmi_read(&s, DEVICE, 0xfff9, buf, 8), "the read runs past the end of the device's registers"),
	    "a read past 0xffff is refused");
	s.poll_us = 0;
	CHECK(is(smartdv_spmi_read(&s, DEVICE, 0, buf, 1), "the SPMI bus has no poll interval"), "no poll interval is refused");
	s.poll_us = 10;
	CHECK(m.commands == before && buf[0] == 0xee, "and none of them reached the bus or the buffer");
}

static void
failures(void)
{
	static const struct { uint32_t bit; const char *why; } faults[] = {
		{ SDV_SPMI_IRQ_NACK, "the device refused the command" },
		{ SDV_SPMI_IRQ_READ_PARITY, "the bytes read failed their parity" },
		{ SDV_SPMI_IRQ_BUS_TIMEOUT, "the SPMI bus timed out" },
		{ SDV_SPMI_IRQ_ABORT, "the SPMI command was aborted or lost its parity" },
		{ SDV_SPMI_IRQ_CMD_PARITY, "the SPMI command was aborted or lost its parity" },
		{ SDV_SPMI_IRQ_ADDR_PARITY, "the SPMI command was aborted or lost its parity" },
		{ SDV_SPMI_IRQ_WRITE_PARITY, "the SPMI command was aborted or lost its parity" },
	};
	uint8_t buf[4];
	model_init(&m);
	struct smartdv_spmi s = bus();
	smartdv_spmi_start(&s);

	memset(buf, 0xee, sizeof(buf));
	CHECK(is(smartdv_spmi_read(&s, 3, 0xb6, buf, 1), "no device answered at that address") && buf[0] == 0xee,
	    "a device that is not there: said, and the buffer left alone");
	for (unsigned i = 0; i < sizeof(faults) / sizeof(faults[0]); i++) {
		m.fault = faults[i].bit;
		CHECK(is(smartdv_spmi_read(&s, DEVICE, 0x1a, buf, 2), faults[i].why) && buf[0] == 0xee,
		    "a command that ends with an error: said, and its rubbish not taken");
		CHECK(clean(), "and the bus left as after a good one");
	}
	m.fault = 0;
	CHECK(smartdv_spmi_read(&s, DEVICE, 0x1a, buf, 2) == NULL && buf[0] == m.reg[0x1a], "the next read is good again");

	/* a DONE left standing by someone else is not this command's end */
	m.latency = 50;
	m.irq_status = SDV_SPMI_IRQ_DONE | SDV_SPMI_IRQ_NACK;
	CHECK(smartdv_spmi_read(&s, DEVICE, 0x06, buf, 2) == NULL && buf[0] == m.reg[6] && buf[1] == m.reg[7],
	    "an old end and an old error standing in the status are not taken for this command's");

	/* slow, but within the time */
	m.latency = SDV_SPMI_TIMEOUT_US / 10 - 5;
	m.waited = 0;
	CHECK(smartdv_spmi_read(&s, DEVICE, 0x06, buf, 2) == NULL, "a command that takes nearly 100 ms is waited for");
	/* never */
	m.latency = ~0u;
	m.waited = 0;
	memset(buf, 0xee, sizeof(buf));
	CHECK(is(smartdv_spmi_read(&s, DEVICE, 0x06, buf, 2), "the SPMI command did not end") && buf[0] == 0xee,
	    "a command that never ends fails");
	CHECK(m.waited >= SDV_SPMI_TIMEOUT_US && m.waited <= SDV_SPMI_TIMEOUT_US + 10, "after 100 ms, not sooner and not later");
	CHECK(clean(), "and the master is disabled again");
	/* one that ends at the very last look */
	m.latency = SDV_SPMI_TIMEOUT_US / 10;
	CHECK(smartdv_spmi_read(&s, DEVICE, 0x06, buf, 2) == NULL, "a command that ends at the last look is taken");
}

static void
writes(void)
{
	uint8_t bytes[16], was[256];
	model_init(&m);
	struct smartdv_spmi s = bus();
	smartdv_spmi_start(&s);
	m.may_write = true;
	for (unsigned n = 1; n <= 16; n++) {
		for (unsigned i = 0; i < n; i++) {
			bytes[i] = (uint8_t)(0xa0 + 5 * i + n);
		}
		memcpy(was, m.reg, sizeof(was));
		uint8_t *exact = malloc(n);     /* the sanitizer sees a byte past it */
		memcpy(exact, bytes, n);
		const char *why = smartdv_spmi_write(&s, DEVICE, 0x40, exact, n);
		free(exact);
		CHECK(why == NULL && memcmp(m.reg + 0x40, bytes, n) == 0, "1 to 16 bytes arrive in order");
		CHECK(memcmp(m.reg, was, 0x40) == 0 && memcmp(m.reg + 0x40 + n, was + 0x40 + n, sizeof(was) - 0x40 - n) == 0, "and nothing beside them");
		CHECK(((m.last_cmd >> 2) & 0x1f) == OP_WRITE && ((m.last_cmd >> 7) & 0xf) == DEVICE && ((m.last_cmd >> 11) & 0xf) == n - 1 &&
		    ((m.last_cmd >> 15) & 0xffff) == 0x40 && (m.last_cmd & 3) == 3, "as one extended write of that device, count and address");
	}
	CHECK(smartdv_spmi_write(&s, DEVICE, 0xff, bytes, 1) == NULL && m.reg[0xff] == bytes[0], "the last register");
	CHECK(clean(), "the master enabled for the command alone");
	CHECK(smartdv_spmi_read(&s, DEVICE, 0x40, was, 16) == NULL && memcmp(was, m.reg + 0x40, 16) == 0 && clean(), "a read after a write is a clean one");

	unsigned before = m.commands;
	CHECK(is(smartdv_spmi_write(&s, 16, 0, bytes, 1), "no such SPMI device"), "device 16 is refused");
	CHECK(is(smartdv_spmi_write(&s, DEVICE, 0, bytes, 0), "not a write one SPMI command holds") &&
	    is(smartdv_spmi_write(&s, DEVICE, 0, bytes, 17), "not a write one SPMI command holds") &&
	    is(smartdv_spmi_write(&s, DEVICE, 0xff, bytes, 2), "not a write one SPMI command holds"), "none, 17 and past the end are refused");
	s.poll_us = 0;
	CHECK(is(smartdv_spmi_write(&s, DEVICE, 0, bytes, 1), "the SPMI bus has no poll interval"), "no poll interval is refused");
	s.poll_us = 10;
	CHECK(m.commands == before, "and none of them reached the bus");
	CHECK(is(smartdv_spmi_write(&s, 3, 0x40, bytes, 1), "no device answered at that address"), "a device that is not there");
	m.fault = SDV_SPMI_IRQ_NACK;
	memcpy(was, m.reg, sizeof(was));
	bytes[0] = (uint8_t)~m.reg[0x40];
	CHECK(is(smartdv_spmi_write(&s, DEVICE, 0x40, bytes, 1), "the device refused the command") && memcmp(m.reg, was, sizeof(was)) == 0, "a refusal is said");
	m.fault = 0;
	m.latency = ~0u;
	CHECK(is(smartdv_spmi_write(&s, DEVICE, 0x40, bytes, 1), "the SPMI command did not end") && clean(), "and one that never ends");
}

int
main(void)
{
	settings();
	reads();
	failures();
	writes();
	printf("smartdv_spmi_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
