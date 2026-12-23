/* SPDX-License-Identifier: MIT-0 */
/*
 * What may be written to the Pixel 10's USB-C port controller (tools/lga-usbc-test.sh): the list
 * (drivers/usb/typec/max77779/hakios.max77779_tcpc_gate.h) asked about every register with every value, against the same
 * list said here again; and the bus (drivers/soc/lga/spmi/hakios.lga_spmi.c, as it stands), whose registers are a page of
 * memory here: nothing that is not on the list, and nothing without lga_spmi=3, may put a command there. A page that
 * keeps what is written is a bus on which every command ends well at once, for its status is written back.
 */
#include <stdio.h>
#include <string.h>
#include "lga_usbc_kernel.h"
#include "hakios.lga_spmi.h"
#include "hakios.max77779_tcpc_gate.h"

void test_starts(void);

static unsigned checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

static uint32_t page[0x300 / 4], arg;

int say(const char *fmt, ...) { (void)fmt; return 0; }
void lck_mtx_lock(lck_mtx_t *m) { CHECK(!m->held, "a lock taken once"); m->held = 1; }
void lck_mtx_unlock(lck_mtx_t *m) { CHECK(m->held, "a lock given back"); m->held = 0; }
void delay(int us) { (void)us; }

vm_offset_t
ml_io_map(vm_offset_t pa, vm_offset_t size)
{
	CHECK(pa == 0x053f1000 && size == sizeof(page), "the bus's block");
	return (vm_offset_t)page;
}

bool
PE_parse_boot_argn(const char *name, void *value, int size)
{
	CHECK(strcmp(name, "lga_spmi") == 0 && size == 4, "the bus's own argument");
	memcpy(value, &arg, 4);
	return true;
}

/* the list, said again: a one-byte value or a two-byte one, low byte first */
static bool
allowed(unsigned reg, unsigned n, uint32_t v)
{
	if (n == 1) {
		return (reg == 0x93 && v == 0x09) || (reg == 0x1a && v == 0x0a) || (reg == 0x14 && v == 0x04);
	}
	return n == 2 && ((reg == 0x10 && v >= 1 && v <= 3) || (reg == 0x12 && (v == 0 || v == 3)));
}

static void
list(void)
{
	unsigned wrong = 0, yes = 0;
	uint8_t b[4] = { 0 };

	for (unsigned reg = 0; reg < 0x200; reg++) {
		for (uint32_t v = 0; v < 0x10000; v++) {
			b[0] = (uint8_t)v;
			b[1] = (uint8_t)(v >> 8);
			for (unsigned n = v < 0x100 ? 1 : 2; n <= 2; n++) {
				bool is = max77779_tcpc_gate((uint16_t)reg, b, n) == NULL;
				wrong += is != allowed(reg, n, v);
				yes += is;
			}
		}
		memset(b, 0, sizeof(b));
		wrong += max77779_tcpc_gate((uint16_t)reg, b, 0) == NULL || max77779_tcpc_gate((uint16_t)reg, b, 3) == NULL ||
		    max77779_tcpc_gate((uint16_t)(reg | 0x9300), b, 1) == NULL;
	}
	CHECK(wrong == 0, "every register, every value: the list and nothing else");
	CHECK(yes == 8, "eight writes in all");
}

#define COMMAND page[0x10 / 4]
#define STATUS  page[0x08 / 4]
#define DATA0   page[0x14 / 4]

static void
bus(void)
{
	static const uint8_t joined = 0x09, apart = 0, sink = 0x0a, vbus = 0x33, clear[2] = { 3, 0 };

	for (arg = 0; arg <= 3; arg++) {
		memset(page, 0, sizeof(page));
		STATUS = 1;
		test_starts();
		COMMAND = 0;
		CHECK((hakios_lga_spmi_typec_write(0x93, &joined, 1) == NULL) == (arg == 3), "a write on the list: with lga_spmi=3 alone");
		CHECK((COMMAND != 0) == (arg == 3), "and it is the only way to the wires");
	}
	/* extended write (2) to device 4, one byte, at 0x93 */
	CHECK(COMMAND == (3u | 2u << 2 | 4u << 7 | 0u << 11 | 0x93u << 15) && DATA0 == 0x09, "one byte to the port controller's switch");
	CHECK(hakios_lga_spmi_typec_write(0x10, clear, 2) == NULL && COMMAND == (3u | 2u << 2 | 4u << 7 | 1u << 11 | 0x10u << 15) && DATA0 == 3,
	    "two alerts cleared");
	CHECK(hakios_lga_spmi_typec_write(0x1a, &sink, 1) == NULL && DATA0 == 0x0a, "a sink");
	COMMAND = 0;
	CHECK(hakios_lga_spmi_typec_write(0x93, &apart, 1) != NULL && hakios_lga_spmi_typec_write(0x23, &vbus, 1) != NULL &&
	    hakios_lga_spmi_typec_write(0x92, &joined, 1) != NULL && hakios_lga_spmi_typec_write(0x193, &joined, 1) != NULL && COMMAND == 0,
	    "nothing off the list reaches the wires, nor a register whose number only ends like one on it");
}

int
main(void)
{
	list();
	bus();
	printf("lga_usbc_gate_test: %u checks, %u failed\n", checks, failed);
	return failed != 0;
}
