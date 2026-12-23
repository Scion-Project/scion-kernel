// SPDX-License-Identifier: MIT-0
/*
 * The Pixel 10's Bluetooth from its boot argument to a chip iOS may have (tools/lga-bt-test.sh): drivers/bluetooth/lga's three
 * files and the shared half's (drivers/bluetooth/bcm), as they stand, over a made-up phone: the serial port of
 * tools/dw_uart_model.h with the controller of tools/bcm_chip_model.h at its pads, and a CPM, pads, a vendor partition and a
 * boot loader's tree that do what each scenario says. A scenario is a process of its own, for the driver runs once in a
 * kernel's life. The phone here forgives nothing: a register read without its clock, a byte with the pads elsewhere or the
 * chip without power is counted. Every address and the patch are made up.
 *
 * It shows the order, the waits, the bytes and what is left behind after a failure. It does not show that the addresses, the
 * clocks' and pads' numbers and the two power lines are the phone's: those are from its device tree and Google's sources.
 */
#include <stdarg.h>
#include <sys/wait.h>
#include <unistd.h>
#include "lga_bt_kernel.h"
#include "hakios.bcm_bt_internal.h"
#undef snprintf
#include "hakios.dw_uart_regs.h"
#include "hakios.lga_abl.h"
#include "hakios.lga_bt_plan.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_gpio.h"
#include "hakios.vendor_file.h"
#include "bcm_chip_model.h"
#include "bcm_made_up.h"
#include "dw_uart_model.h"

void test_starts(void);

/* ---- the kernel ---- */
static char said[1 << 18];
static size_t said_n;
static double now_us;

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
static bool told(const char *text) { return strstr(said, text) != NULL; }

static struct arg {
	const char *name;
	uint32_t value;
} args[16];
static unsigned nargs;
static void arg(const char *name, uint32_t value) { args[nargs++] = (struct arg){ name, value }; }

bool
PE_parse_boot_argn(const char *name, void *value, int size)
{
	(void)size;
	for (unsigned i = 0; i < nargs; i++) {
		if (strcmp(args[i].name, name) == 0) {
			*(uint32_t *)value = args[i].value;
			return true;
		}
	}
	return false;
}

/* ---- the phone ---- */
static struct chip chip;
static struct {
	bool subsystem, domain, clock_set, clock_port, reset;
	uint32_t words[3];
	uint32_t function[32];                  /* of the pads of LSIO_E */
	bool driven[32];
	bool reg_on, le;
	double reg_low_at;                      /* when BT_REG_ON last went low, and for how long it was then */
	double low_for;
	unsigned bad;                           /* something a real one would not forgive */
	const char *bad_what;
	const char *fails;                      /* what the CPM or the pads do not do */
	unsigned pad_sets;
	bool is_phone, has_address;
	unsigned storage_after, wifi_after;     /* seconds; ~0u: never */
	unsigned vendor_opens, vendor_open_now;
	char slot;
	bool no_file;
	unsigned ttys, nodes;
	uint8_t node_address[6];
	bool node_says_address;
} P;

static void
bad(const char *what)
{
	if (P.bad++ == 0) {
		P.bad_what = what;
	}
}

static bool port_lives(void) { return P.subsystem && P.domain && P.clock_set && P.clock_port && P.reset; }
static bool
wired(void)
{
	return P.function[24] == 2 && P.function[25] == 2 && P.function[26] == 2 && P.function[27] == 2;
}

/* a byte left the port's pad */
static void
to_chip(uint8_t b)
{
	double r = rate();

	if (!wired() || !P.reg_on) {
		bad("a byte to a chip that has no power or no wires");
		return;
	}
	chip.uart = r > chip.baud * 0.97 && r < chip.baud * 1.03 ? chip.baud : (uint32_t)r;
	chip_hears(&chip, b);
}

static void
tick(double us)
{
	static double credit;

	while (us > 0) {
		double part = us < 20 ? us : 20;

		us -= part;
		now_us += part;
		chip.now = (uint64_t)(now_us / 1000);
		if (port_lives()) {
			passes(part);
		}
		M.cts = P.reg_on && wired() && chip.now >= chip.busy_until;
		/* what the chip says, as fast as its rate, held back by RTS */
		credit += part * chip.baud / 1e7;
		while (credit >= 1) {
			credit -= 1;
			if (M.rx_n < M.depth / 2 && wired() && P.reg_on) {
				int c;
				double r = rate();

				chip.uart = r > chip.baud * 0.97 && r < chip.baud * 1.03 ? chip.baud : (uint32_t)r;
				if ((c = chip_byte(&chip)) >= 0) {
					arrives((uint8_t)c);
				}
			}
		}
		if (us > 10000 && M.tx_n == 0 && chip.out_r == chip.out_w) {
			now_us += us;                   /* nothing on its way: the rest at once */
			us = 0;
		}
	}
	chip.now = (uint64_t)(now_us / 1000);
	M.cts = P.reg_on && wired() && chip.now >= chip.busy_until;
}

void delay(int us) { tick(us); }
void delay_for_interval(uint32_t n, uint64_t unit) { tick((double)n * (double)unit / 1000); }
uint64_t mach_absolute_time(void) { return (uint64_t)(now_us * 1000); }
void
clock_interval_to_deadline(uint32_t n, uint64_t unit, uint64_t *deadline)
{
	*deadline = mach_absolute_time() + n * unit;
}
static void (*call)(thread_call_param_t, thread_call_param_t);
thread_call_t
thread_call_allocate(void (*f)(thread_call_param_t, thread_call_param_t), void *unused)
{
	(void)unused;
	call = f;
	return &call;
}
void
thread_call_enter_delayed(thread_call_t which, uint64_t deadline)
{
	(void)which;
	now_us = (double)deadline / 1000;
	call(NULL, NULL);
}

#define PORT_VA 0x10000u
#define SET_VA  0x20000u
vm_offset_t
ml_io_map(uint64_t pa, uint64_t size)
{
	if (pa == 0x3a352000 && size == 0x100) {
		return PORT_VA;
	}
	if (pa == 0x3a350000 && size == 12) {
		return SET_VA;
	}
	bad("a block it has no business with is mapped");
	return 0;
}
uint32_t
ml_io_read32(uintptr_t va)
{
	if (!port_lives()) {
		bad("a register read without power or clock");
		return ~0u;
	}
	if (va >= SET_VA) {
		return P.words[(va - SET_VA) / 4];
	}
	if (P.words[0] != 2 || P.words[1] != 0 || P.words[2] != 0) {
		bad("the port used before its set is a serial port");
	}
	return m_rd(NULL, (uint32_t)(va - PORT_VA));
}
void
ml_io_write32(uintptr_t va, uint32_t v)
{
	if (!port_lives()) {
		bad("a register written without power or clock");
	} else if (va >= SET_VA) {
		P.words[(va - SET_VA) / 4] = P.fails != NULL && strcmp(P.fails, "words") == 0 ? 1 : v;
	} else {
		m_wr(NULL, (uint32_t)(va - PORT_VA), v);
	}
}
bool lga_board_is_phone(void) { return P.is_phone; }
bool hakios_sta_present(void) { return now_us >= P.wifi_after * 1e6; }

/* ---- the CPM and the pads ---- */
static const char *
does(const char *what)
{
	return P.fails != NULL && strcmp(P.fails, what) == 0 ? "the test says no" : NULL;
}
const char *
hakios_lga_cpm_power_get(uint8_t subsystem, uint32_t *state)
{
	*state = P.subsystem ? 3 : 0;
	return subsystem == 28 ? does("state") : "another subsystem";
}
const char *
hakios_lga_cpm_power_set(uint8_t subsystem, bool on)
{
	const char *why = subsystem == 28 && on ? does("power") : "another subsystem, or off";
	P.subsystem |= why == NULL;
	return why;
}
const char *
hakios_lga_cpm_domain(uint8_t group, uint8_t id, bool on)
{
	const char *why = group == 5 && id == 0 && on ? does("domain") : "another domain, or off";
	P.domain |= why == NULL;
	return why;
}
const char *
hakios_lga_cpm_clock(uint8_t block, uint8_t id, bool running)
{
	const char *why = block == 2 && (id == 0x1e || id == 0x06) ? does(id == 0x06 ? "clock 6" : "clock 1e") : "another clock";
	if (why == NULL) {
		*(id == 0x1e ? &P.clock_port : &P.clock_set) = running;
	}
	return why;
}
const char *
hakios_lga_cpm_reset(uint8_t block, uint8_t id, bool released)
{
	const char *why = block == 2 && id == 0x16 && released ? does("reset") : "another reset";
	P.reset |= why == NULL;
	return why;
}
const char *
hakios_lga_cpm_pmic_pad(uint16_t pad, struct cpm_pmic_pad *state)
{
	if (pad != 38 && pad != 39) {
		return "another pad";
	}
	*state = (struct cpm_pmic_pad){ true, pad == 38 ? P.reg_on : P.le };
	return does("pad read");
}
const char *
hakios_lga_cpm_bt_pad(uint16_t pad, bool high)
{
	uint32_t allowed = 0;

	if (!PE_parse_boot_argn("lga_bt_power", &allowed, sizeof(allowed)) || allowed != 1) {
		bad("a power line set without lga_bt_power=1");
		return "not allowed";
	}
	P.pad_sets++;
	if (does(pad == 38 ? high ? "pad 38 high" : "pad 38 low" : "pad 39") != NULL && !(P.pad_sets > 3)) {
		return "the test says no";
	}
	if (pad == 39) {
		P.le = high;
		return NULL;
	}
	if (high && !P.reg_on) {
		P.low_for = now_us - P.reg_low_at;
		if (!P.le) {
			bad("the chip switched on without its other line");
		}
	}
	if (!high) {
		P.reg_low_at = now_us;
	}
	P.reg_on = high;
	chip_power(&chip, high);
	return NULL;
}
const char *
hakios_lga_gpio_read(enum lga_gpio_bank bank, uint32_t pad, struct lga_pad_state *state)
{
	if (bank != LGA_GPIO_LSIOE || pad < 24 || pad > 27 || !P.subsystem) {
		bad("another pad, or one without power");
		return "no such pad";
	}
	*state = (struct lga_pad_state){ .function = P.function[pad] };
	return NULL;
}
const char *
hakios_lga_gpio_function(enum lga_gpio_bank bank, uint32_t pad, uint32_t function)
{
	if (bank != LGA_GPIO_LSIOE || pad < 24 || pad > 27 || function > 8) {
		bad("another pad");
		return "no such pad";
	}
	if (pad == 26 && function == 1 && does("pad 26") != NULL) {
		return "the test says no";
	}
	P.function[pad] = 1u << function;
	return NULL;
}

/* ---- what the phone has ---- */
static const uint8_t WRITTEN[6] = { 0x9c, 0xaf, 0xbd, 0xcb, 0xd9, 0xe7 };       /* OWN, first byte first */
bool
hakios_lga_abl_address(const char *name, uint8_t address[6])
{
	if (strcmp(name, "bt_addr") != 0 || !P.has_address) {
		return false;
	}
	memcpy(address, WRITTEN, 6);
	return true;
}
char hakios_lga_abl_slot(void) { return P.slot; }
int
hakios_vendor_open(char slot, struct hakios_vendor **vendor)
{
	if (slot != P.slot) {
		bad("the other half's files");
	}
	P.vendor_opens++;
	if (now_us < P.storage_after * 1e6) {
		return ENXIO;
	}
	P.vendor_open_now++;
	*vendor = (struct hakios_vendor *)&P;
	return 0;
}
int
hakios_vendor_file(struct hakios_vendor *vendor, const char *path, uint64_t most, const uint8_t **data, uint64_t *size)
{
	(void)vendor;
	if (P.no_file || strcmp(path, "/firmware/brcm/BCM.hcd") != 0 || most < 628216) {
		return ENOENT;
	}
	*data = file;
	*size = file_size;
	return 0;
}
void hakios_vendor_close(struct hakios_vendor *vendor) { (void)vendor; P.vendor_open_now--; }

/* ---- what the shared half hands over to ---- */
/* the layer for bluetoothd has a test of its own (tools/bt-host-test.sh): here, that this phone asks for all of it */
bool bt_layer_ask(void) { return bt_port->whole_layer; }
void bt_layer_start(const uint8_t a[6]) { (void)a; }
void bt_tty_publish(void);
void bt_tty_publish(void) { P.ttys++; }
void HakiosBTNodeStart(const uint8_t *, uint32_t, bool);
void
HakiosBTNodeStart(const uint8_t *hci_address, uint32_t speed, bool say_address)
{
	(void)speed;
	P.nodes++;
	memcpy(P.node_address, hci_address, 6);
	P.node_says_address = say_address;
}
void hakios_bt_console(const char *arg);

/* ---- the scenarios ---- */
static void
fresh(uint32_t step)
{
	memset(&P, 0, sizeof(P));
	P.is_phone = P.has_address = true;
	P.slot = 'b';
	P.wifi_after = 30;
	P.words[0] = P.words[1] = P.words[2] = 1;
	for (unsigned i = 0; i < 32; i++) {
		P.function[i] = 1;              /* a plain pad */
	}
	M = (struct model){ .there = true, .has_afce = true, .depth = 256, .dlf_mask = 15, .clock_hz = 200000000, .goes = to_chip };
	memset(&chip, 0, sizeof(chip));
	chip.launch_answers = true;
	chip.most_baud = 4000000;
	memcpy(chip.address, FACTORY, 6);
	(void)make_file(DESCRIPTION);
	nargs = 0;
	arg("lga_bt", step);
	arg("lga_bt_power", 1);
	arg("lga_wifi", 5);
}

static void
without(const char *name)
{
	for (unsigned i = 0; i < nargs; i++) {
		if (strcmp(args[i].name, name) == 0) {
			args[i].name = "-";
		}
	}
}

/* no part of any address, whatever happened; nothing a phone would not forgive */
static void
clean(void)
{
	CHECK(P.bad == 0, P.bad_what);
	CHECK(chip.complaints == 0, chip.complaint);
	CHECK(M.lost == 0 && M.tx_over == 0, "no byte lost in the port");
	CHECK(!says_part_of(said, OWN) && !says_part_of(said, FACTORY), "no part of an address in the log");
	CHECK(P.vendor_open_now == 0, "the vendor partition is closed again");
}

/* nothing of the chip or its port left on, and the pads as they were */
static void
all_off(void)
{
	CHECK(!P.reg_on && !P.le && !P.clock_port && !P.clock_set, "the chip has no power, its lines as found, the port no clock");
	for (unsigned i = 24; i < 28; i++) {
		CHECK(P.function[i] == 1, "the pads as they were found");
	}
	CHECK(P.ttys == 0 && P.nodes == 0, "iOS is given nothing");
	clean();
}

static void
s_steps(void)
{
	fresh(1);
	test_starts();
	CHECK(told("subsystem is in state 0") && told("BT_REG_ON: low, an output") && told("lga_bt: the low-energy half's line: low"), "1: a look");
	CHECK(!P.subsystem && P.pad_sets == 0 && P.vendor_opens == 0, "... and only that");
	all_off();
}
static void
s_step2(void)
{
	fresh(2);
	without("lga_bt_power");
	without("lga_wifi");
	test_starts();
	CHECK(told("FIFOs of 256, a divisor with 4 bits") && told("words were 1, 1, 1") && P.words[0] == 2, "2: the port is found");
	CHECK(P.pad_sets == 0 && M.wire_n == 0 && !told("hears what it sends"), "... nothing else");
	all_off();
}
static void
s_step3(void)
{
	fresh(3);
	without("lga_bt_power");
	without("lga_wifi");
	test_starts();
	CHECK(told("the port hears what it sends itself at 115200 baud") && M.wire_n == 0 && P.pad_sets == 0, "3: the loop, nothing at the pads");
	all_off();
}
static void
s_step4(void)
{
	fresh(4);
	test_starts();
	CHECK(told("THE CHIP HAS POWER; CTS is low") && chip.powers == 1 && M.wire_n == 0, "4: the chip on, not a byte to it");
	CHECK(P.low_for >= 30000 && now_us >= 30e6, "its switch off for 30 ms first, and Wi-Fi waited for");
	CHECK(P.vendor_opens == 0, "no patch asked for");
	all_off();
}
static void
s_step5(void)
{
	fresh(5);
	test_starts();
	CHECK(told("bt: 5: local name \"BCM4383 made up\"") && chip.resets == 1 && !chip.patched && P.vendor_opens == 0, "5: the ROM's version and name");
	all_off();
}
static void
s_step6(void)
{
	fresh(6);
	P.storage_after = 20;
	test_starts();
	CHECK(told("local name \"BCM4383 made up, patched\"") && chip.writes == 3 && P.vendor_opens > 10, "6: patched, the storage waited for");
	CHECK(told("/vendor/firmware/brcm/BCM.hcd") && chip.baud == 115200, "... with the phone's file, at the first rate");
	all_off();
}
static void
s_step7(void)
{
	fresh(7);
	test_starts();
	CHECK(P.reg_on && P.le && P.clock_port && wired() && told("THE CHIP IS UP"), "7: the chip stays");
	CHECK(chip.patched && chip.baud == 4000000 && M.mcr == 0x22 && M.dll == 3 && M.dlf == 2, "patched, both ends at 4 Mbaud with flow control");
	CHECK(memcmp(chip.address, OWN, 6) == 0 && memcmp(P.node_address, OWN, 6) == 0, "with the phone's own address, in HCI's order");
	CHECK(P.ttys == 1 && P.nodes == 1 && !P.node_says_address && chip.powers == 1, "iOS may have it, and its registry entry does not say the address");
	hakios_bt_console("");
	hakios_bt_console("scan");
	CHECK(told("4000000 baud with RTS/CTS") && chip.inquiries == 1 && !told("Keys") && !told("Band"), "the console's bt and bt scan; no neighbour's name");
	clean();
}
static void
s_slow_chip(void)
{
	fresh(7);
	chip.most_baud = 3000000;
	test_starts();
	CHECK(P.reg_on && chip.powers == 2 && chip.patched && chip.baud == 115200 && M.mcr == 2 && P.nodes == 1, "a rate not followed: started and patched again at the first");
	CHECK(memcmp(chip.address, OWN, 6) == 0, "... with its address");
	clean();
}
static void
s_no_address(void)
{
	fresh(7);
	P.has_address = false;
	test_starts();
	CHECK(told("HAS NO BLUETOOTH ADDRESS OF THE PHONE'S") && P.pad_sets == 0 && !P.subsystem && P.vendor_opens == 0, "no address: nothing is switched on");
	all_off();
}
static void
s_address_not_taken(void)
{
	fresh(7);
	chip.ignores_address = true;
	test_starts();
	CHECK(told("DOES NOT HAVE THE PHONE'S OWN ADDRESS") && chip.patched, "a chip that keeps another address is not used");
	all_off();
}
static void
s_no_leave(void)
{
	fresh(7);
	without("lga_bt_power");
	test_starts();
	CHECK(told("not without lga_bt_power=1") && P.pad_sets == 0 && !P.subsystem && P.vendor_opens == 0, "without lga_bt_power=1 nothing is switched on");
	all_off();
}
static void
s_no_wifi(void)
{
	fresh(5);
	without("lga_wifi");
	arg("lga_wifi", 4);
	test_starts();
	CHECK(told("Wi-Fi is not brought up in this run") && !P.subsystem && now_us < 5e6, "Wi-Fi not asked for: not waited for either");
	all_off();
}
static void
s_wifi_never(void)
{
	fresh(5);
	P.wifi_after = ~0u;
	test_starts();
	CHECK(told("no Wi-Fi after 420 s") && !P.subsystem && P.pad_sets == 0, "Wi-Fi never up: the chip is left alone");
	all_off();
}
static void
s_alone(void)
{
	fresh(5);
	without("lga_wifi");
	arg("lga_bt_alone", 1);
	test_starts();
	CHECK(told("Wi-Fi is not waited for") && chip.resets == 1 && now_us < 10e6, "lga_bt_alone=1 goes on without it");
	all_off();
}
static void
s_not_the_phone(void)
{
	fresh(7);
	P.is_phone = false;
	test_starts();
	CHECK(told("this is not the phone") && !told("BT_REG_ON") && !P.subsystem, "in QEMU nothing is touched");
	all_off();
}
static void
s_no_such_step(void)
{
	fresh(8);
	test_starts();
	CHECK(told("no step 8") && call == NULL, "no step 8");
	fresh(0);
	said_n = 0;
	said[0] = 0;
	test_starts();
	CHECK(said[0] == 0 && call == NULL, "lga_bt=0 says nothing");
	all_off();
}
static void
s_no_file(void)
{
	fresh(6);
	P.no_file = true;
	test_starts();
	CHECK(told("no patch from the phone's /vendor/firmware/brcm/BCM.hcd") && P.pad_sets == 0 && !P.subsystem, "no patch: nothing is switched on");
	all_off();
}
static void
s_no_storage(void)
{
	fresh(6);
	P.storage_after = ~0u;
	test_starts();
	CHECK(told("no storage; the root") && now_us < 70e6 && now_us > 60e6 && !P.subsystem, "no storage: a minute, then not");
	all_off();
}
static void
s_other_patch(void)
{
	fresh(6);
	(void)make_file("BCM4361B2 REL made up for a test");
	test_starts();
	CHECK(told("DOES NOT SAY IT IS FOR THE BCM4383") && !chip.minidriver, "another chip's patch");
	all_off();
}
static void
s_dead_chip(void)
{
	fresh(7);
	chip.dead = true;
	test_starts();
	CHECK(told("command 0c03: no answer in 3000 ms (CTS low, ready") && chip.powers == 1, "a chip that says nothing");
	all_off();
}
static void
s_no_loop(void)
{
	fresh(7);
	M.deaf = true;
	test_starts();
	CHECK(told("does not hear what it sends itself") && P.pad_sets == 0, "a port that does not hear itself: the chip stays off");
	all_off();
}
static void
s_no_port(void)
{
	fresh(7);
	M.there = false;
	test_starts();
	CHECK(told("no serial port answers there") && P.pad_sets == 0, "no port there");
	all_off();
}

static const char *failing;
static void
s_failing(void)
{
	fresh(7);
	P.fails = failing;
	test_starts();
	CHECK(P.ttys == 0 && told("the test says no") != (strcmp(failing, "words") == 0), failing);
	CHECK(strncmp(failing, "pad 3", 5) == 0 || chip.powers == 0, "a failure before the chip's own lines leaves it off");
	all_off();
}
static void
s_found_on(void)
{
	fresh(5);
	P.le = true;
	P.function[24] = 0x5;                   /* no one function: left as the last word said */
	test_starts();
	CHECK(P.le && !P.reg_on && P.function[24] == 2 && P.function[25] == 1, "a line found high is left high");
	clean();
}

static void
scenario(void (*what)(void))
{
	int status;
	pid_t p;

	fflush(stdout);
	p = fork();
	if (p == 0) {
		checks = failed = 0;
		what();
		if (failed != 0) {
			printf("%s", said);
		}
		fflush(stdout);
		_exit(failed != 0);
	}
	checks++;
	if (p < 0 || waitpid(p, &status, 0) != p || status != 0) {
		failed++;
	}
}

static void
plans(void)
{
	struct lga_bt_plan p = { 0 };
	uint8_t hci[6];

	CHECK(!lga_bt_plan(0, &p) && !lga_bt_plan(8, &p) && !p.port, "no step 0, no step 8");
	CHECK(lga_bt_plan(1, &p) && !p.port && !p.loop && !p.power && !p.talk && !p.patch && !p.address, "1 reads");
	CHECK(lga_bt_plan(3, &p) && p.port && p.loop && !p.power, "3 does not switch the chip on");
	CHECK(lga_bt_plan(4, &p) && p.power && !p.talk, "4 does not talk");
	CHECK(lga_bt_plan(5, &p) && p.talk && !p.patch && !p.address, "5 needs no file");
	CHECK(lga_bt_plan(6, &p) && p.patch && !p.address, "6 needs no address");
	CHECK(lga_bt_plan(7, &p) && p.patch && p.address, "7 needs both");
	lga_bt_hci_order(WRITTEN, hci);
	CHECK(memcmp(hci, OWN, 6) == 0, "an address turned round");
}

int
main(void)
{
	static void (*const all[])(void) = {
		s_steps, s_step2, s_step3, s_step4, s_step5, s_step6, s_step7, s_slow_chip, s_no_address, s_address_not_taken, s_no_leave,
		s_no_wifi, s_wifi_never, s_alone, s_not_the_phone, s_no_such_step, s_no_file, s_no_storage, s_other_patch, s_dead_chip,
		s_no_loop, s_no_port, s_found_on,
	};
	static const char *const failures[] = { "power", "domain", "clock 6", "clock 1e", "reset", "words", "pad read", "pad 26",
		"pad 39", "pad 38 low", "pad 38 high" };

	plans();
	for (unsigned i = 0; i < sizeof(all) / sizeof(all[0]); i++) {
		scenario(all[i]);
	}
	for (unsigned i = 0; i < sizeof(failures) / sizeof(failures[0]); i++) {
		failing = failures[i];
		scenario(s_failing);
	}
	printf("lga-bt-test: %d checks and scenarios, %d failed\n", checks, failed);
	return failed != 0;
}
