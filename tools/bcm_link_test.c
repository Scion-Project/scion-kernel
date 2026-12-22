// SPDX-License-Identifier: MIT-0
/*
 * The conversation with a Broadcom Bluetooth controller (drivers/bluetooth/bcm/hakios.bcm_link.h) and the order it goes in
 * (hakios.bcm_bt.c, with its scan, hakios.bcm_bt_scan.c: the files themselves, over the few kernel functions below), against a
 * simulated controller (tools/bcm_chip_model.h). tools/bcm-link-test.sh builds it under the sanitizers and against copies with
 * one mistake each. The patch, the addresses and the names here are made up. It shows the order, the bytes, the waits and
 * what is said; not that a real controller does as the model does.
 */
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "bcm_chip_model.h"
#include "hakios.bcm_link.h"

static int checks, failed;
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); } } while (0)

/* ---- the kernel's side ---- */
static char said[1 << 18];
static size_t said_n;

static int
say(const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(said + said_n, sizeof(said) - said_n, fmt, ap);
	va_end(ap);
	said_n += n > 0 && said_n + (size_t)n < sizeof(said) ? (size_t)n : 0;
	return n;
}

struct arg {
	const char *name;
	uint32_t value;
};
static const struct arg *args;

static bool
PE_parse_boot_argn(const char *name, void *value, int size)
{
	(void)size;
	for (const struct arg *a = args; a != NULL && a->name != NULL; a++) {
		if (strcmp(a->name, name) == 0) {
			*(uint32_t *)value = a->value;
			return true;
		}
	}
	return false;
}

typedef int32_t SInt32;
typedef int wait_result_t, kern_return_t;
typedef struct thread *thread_t;
#define KERN_SUCCESS 0
#ifndef __unused
#define __unused __attribute__((unused))
#endif

static bool
OSCompareAndSwap(uint32_t was, uint32_t is, volatile SInt32 *at)
{
	if ((uint32_t)*at != was) {
		return false;
	}
	*at = (SInt32)is;
	return true;
}

static kern_return_t
kernel_thread_start(void (*run)(void *, wait_result_t), void *arg, thread_t *thread)
{
	*thread = NULL;
	run(arg, 0);
	return KERN_SUCCESS;
}
#define current_thread() NULL
#define terminate_nothing(t) ((void)(t))
#define thread_terminate terminate_nothing
#define thread_deallocate terminate_nothing
#define strlcpy(to, from, cap) ((void)snprintf(to, cap, "%s", from))

/* ---- the back end: the model's UART and power ---- */
static struct chip chip;
static uint32_t link_errors;
static unsigned powered_off, ttys, nodes, addresses;
static bool power_fails, node_says_address;
static uint8_t node_address[6];
static uint32_t node_speed;
static uint8_t file[1024];
static uint64_t file_size;
static uint8_t own[6];
static bool has_own;

static int m_getc(void) { return chip_byte(&chip); }
static bool
m_write(const uint8_t *b, size_t n, uint32_t timeout_ms)
{
	(void)timeout_ms;
	for (size_t i = 0; i < n; i++) {
		chip_hears(&chip, b[i]);
	}
	return true;
}
static void m_fifo_reset(void) { chip.out_r = chip.out_w; }
static bool
m_set_baud(uint32_t baud)
{
	chip.uart = baud;
	return baud >= 9600 && baud <= 12500000;
}
static void m_state(char *out, size_t cap) { snprintf(out, cap, "the model's UART"); }
static uint32_t m_errors(void) { return link_errors; }
static void m_sleep_ms(uint32_t ms) { chip.now += ms; }
static uint64_t m_deadline_ms(uint32_t ms) { return chip.now + ms; }
static bool m_passed(uint64_t deadline) { return chip.now >= deadline; }
static const struct bcm_link_ops ops = {
	.log = say, .getc = m_getc, .write = m_write, .fifo_reset = m_fifo_reset, .set_baud = m_set_baud, .state = m_state,
	.errors = m_errors, .sleep_ms = m_sleep_ms, .deadline_ms = m_deadline_ms, .passed = m_passed,
};

/* ---- the driver's own files ---- */
#include "hakios.bcm_bt.c"
#include "hakios.bcm_bt_scan.c"

void bt_tty_publish(void) { ttys++; }
void
HakiosBTNodeStart(const uint8_t *hci_address, uint32_t speed, bool say_address)
{
	nodes++;
	memcpy(node_address, hci_address, 6);
	node_speed = speed;
	node_says_address = say_address;
}

static bool
p_power_on(void)
{
	if (power_fails) {
		return false;
	}
	chip_power(&chip, true);
	m_sleep_ms(100);
	return true;
}
static void
p_power_off(const char *why)
{
	(void)why;
	chip_power(&chip, false);
	powered_off++;
}
static bool p_cts(void) { return true; }
static const uint8_t *
p_patch(char *name, size_t cap, uint64_t *size)
{
	snprintf(name, cap, "a made-up file");
	*size = file_size;
	return file_size != 0 ? file : NULL;
}
static bool
p_address(uint8_t want[6], const char **from)
{
	addresses++;
	memcpy(want, own, has_own ? 6 : 0);
	*from = "the test";
	return has_own;
}
static struct hakios_bcm_bt_port port;

/* ---- a patch: three Write_RAM with the description in the first, and Launch_RAM ---- */
static uint32_t
make_file(const char *description)
{
	uint32_t sum = 0;
	size_t at = 0;

	for (unsigned r = 0; r < 3; r++) {
		uint8_t n = (uint8_t)(r == 0 ? 4 + strlen(description) + 1 : 40 + r);

		file[at++] = 0x4c;
		file[at++] = 0xfc;
		file[at++] = n;
		for (unsigned i = 0; i < n; i++) {
			file[at + i] = i < 4 ? (uint8_t)(r * 0x40 >> (8 * i)) : r == 0 ? (uint8_t)description[i - 4] : (uint8_t)(i * 7 + r);
			sum = sum * 31 + file[at + i];
		}
		at += n;
	}
	memcpy(file + at, (const uint8_t[]){ 0x4e, 0xfc, 4, 0xff, 0xff, 0xff, 0xff }, 7);
	file_size = at + 7;
	return sum;
}

static const uint8_t OWN[6] = { 0xe7, 0xd9, 0xcb, 0xbd, 0xaf, 0x9c };           /* HCI's order */
static const uint8_t FACTORY[6] = { 0x5a, 0x6b, 0x7c, 0x8d, 0x9e, 0x3f };
#define DESCRIPTION "BCM4383A3 REL made up for a test"

/* a phone: `s9`, or as the Pixel 10's back end sets the link */
static void
fresh(bool s9)
{
	memset(&chip, 0, sizeof(chip));
	chip.launch_answers = true;
	chip.most_baud = 4000000;
	chip.uart = 115200;
	memcpy(chip.address, FACTORY, 6);
	port = (struct hakios_bcm_bt_port){
		.link = { .ops = &ops, .baud = 115200, .clock48_above = s9 ? 3000000 : 0, .chip = s9 ? NULL : "BCM4383",
		    .say_no_address = !s9, .address_required = !s9 },
		.power_on = p_power_on, .power_off = p_power_off, .clear_to_send = p_cts, .patch = p_patch, .address = p_address,
	};
	bt_port = &port;
	bt_resident = false;
	bt_busy = 0;
	memset(own_addr, 0, sizeof(own_addr));
	powered_off = ttys = nodes = addresses = 0;
	power_fails = false;
	link_errors = 0;
	args = NULL;
	memcpy(own, OWN, 6);
	has_own = true;
	said_n = 0;
	said[0] = 0;
	(void)p_power_on();
}

/* two neighbouring bytes of an address, whatever is between them, in any order: nothing of the kind may be said */
static bool
says_part_of(const uint8_t a[6])
{
	static const char *const forms[] = { "%02x:%02x", "%02X:%02X", "%02x%02x", "%02x %02x", "%02x-%02x" };

	for (unsigned i = 0; i < 5; i++) {
		for (unsigned f = 0; f < sizeof(forms) / sizeof(forms[0]); f++) {
			char t[16];

			snprintf(t, sizeof(t), forms[f], a[i], a[i + 1]);
			if (strstr(said, t) != NULL) {
				return true;
			}
			snprintf(t, sizeof(t), forms[f], a[i + 1], a[i]);
			if (strstr(said, t) != NULL) {
				return true;
			}
		}
	}
	return false;
}

/* ---- the link by itself ---- */
static void
commands(void)
{
	struct hci_local_version v;
	uint64_t before;
	static const uint8_t none[1] = { 0 };

	fresh(true);
	CHECK(bcm_link_identify(&port.link, "5", &v) && v.manufacturer == 0x000f && v.lmp_subver == 0x6100 && chip.resets == 1,
	    "identified: reset first, then its version");
	CHECK(strstr(said, "local name \"BCM4383 made up\"") != NULL && chip.complaints == 0, "its name");

	fresh(true);
	chip.chatter = true;
	CHECK(bcm_link_identify(&port.link, "5", &v), "events nobody asked for, and a stray byte, are passed over");
	CHECK(strstr(said, "while waiting for 0c03: event ff, 2 bytes, passed over") != NULL &&
	    strstr(said, "1 bytes before 0c03's answer were not a packet") != NULL, "... and said");

	fresh(true);
	CHECK(!bcm_link_command(&port.link, 0xfc99, none, 1, NULL, NULL, 3000, false) && strstr(said, "command fc99: status 01"),
	    "a status that is not 0 is a failure, and said");

	fresh(true);
	chip.dead = true;
	before = chip.now;
	CHECK(!bcm_link_identify(&port.link, "5", &v) && chip.now - before >= 3000 && chip.now - before < 3100,
	    "nobody answers: given up after three seconds");
	CHECK(strstr(said, "command 0c03: no answer in 3000 ms (the model's UART, 0 bytes not a packet, 0 receive errors)") != NULL,
	    "... with the UART's state");
}

static void
patches(void)
{
	uint32_t sum = make_file(DESCRIPTION);

	fresh(false);
	CHECK(bcm_link_patch(&port.link, "f", file, file_size) && chip.patched && chip.writes == 3 && chip.sum == sum,
	    "every record, whole and in order, then Launch_RAM");
	CHECK(chip.complaints == 0, chip.complaint);
	CHECK(chip.now >= chip.busy_until, "it is left alone while the patch starts");

	fresh(false);
	chip.launch_answers = false;
	CHECK(bcm_link_patch(&port.link, "f", file, file_size) && chip.patched && strstr(said, "Launch_RAM unanswered") != NULL,
	    "Launch_RAM may go unanswered");
	CHECK(chip.complaints == 0, chip.complaint);

	fresh(false);
	chip.bad_record = 2;
	CHECK(!bcm_link_patch(&port.link, "f", file, file_size) && !chip.patched && chip.records == 2 &&
	    strstr(said, "record 2 of 4 (fc4c) failed") != NULL, "a record refused ends it");

	fresh(false);
	CHECK(!bcm_link_patch(&port.link, "f", file, file_size - 8) && !chip.minidriver && chip.records == 0,
	    "a file cut short is not begun with");

	(void)make_file("BCM4361B2 REL made up for a test");
	fresh(false);
	CHECK(!bcm_link_patch(&port.link, "f", file, file_size) && !chip.minidriver &&
	    strstr(said, "DOES NOT SAY IT IS FOR THE BCM4383") != NULL, "another chip's patch is not begun with");
	fresh(true);
	CHECK(bcm_link_patch(&port.link, "f", file, file_size), "... where the phone's half names a chip, and only there");
	(void)make_file(DESCRIPTION);
}

static void
rates(void)
{
	fresh(true);
	CHECK(bcm_link_rate(&port.link, 4000000) && port.link.baud == 4000000 && chip.baud == 4000000 && chip.uart == 4000000,
	    "both ends at 4 Mbaud");
	CHECK(strstr(said, "fc45 not taken") != NULL, "a chip that does not know 0xFC45 goes on without it");
	fresh(true);
	CHECK(bcm_link_rate(&port.link, 3000000) && strstr(said, "fc45") == NULL, "0xFC45 only above 3 Mbaud");
	fresh(false);
	CHECK(bcm_link_rate(&port.link, 4000000) && strstr(said, "fc45") == NULL && chip.complaints == 0,
	    "and never where the phone's half does not ask for it");
	fresh(false);
	chip.most_baud = 3000000;
	CHECK(!bcm_link_rate(&port.link, 4000000) && strstr(said, "no answer at 4000000 baud") != NULL, "a chip that does not follow");
}

/* the address: written, asked for again, and where it has to be the phone's own, nothing less */
static void
address(bool required, bool want, bool refuses, bool ignores, bool silent, bool good, const char *what)
{
	uint8_t now[6];

	memcpy(now, OWN, 6);            /* left from before: it proves nothing */
	fresh(!required);
	chip.refuses_address = refuses;
	chip.ignores_address = ignores;
	chip.no_bd_addr = silent;
	CHECK(bcm_link_address(&port.link, want ? OWN : NULL, "the test", now) == good, what);
	if (good && !silent) {
		CHECK(memcmp(now, want && !refuses && !ignores ? OWN : FACTORY, 6) == 0, "the address given back is the chip's");
	}
	if (required) {
		CHECK(!says_part_of(OWN) && !says_part_of(FACTORY), "no part of an address is said");
	} else {
		CHECK(strstr(said, "9c") == NULL && strstr(said, "af") == NULL && strstr(said, "bd") == NULL, "at most its last two bytes are said");
	}
}

static void
addresses_(void)
{
	address(true, true, false, false, false, true, "the phone's own, taken");
	address(true, false, false, false, false, false, "no address of the phone's: not used with another");
	address(true, true, true, false, false, false, "the phone's refused: not used");
	address(true, true, false, true, false, false, "the phone's taken and not kept: not used");
	address(true, true, false, false, true, false, "nobody knows which it has: not used");
	address(false, true, false, false, false, true, "the S9: the phone's own");
	CHECK(strstr(said, "Write_BD_ADDR (0xFC01) ..:..:..:..:d9:e7 from the test\n") != NULL, "the S9's line, as it was");
	address(false, true, true, false, false, true, "the S9: refused, and it goes on with the chip's default");
	CHECK(strstr(said, "from the test: not taken; the chip keeps its default\n") != NULL, "the S9's line for that, as it was");
	address(false, false, false, false, false, true, "the S9 without one goes on");
	address(false, true, false, false, true, true, "the S9 not told which goes on");
}

/* ---- the whole order ---- */
static void
runs(void)
{
	static const struct arg slow[] = { { "bt_baud", 115200 }, { NULL, 0 } }, scan[] = { { "bt_scan", 1 }, { NULL, 0 } },
	    no_tty[] = { { "bt_tty", 0 }, { NULL, 0 } };

	for (int s9 = 0; s9 < 2; s9++) {
		fresh(s9);
		CHECK(!hakios_bcm_bt_run(&port, 5) && !chip.patched && chip.resets == 1, "step 5: the version, and no more");
		fresh(s9);
		CHECK(!hakios_bcm_bt_run(&port, 6) && chip.patched && chip.baud == 115200 && addresses == 0 && chip.resets == 2,
		    "step 6: patched, reset again, and no more");
		CHECK(strstr(said, "before the patch 3.1.0 build 0, after it 3.1.25 build 291") != NULL &&
		    strstr(said, "nothing changed") == NULL, "before and after the patch");
		fresh(s9);
		CHECK(hakios_bcm_bt_run(&port, 7) && bt_resident && ttys == 1 && nodes == 1 && bt_busy == 0, "step 7: up and kept");
		CHECK(chip.baud == 4000000 && port.link.baud == 4000000 && node_speed == 4000000 && powered_off == 0, "... at 4 Mbaud");
		CHECK(memcmp(node_address, OWN, 6) == 0 && node_says_address == (s9 == 1), "... iOS given the phone's own address");
		CHECK(chip.complaints == 0, chip.complaint);
		CHECK(s9 || (!says_part_of(OWN) && !says_part_of(FACTORY)), "no part of an address in a whole run's log");
		said_n = 0;
		hakios_bt_console("");
		CHECK(strstr(said, "up, patched, 4000000 baud") != NULL && (s9 || !says_part_of(OWN)), "the console's bt");
		said_n = 0;
		hakios_bt_console("scan");
		CHECK(strstr(said, "scan: 2 devices (1 BR/EDR, 1 LE), 2 reports") != NULL && bt_busy == 0 && port.link.event == NULL,
		    "the console's bt scan");
		CHECK((strstr(said, "Keys") != NULL) == (s9 == 1) && (strstr(said, "Band") != NULL) == (s9 == 1) &&
		    (strstr(said, "02:01") != NULL) == (s9 == 1), "a neighbour's name and address are said on the S9 alone");
	}
	/* a rate the chip does not follow: started again, patched again, kept at the first one */
	fresh(false);
	chip.most_baud = 3000000;
	CHECK(hakios_bcm_bt_run(&port, 7) && powered_off == 1 && chip.powers == 2 && chip.patched && chip.baud == 115200 &&
	    chip.uart == 115200 && node_speed == 115200, "a rate that does not take");
	CHECK(chip.complaints == 0 && memcmp(chip.address, OWN, 6) == 0, "... the address set after that");
	fresh(false);
	args = slow;
	CHECK(hakios_bcm_bt_run(&port, 7) && chip.baud == 115200 && chip.powers == 1, "bt_baud=115200: no change of rate");
	fresh(false);
	args = no_tty;
	CHECK(hakios_bcm_bt_run(&port, 7) && ttys == 0 && nodes == 0 && bt_resident, "bt_tty=0");
	fresh(false);
	args = scan;
	CHECK(hakios_bcm_bt_run(&port, 7) && chip.inquiries == 1 && bt_busy == 0, "bt_scan=1");
	/* what has to end it, and leave nothing for the console or iOS */
	for (int why = 0; why < 5; why++) {
		static const char *const what[] = { "no address of the phone's", "the address not kept", "no patch", "the chip silent",
			"another chip's patch" };

		fresh(false);
		has_own = why != 0;
		chip.ignores_address = why == 1;
		chip.dead = why == 3;
		if (why == 2) {
			file_size = 0;
		} else if (why == 4) {
			(void)make_file("BCM4361B2 REL made up for a test");
		}
		CHECK(!hakios_bcm_bt_run(&port, 7) && !bt_resident && ttys == 0 && nodes == 0, what[why]);
		said_n = 0;
		hakios_bt_console("scan");
		CHECK(strstr(said, "the chip is not up") != NULL && chip.inquiries == 0, "the console refuses then");
		(void)make_file(DESCRIPTION);
	}
	fresh(true);
	has_own = false;
	CHECK(hakios_bcm_bt_run(&port, 7) && memcmp(node_address, FACTORY, 6) == 0, "the S9 without an address: the chip's default, as it was");
}

int
main(void)
{
	(void)make_file(DESCRIPTION);
	commands();
	patches();
	rates();
	addresses_();
	runs();
	printf("bcm_link_test: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
