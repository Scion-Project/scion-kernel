/*
 * Broadcom's Bluetooth on a serial port, the half every phone shares (hakios.bcm_bt.h): from a powered controller to one
 * that is patched, at its working rate, with its address, and in the hands of the USB console ("bt", "bt scan") and of iOS.
 * There is no host stack in the kernel. The conversation itself is hakios.bcm_link.h, run on a computer against a simulated
 * controller (tools/bcm-link-test.sh); what iOS opens is hakios.bcm_bt_tty.c and hakios.bcm_bt_kctl.c.
 *
 *   step 5   HCI over H4: HCI_Reset, Read Local Version (Broadcom is manufacturer 0x000F), Read Local Name: the chip's ROM
 *   step 6   ... the patch (the phone's own .hcd, the back end's to find), read through and checked first, then sent;
 *            HCI_Reset, Read Local Version and Name again: the LMP subversion and the name now the patch's
 *   step 7   ... the rate raised; if the chip does not answer at it, it is started and patched again and kept at its first
 *            rate; the phone's own address set; and the chip kept powered: the USB console's "bt" (its state) and "bt scan",
 *            /dev/cu.bluetooth (also uart.bluetooth and tty.bluetooth), the kernel control com.apple.uart.bluetooth and the
 *            "bluetooth" registry entry for iOS's bluetoothd
 *   bt_baud=N   at step 7, the rate (default 4000000)
 *   bt_scan=1   at step 7, one scan as soon as the chip is up, before the console has it
 *   bt_sco=1    at step 7, the sound of calls comes and goes on the serial port (hakios.bcm_sco.h); default 0, as the chip is
 *   bt_tty=0    at step 7, without the ttys, the kernel control and the registry entry
 */
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.input.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <sys/systm.h>
#include "hakios.bcm_bt_internal.h"
#include "hakios.bcm_sco.h"

struct hakios_bcm_bt_port *bt_port;
volatile bool bt_resident;
volatile SInt32 bt_busy;

static struct hci_local_version running;
static uint8_t own_addr[6];

static void
console_scan_thread(__unused void *arg, __unused wait_result_t w)
{
	bt_scan();
	OSCompareAndSwap(1, 0, &bt_busy);
	thread_terminate(current_thread());
}

/* the USB console's "bt" (hakios.dwc3.c): the state, or "bt scan" */
void
hakios_bt_console(const char *arg)
{
	char a[BCM_LINK_ADDR_TEXT];
	thread_t thread;

	if (!bt_resident) {
		say("usb: bt: the chip is not up (bt=7 brings it up and keeps it; the log says how far it got)\n");
		return;
	}
	if (arg == NULL || arg[0] == 0) {
		say("usb: bt: up, patched, %u baud with RTS/CTS; LMP subversion %04x HCI revision %04x manufacturer %04x; "
		    "address %s; %u receive errors\n", bt_port->link.baud, running.lmp_subver, running.hci_rev, running.manufacturer,
		    bcm_link_addr_text(&bt_port->link, own_addr, a), bt_errors());
		return;
	}
	if (strcmp(arg, "scan") != 0) {
		say("usb: bt %s: bt, or bt scan\n", arg);
		return;
	}
	if (!OSCompareAndSwap(0, 1, &bt_busy)) {
		say("usb: bt scan: one is under way\n");
		return;
	}
	if (kernel_thread_start(console_scan_thread, NULL, &thread) != KERN_SUCCESS) {
		OSCompareAndSwap(1, 0, &bt_busy);
		say("usb: bt scan: no thread for it\n");
		return;
	}
	thread_deallocate(thread);
}

/* step 6: the back end's file, sent */
static bool
patch(void)
{
	char name[128] = "";
	uint64_t size = 0;
	const uint8_t *data = bt_port->patch(name, sizeof(name), &size);

	return data != NULL && bcm_link_patch(&bt_port->link, name, data, size);
}

/* step 7, after the patch: the rate raised, the address set and read, the chip kept for the console */
static bool
keep(void)
{
	struct bcm_link *l = &bt_port->link;
	const uint32_t first = l->baud;
	uint32_t baud = 4000000;
	uint8_t want[6];
	const char *from = NULL;
	char a[BCM_LINK_ADDR_TEXT];
	bool own;

	PE_parse_boot_argn("bt_baud", &baud, sizeof(baud));
	if (baud != first && !bcm_link_rate(l, baud)) {
		struct hci_local_version v;

		/* the chip may be at the new rate while the UART is not: restart and patch the chip, and stay at the first rate */
		say("bt: 7: %u baud did not work: the chip off and on again, patched again, kept at %u\n", baud, first);
		bt_port->power_off("the rate did not take");
		bt_sleep_ms(200);
		(void)l->ops->set_baud(first);
		l->baud = first;
		bt_fifo_reset();
		if (!bt_port->power_on() || !bcm_link_identify(l, "7", &v) || !patch() || !bcm_link_identify(l, "7", &running)) {
			return false;
		}
	}
	if (!bt_layer_ask()) {
		return false;
	}
	own = bt_port->address(want, &from);
	if (!bcm_link_address(l, own ? want : NULL, from, own_addr)) {
		return false;
	}
	if (PE_parse_boot_argn("bt_sco", &baud, sizeof(baud)) && baud != 0) {
		(void)bcm_sco_to_host(l);       /* without it calls have no sound; all else works */
	}
	bt_layer_start(own_addr);
	say("bt: 7: the chip's address %s; kept powered for the USB console (\"bt\", \"bt scan\")\n",
	    bcm_link_addr_text(l, own_addr, a));
	if (PE_parse_boot_argn("bt_scan", &baud, sizeof(baud)) && baud != 0 && OSCompareAndSwap(0, 1, &bt_busy)) {
		bt_scan();
		OSCompareAndSwap(1, 0, &bt_busy);
	}
	bt_resident = true;
	if (!PE_parse_boot_argn("bt_tty", &baud, sizeof(baud)) || baud != 0) {
		bt_tty_publish();
		HakiosBTNodeStart(own_addr, l->baud, !l->say_no_address);
	}
	return true;
}

bool
hakios_bcm_bt_run(struct hakios_bcm_bt_port *port, uint32_t step)
{
	struct hci_local_version rom, patched;

	bt_port = port;
	if (!bcm_link_identify(&port->link, "5", &rom) || step < HAKIOS_BCM_BT_PATCH) {
		return false;
	}
	if (!patch() || !bcm_link_identify(&port->link, "6", &patched)) {
		return false;
	}
	say("bt: 6: before the patch %u.%u.%u build %u, after it %u.%u.%u build %u (as btbcm.c:497-499 prints them: the LMP "
	    "subversion's three fields and the HCI revision's low 12 bits)%s\n", rom.lmp_subver >> 13, (rom.lmp_subver >> 8) & 0x1f,
	    rom.lmp_subver & 0xff, rom.hci_rev & 0xfff, patched.lmp_subver >> 13, (patched.lmp_subver >> 8) & 0x1f,
	    patched.lmp_subver & 0xff, patched.hci_rev & 0xfff, rom.hci_rev == patched.hci_rev && rom.lmp_subver ==
	    patched.lmp_subver ? ": nothing changed, so the patch may not have taken" : "");
	running = patched;
	return step >= HAKIOS_BCM_BT_KEEP && keep();
}
