// SPDX-License-Identifier: MIT-0
/*
 * com.apple.uart.bluetooth as iOS's bluetoothd has it: drivers/bluetooth/bcm's hakios.bcm_bt_kctl.c and hakios.bcm_bt_host.c as
 * they stand, over the controller of tools/bt_host_model.h, with the kernel of tools/bt_kctl_kernel.h. It shows which phone
 * and which bt_vsc= has which layer, that the Galaxy S9's older table passes the same bytes as before, that a command of the
 * kernel's own goes out from either side and never into a client's packet, and that no lock is held while a byte is sent or
 * given to the socket but the sender's own. One scenario a process.
 */
#include <stdarg.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>
#include "bt_kctl_kernel.h"
#include "hakios.bcm_bt_internal.h"
#include "hakios.bcm_sco.h"
#include "hakios.bt_vsc.h"
#include "bt_host_model.h"

#define CHECK(x) do { if (!(x)) { printf("bt_kctl_test: line %d: %s\n%s", __LINE__, #x, said); exit(1); } } while (0)

static char said[1 << 16];
static size_t said_n;
static const char *vsc_arg;
static uint64_t now;                    /* ns */
static struct ctl chip;
static struct kern_ctl_reg control;
static uint8_t got[65536];
static size_t got_n;
static bool socket_full, line_held;
static void (*while_writing)(void);     /* what another thread does while bytes go out */
int locks_held;
static lck_mtx_t *pump_sees;            /* the lock a try finds taken */

struct hakios_bcm_bt_port *bt_port;
volatile bool bt_resident = true;
volatile SInt32 bt_busy;
const char *const bt_open_programs[] = { NULL };
struct h4_trace { size_t n; } bt_trace_out, bt_trace_in;
void bt_trace_start(bool payload) { (void)payload; }
void bt_trace_restart(void) {}
void bt_trace_bytes(struct h4_trace *t, const uint8_t *b, size_t n) { (void)b; t->n += n; }
bool bt_trace_on(void) { return false; }

int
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

bool PE_parse_boot_argn(const char *name, void *value, int size) { (void)name; (void)value; (void)size; return false; }

bool
PE_parse_boot_arg_str(const char *name, char *value, int size)
{
	if (strcmp(name, "bt_vsc") != 0 || vsc_arg == NULL) {
		return false;
	}
	(void)snprintf(value, (size_t)size, "%s", vsc_arg);
	return true;
}

uint64_t mach_absolute_time(void) { return now; }

void
lck_mtx_lock(lck_mtx_t *m)
{
	CHECK(!m->held);
	m->held = true;
	locks_held++;
}

void
lck_mtx_unlock(lck_mtx_t *m)
{
	CHECK(m->held);
	m->held = false;
	locks_held--;
}

bool
lck_mtx_try_lock(lck_mtx_t *m)
{
	if (m->held) {
		pump_sees = m;
		return false;
	}
	lck_mtx_lock(m);
	return true;
}

errno_t ctl_register(struct kern_ctl_reg *reg, kern_ctl_ref *ref) { control = *reg; *ref = &control; return 0; }

errno_t
ctl_enqueuedata(kern_ctl_ref ref, u_int32_t unit, void *b, size_t n, uint32_t flags)
{
	(void)ref;
	(void)flags;
	CHECK(locks_held == 0 && unit == 5 && got_n + n <= sizeof(got));
	if (socket_full) {
		return ENOBUFS;
	}
	memcpy(got + got_n, b, n);
	got_n += n;
	return 0;
}

/* ---- the serial port, with the controller at its end ---- */
static int uart_getc(void) { return ctl_byte(&chip); }

static bool
uart_write(const uint8_t *b, size_t n, uint32_t timeout_ms)
{
	void (*other)(void) = while_writing;

	(void)timeout_ms;
	CHECK(locks_held <= 1);                 /* the sender's */
	if (line_held) {
		return false;
	}
	for (size_t i = 0; i < n; i++) {
		if (i == n / 2 && other != NULL) {
			while_writing = NULL;
			other();
		}
		ctl_hears(&chip, b[i]);
	}
	return true;
}

static void uart_reset(void) { chip.out_r = chip.out_w; }
static bool uart_baud(uint32_t baud) { (void)baud; return true; }
static void uart_state(char *out, size_t cap) { (void)snprintf(out, cap, "-"); }
static uint32_t uart_errors(void) { return 0; }
static void uart_sleep(uint32_t ms) { now += ms * NSEC_PER_MSEC; }
static uint64_t uart_deadline(uint32_t ms) { return now + ms * NSEC_PER_MSEC; }
static bool uart_passed(uint64_t t) { return now >= t; }
static const struct bcm_link_ops ops = { say, uart_getc, uart_write, uart_reset, uart_baud, uart_state, uart_errors, uart_sleep,
	uart_deadline, uart_passed };
static struct hakios_bcm_bt_port port = { .link = { .ops = &ops, .baud = 4000000 } };

static const uint8_t own[6] = { 0x11, 0x12, 0x13, 0x14, 0x15, 0x16 };

static void
pump(void)
{
	/* a step goes out in one pass and its reply comes in a later one */
	for (int idle = 0; idle < 5; idle++) {
		int in = 0;

		bt_kctl_pump(&in);
		idle = in != 0 ? 0 : idle;
	}
}

/* the kernel's step 7, and bluetoothd's connection */
static void
begin(bool whole, const char *vsc)
{
	struct sockaddr_ctl at = { 5 };
	void *info;

	chip.extended = true;
	chip.credits = 1;
	port.whole_layer = whole;
	bt_port = &port;
	vsc_arg = vsc;
	CHECK(bt_layer_ask());
	bt_layer_start(own);
	bt_kctl_publish();
	CHECK(control.ctl_connect(&control, &at, &info) == 0);
	CHECK(chip.family == 0);                /* what the kernel read left no trace */
}

static errno_t
write_all(const uint8_t *b, size_t n)
{
	struct mbuf m = { b, n };

	return control.ctl_send(&control, 5, NULL, &m, 0);
}

static void
command(uint16_t op, const char *p, uint8_t n)
{
	uint8_t k[260] = { 1, (uint8_t)op, (uint8_t)(op >> 8), n };

	memcpy(k + 4, p, n);
	CHECK(write_all(k, 4u + n) == 0);
}

/* its reply's status, and nothing else come */
static uint8_t
ask(uint16_t op, const char *p, uint8_t n)
{
	uint8_t status;

	got_n = 0;
	command(op, p, n);
	pump();
	CHECK(got_n >= 7 && got[0] == 4 && got[1] == 0x0e && got_n == 3u + got[2] && (got[4] | got[5] << 8) == op);
	status = got[6];
	return status;
}

#define FE37 "\x01\x00\x01\x02\x01\x01\x40\x00\x30\x00\x1e\x00"
#define FE29 "\x01\x01\0\0\0\0\0\0\0"

static void
whole_layer(void)
{
	CHECK(bt_layer_on());
	CHECK(ask(0x0c03, "", 0) == 0);
	CHECK(ask(0x204a, "", 0) == 0 && got[7] == 5 && ask(0x2007, "", 0) == 0 && got[7] == 8 && chip.family == 0);
	CHECK(ask(0xfc01, (const char *)own, 6) == 0 && ctl_saw(&chip, 0xfc01) == 0);
	CHECK(ask(0x0c5a, "", 0) == 0 && ask(0xfc01, "\x21\x22\x23\x24\x25\x26", 6) == 0x0c && ask(0xfc18, "\0\0\0\x09\x3d\0", 6) == 0);
	CHECK(ask(0x2001, "\xff\xff\x0f\0\0\0\0\0", 8) == 0);
	CHECK(ask(0xfe37, FE37, 12) == 0 && ask(0xfe29, FE29, 9) == 0 && chip.scanning && ctl_saw(&chip, 0x2042) == 1);
	CHECK(ask(0xfe37, FE37, 12) == 0 && chip.scanning);
	CHECK(ask(0xfe2c, "\x03", 1) == 1);
	CHECK(control.ctl_disconnect(&control, 5, NULL) == 0);
	CHECK(strstr(said, "the last fe2c, without a reply 0000") != NULL && strstr(said, "command fe2c sub -1 status 01: refused") != NULL);
	CHECK(strstr(said, "26") == NULL || strstr(said, ":26") == NULL);
	CHECK(bt_trace_out.n > 0 && chip.complaints == 0);
}

static void pixel_default(void) { begin(true, NULL); whole_layer(); }
static void s9_asked(void) { begin(false, "2"); whole_layer(); }

/* bt_vsc=0, or nothing on the S9: every byte as it is */
static void
nothing_between(void)
{
	CHECK(!bt_layer_on() && ask(0xfdda, "", 0) == 1 && got_n == 7);
	CHECK(ask(0xfe37, FE37, 12) == 1 && ask(0x0c5a, "", 0) == 1 && ctl_saw(&chip, 0x1002) == 0);
	CHECK(control.ctl_disconnect(&control, 5, NULL) == 0 && strstr(said, "commands to the chip") == NULL);
}
static void s9_default(void) { begin(false, NULL); nothing_between(); }
static void pixel_off(void) { begin(true, "0"); nothing_between(); }

/* the S9 as it runs: bt_vsc=1 is hakios.bt_vsc.h and nothing more, byte for byte, both ways */
static void
s9_table(void)
{
	static struct bt_vsc plain;
	static struct ctl other;
	static uint8_t want[4096];
	static const struct { uint16_t op; uint8_t n; const char *p; } say_[] = {
		{ 0x0c03, 0, "" }, { 0x1002, 0, "" }, { 0xfdda, 0, "" }, { 0xfdfd, 1, "\0" }, { 0xfdfd, 1, "\x01" }, { 0xfce2, 1, "\x0d" },
		{ 0x0c5a, 0, "" }, { 0x2007, 0, "" }, { 0x204a, 0, "" }, { 0xfe3b, 1, "\x01" }, { 0xfe37, 12, FE37 }, { 0xfe29, 9, FE29 },
		{ 0xfe37, 12, FE37 }, { 0x2035, 7, "\x01\0\0\0\0\0\xc0" }, { 0xfc27, 2, "\0\0" },
	};

	begin(false, "1");
	CHECK(!bt_layer_on() && ctl_saw(&chip, 0x1002) == 0);
	plain.table = plain.log = true;
	other.extended = true;
	other.credits = 1;
	for (size_t i = 0; i < sizeof(say_) / sizeof(say_[0]); i++) {
		uint8_t k[260] = { 1, (uint8_t)say_[i].op, (uint8_t)(say_[i].op >> 8), say_[i].n }, out[BT_VSC_OUT_MAX];
		size_t want_n = 0;
		int b;

		memcpy(k + 4, say_[i].p, say_[i].n);
		for (size_t at = 0; at < 4u + say_[i].n; at++) {
			size_t n = bt_vsc_host_byte(&plain, k[at], out);

			for (size_t j = 0; j < n; j++) {
				ctl_hears(&other, out[j]);
			}
		}
		while ((b = ctl_byte(&other)) >= 0) {
			want_n += bt_vsc_chip_byte(&plain, (uint8_t)b, want + want_n);
		}
		got_n = 0;
		CHECK(write_all(k, 4u + say_[i].n) == 0);
		pump();
		CHECK(got_n == want_n && memcmp(got, want, want_n) == 0);
		CHECK(chip.commands == other.commands && chip.seen[chip.commands - 1] == other.seen[other.commands - 1]);
	}
}

/*
 * The scan's own steps while a client's long packet is on its way: the pump finds the sender busy, goes on reading, and leaves
 * the line alone; the packet arrives whole and the steps after it.
 */
static void
pump_once(void)
{
	int in = 0;

	bt_kctl_pump(&in);
	CHECK(pump_sees != NULL && locks_held == 1);
}

static void
two_threads(void)
{
	static uint8_t big[5 + 600] = { 2, 0x0b, 0x20, 600 & 0xff, 600 >> 8 };

	begin(true, NULL);
	CHECK(ask(0xfe37, FE37, 12) == 0 && ask(0xfe29, FE29, 9) == 0);
	got_n = 0;
	command(0xfe37, FE37, 12);              /* refused: its reply waits in the port */
	while_writing = pump_once;
	CHECK(write_all(big, sizeof(big)) == 0 && while_writing == NULL);
	pump();
	CHECK(chip.data == 1 && chip.scanning && chip.complaints == 0 && got_n == sizeof(big) + 7);
	/* half a packet, and the rest later: nothing of ours between them */
	got_n = 0;
	command(0xfe37, FE37, 12);
	CHECK(write_all(big, 300) == 0);
	pump();
	CHECK(chip.in_n == 300);
	CHECK(write_all(big + 300, sizeof(big) - 300) == 0);
	pump();
	CHECK(chip.data == 2 && chip.scanning && chip.complaints == 0 && got_n == sizeof(big) + 7);
}

/* no answer to a step; the socket full; the line held by the controller */
static void
failures(void)
{
	begin(true, NULL);
	CHECK(ask(0xfe37, FE37, 12) == 0 && ask(0xfe29, FE29, 9) == 0);
	chip.mute = 0x200c;                    /* no event mask was set: the legacy family */
	got_n = 0;
	command(0xfe37, FE37, 12);
	pump();
	now += 999 * NSEC_PER_MSEC;
	pump();
	CHECK(got_n == 0);
	now += 2 * NSEC_PER_MSEC;
	pump();
	CHECK(got_n == 7 && got[4] == 0x37 && got[6] == 0x0c && strstr(said, "given up") != NULL);
	chip.credits = 1;
	socket_full = true;
	got_n = 0;
	command(0x1009, "", 0);
	pump();
	CHECK(got_n == 0);
	socket_full = false;
	pump();
	CHECK(got_n == 13);
	line_held = true;
	{
		const uint8_t k[4] = { 1, 9, 0x10, 0 };

		CHECK(write_all(k, 4) == EIO && locks_held == 0);
	}
}

/* BlueTool leaves half a command behind, and bluetoothd comes */
static void
next_client(void)
{
	struct sockaddr_ctl at = { 5 };
	void *info;

	begin(true, NULL);
	CHECK(write_all((const uint8_t *)"\x01\x01\x10", 3) == 0);
	CHECK(control.ctl_connect(&control, &at, &info) == 0);
	CHECK(ask(0x1009, "", 0) == 0 && got_n == 13);
}

/* bt_sco=1's work (hakios.bcm_sco.h) */
static void
sco(void)
{
	bt_port = &port;
	chip.credits = 1;
	memcpy(chip.sco, "\0\x04\x01\x01\x01", 5);
	CHECK(bcm_sco_to_host(&port.link) && memcmp(chip.sco, "\x01\x04\x01\x01\x01", 5) == 0);
	CHECK(bcm_sco_to_host(&port.link) && ctl_saw(&chip, 0xfc1c) == 1);      /* already there: not written */
	chip.sco[0] = 0;
	chip.fail = 0xfc1c;
	chip.fail_status = 0;                   /* says yes and does nothing */
	CHECK(!bcm_sco_to_host(&port.link) && strstr(said, "does not say it does") != NULL);
	chip.fail_status = 1;
	CHECK(!bcm_sco_to_host(&port.link));
	chip.fail = 0xfc1d;
	CHECK(!bcm_sco_to_host(&port.link) && strstr(said, "left as it is") != NULL);
}

/* a controller that does not come back from the reset is not handed over */
static void
no_reset(void)
{
	chip.extended = true;
	chip.credits = 1;
	chip.mute = 0x0c03;
	port.whole_layer = true;
	bt_port = &port;
	CHECK(!bt_layer_ask());
}

int
main(void)
{
	void (*const all[])(void) = { pixel_default, s9_asked, s9_default, pixel_off, s9_table, two_threads, failures,
		next_client, sco, no_reset };
	int bad = 0;

	for (size_t i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
		int status = 0;
		pid_t p = fork();

		if (p == 0) {
			all[i]();
			exit(0);
		}
		waitpid(p, &status, 0);
		bad += status != 0;
	}
	printf("bt_kctl_test: %s\n", bad == 0 ? "ok" : "FAILED");
	return bad != 0;
}
