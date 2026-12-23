/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.bt_host.h on the kernel control com.apple.uart.bluetooth (hakios.bcm_bt_kctl.c): what stands between iOS's bluetoothd
 * and the controller, with its locks and its lines in the log.
 *
 *   bt_vsc=2        all of it (the Pixel 10 has it without asking)
 *   bt_vsc=1, log   only the older table of the Galaxy S9, hakios.bt_vsc.h (hakios.bcm_bt_kctl.c)
 *   bt_vsc=0        nothing between them
 *
 * Two locks. `state` is held for the layer's own work, never while anything is sent or given to the socket. `sending` belongs to
 * whoever writes to the UART, for as long as a client's write takes; the pump only tries it, and comes back a millisecond later,
 * so it goes on reading while a client's write waits for the controller. A layer's own command goes out from either side,
 * whichever has `sending` first, and never in the middle of a client's packet.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <sys/systm.h>
#include "hakios.bcm_bt_internal.h"
#include "hakios.bt_host.h"

#define CLIENT_WRITE_MS 2000            /* as the control's writes without the layer */
#define PUMP_WRITE_MS   200             /* one short command; the pump has the controller to read meanwhile */

_Static_assert(BT_LAYER_OUT_MAX == BT_HOST_OUT_MAX, "the size the control leaves room for");

static LCK_GRP_DECLARE(layer_group, "hakios.bt_host");
static LCK_MTX_DECLARE(state, &layer_group);
static LCK_MTX_DECLARE(sending, &layer_group);
static struct bt_host host;
static bool on;

bool
bt_layer_on(void)
{
	return on;
}

/*
 * Before bluetoothd comes (step 7): is the layer wanted, and if so what the controller can do and the values bluetoothd will be
 * given from here. HCI_Reset after each: these reads belong to the legacy or to the extended family of LE commands, and the
 * controller would refuse one after the other, and bluetoothd's own later. False: it did not come back from one.
 */
bool
bt_layer_ask(void)
{
	uint8_t ret[255], n = 0;
	char arg[16];

	on = PE_parse_boot_arg_str("bt_vsc", arg, sizeof(arg)) ? strcmp(arg, "2") == 0 : bt_port->whole_layer;
	if (!on) {
		return true;
	}
	bt_host_init(&host);
	if (bt_command(BT_HCI_READ_COMMANDS, NULL, 0, ret, &n, 500, true)) {
		bt_host_learn(&host, BT_HCI_READ_COMMANDS, ret, n);
	}
	for (size_t i = 0; i < BT_HOST_KNOWN; i++) {
		n = 0;
		if (bt_command(bt_host_known_ops[i], NULL, 0, ret, &n, 500, true)) {
			bt_host_learn(&host, bt_host_known_ops[i], ret, n);
		}
		if (!bt_command(BT_HCI_RESET, NULL, 0, NULL, NULL, 1000, false)) {
			return false;
		}
	}
	return true;
}

void
bt_layer_start(const uint8_t addr[6])
{
	if (on) {
		host.setup.baud = bt_port->link.baud;
		memcpy(host.setup.addr, addr, sizeof(host.setup.addr));
		say("bt: bluetoothd's commands go through the layer for chips that are not Apple's (bt_vsc=2)\n");
	}
}

void
bt_layer_client(void)
{
	if (on) {
		lck_mtx_lock(&state);
		bt_host_client(&host);
		lck_mtx_unlock(&state);
	}
}

/* what was done, once each; nothing of a command's parameters but a sub-command */
static void
say_notes(void)
{
	static const char *const did[] = {
		[BT_DID_REFUSED] = "refused by the chip, and bluetoothd told so",
		[BT_DID_REPAIRED] = "not known to the chip, answered here",
		[BT_DID_TRANSLATED] = "sent as another",
		[BT_DID_GUARDED] = "not sent",
		[BT_DID_KNOWN] = "answered here",
		[BT_DID_RESCANNED] = "refused while scanning, done in three steps",
		[BT_DID_KEPT_ADDR] = "refused, done later",
		[BT_DID_GAVE_UP] = "given up",
	};

	for (;;) {
		const struct bt_host_note *next;
		struct bt_host_note o;

		lck_mtx_lock(&state);
		next = bt_host_say(&host);
		o = next != NULL ? *next : (struct bt_host_note){ 0 };
		lck_mtx_unlock(&state);
		if (next == NULL) {
			return;
		}
		say("bt: command %04x sub %d status %02x: %s%s%s (sent %04x)\n", o.op, o.sub, o.status, did[o.did],
		    o.what != NULL ? ": " : "", o.what != NULL ? o.what : "", o.sent);
	}
}

/* what the layer has to send, by whoever holds `sending` */
static bool
send_own(uint32_t timeout_ms)
{
	uint8_t out[BT_HOST_OUT_MAX];
	size_t n;

	do {
		lck_mtx_lock(&state);
		n = bt_host_next_command(&host, out);
		lck_mtx_unlock(&state);
		if (!bt_kctl_tx(out, n, timeout_ms)) {
			return false;
		}
	} while (n != 0);
	return true;
}

/* from the client's write */
bool
bt_layer_send(const uint8_t *b, size_t n)
{
	uint8_t out[2 * BT_HOST_OUT_MAX];
	bool ok = true;

	lck_mtx_lock(&sending);
	for (size_t at = 0; at < n && ok;) {
		size_t len = 0;

		lck_mtx_lock(&state);
		while (at < n && len <= sizeof(out) - BT_HOST_OUT_MAX) {
			len += bt_host_from_client(&host, b[at++], out + len);
		}
		lck_mtx_unlock(&state);
		ok = bt_kctl_tx(out, len, CLIENT_WRITE_MS);
	}
	ok = ok && send_own(CLIENT_WRITE_MS);
	lck_mtx_unlock(&sending);
	say_notes();
	return ok;
}

/* from the pump: a byte from the controller, or -1 for an event made here; what goes to the client */
size_t
bt_layer_receive(int c, uint8_t *out)
{
	size_t n;

	lck_mtx_lock(&state);
	n = c >= 0 ? bt_host_from_controller(&host, (uint8_t)c, out) : bt_host_next_event(&host, out);
	lck_mtx_unlock(&state);
	return n;
}

void
bt_layer_pump(void)
{
	uint64_t ns;

	if (!on) {
		return;
	}
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	lck_mtx_lock(&state);
	bt_host_tick(&host, (uint32_t)(ns / NSEC_PER_MSEC));
	lck_mtx_unlock(&state);
	if (lck_mtx_try_lock(&sending)) {
		if (!send_own(PUMP_WRITE_MS)) {
			say("bt: a command of the kernel's own did not go out: the chip holds the line\n");
		}
		lck_mtx_unlock(&sending);
	}
	say_notes();
}

/* a client has gone: how far it came */
void
bt_layer_summary(void)
{
	uint32_t sent, refused, changed, strays, lost;
	uint16_t last, waiting;

	if (!on) {
		return;
	}
	lck_mtx_lock(&state);
	sent = host.sent;
	refused = host.refused;
	changed = host.changed;
	strays = host.strays;
	lost = host.lost;
	last = host.last;
	waiting = bt_host_waiting(&host);
	lck_mtx_unlock(&state);
	say("bt: %u commands to the chip, %u refused, %u answered or changed here; the last %04x, without a reply %04x; %u stray bytes, "
	    "%u events lost\n", sent, refused, changed, last, waiting, strays, lost);
}
