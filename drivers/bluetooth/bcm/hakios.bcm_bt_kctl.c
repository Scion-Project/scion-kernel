#include <kern/clock.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <sys/fcntl.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>
#include <sys/kern_control.h>
#include <sys/kpi_mbuf.h>
#include <sys/proc.h>
#include <sys/sys_domain.h>
#include <sys/systm.h>
#include <sys/ttycom.h>
#include "hakios.bcm_bt_internal.h"
#include "hakios.bt_census.h"
#include "hakios.bt_vsc.h"
#include "hakios.dev_strict.h"

/*
 * com.apple.uart.bluetooth: the UART as iOS's BlueTool (16.5) opens it. BlueTool does not open a /dev node. It makes a
 * PF_SYSTEM stream socket, asks CTLIOCGINFO for the kernel control of that name (default com.apple.uart.bluetooth, or
 * $BT_UART), connects, and reads and sets termios with get/setsockopt at SYSPROTO_CONTROL (TIOCGETA and TIOCSETA).
 * It writes H4 with write() and reads with read() until it has as many bytes as it asked for. A control registered for
 * datagrams refuses its connect (EPROTOTYPE). Without the control, BlueTool commands that need the chip report "Device
 * not open yet", and bluetoothd's boot of the chip through BlueTool fails. bluetoothd's own transport
 * (BT_HCI_TRANSPORT=H4:POSIX:<name>,<rate>) is the same kind of socket, so it opens this control too.
 *
 * While neither the tty nor the console holds the UART, the control passes H4 through: what is sent goes out as it
 * comes, and what the chip sends is queued to the socket as it is read. The rate is the kernel's (raised at bt=7), so a
 * rate set through termios is answered but not followed. One client at a time, the newest: BlueTool keeps its socket
 * open after its scripts, so a new connection (bluetoothd's) takes the UART from it, as does an open of
 * /dev/cu.bluetooth. The client cut off finds its writes failing with ENXIO.
 */
volatile SInt32 bt_kctl_owns;           /* 1 while a client has the UART */
static struct bt_vsc vsc;
static bool vsc_on;
static kern_ctl_ref kctl_ref;
static volatile u_int32_t kctl_unit;
static uint8_t kctl_rx[512];            /* read from the chip, not yet taken by the socket (an event at least) */
static size_t kctl_rx_len;
static uint32_t kctl_bytes_in, kctl_bytes_out;
static uint32_t kctl_full;               /* times the socket had no room (bt_trace) */

/* bt_census=N (hakios.bt_census.h): counts only, said every N s while they move; written by both directions' threads */
static struct bt_census census;
static uint32_t census_s, census_said;
static uint64_t census_at;

static void
census_say(void)
{
	static char line[BT_CENSUS_LINE_MAX];
	static volatile SInt32 saying;

	if (!OSCompareAndSwap(0, 1, &saying)) {
		return;                         /* the other side is saying it */
	}
	census_said = census.changes;
	census_at = mach_absolute_time();
	for (unsigned i = 0; bt_census_line(&census, i, line, sizeof(line)); i++) {
		(void)say("%s\n", line);
	}
	OSCompareAndSwap(1, 0, &saying);
}

static void
census_tick(void)
{
	uint64_t ns;

	if (census_s == 0 || census.changes == census_said) {
		return;
	}
	absolutetime_to_nanoseconds(mach_absolute_time() - census_at, &ns);
	if (ns >= (uint64_t)census_s * NSEC_PER_SEC) {
		census_say();
	}
}

/* bt_vsc= and bt_vsc_ok= (hakios.bt_vsc.h): the filter on the chip's replies to vendor commands, per client */
static void
vsc_init(void)
{
	char arg[128];

	if (bt_layer_on()) {
		return;                         /* bt_vsc=2, or the phone's default: hakios.bcm_bt_host.c */
	}
	if (PE_parse_boot_arg_str("bt_vsc", arg, sizeof(arg)) && strcmp(arg, "0") != 0) {
		vsc.table = strcmp(arg, "log") != 0;
		vsc.log = true;
	}
	if (PE_parse_boot_arg_str("bt_vsc_ok", arg, sizeof(arg))) {
		bt_vsc_parse_ok(&vsc, arg);
		vsc.log = true;
	}
	vsc_on = vsc.log;
	if (vsc_on) {
		say("bt: vendor commands the chip rejects are said; %s%s\n", vsc.table ? "those in hakios.bt_vsc.h's table answered "
		    "as it says" : "none answered by the table", vsc.ok_all || vsc.ok_n ? "; bt_vsc_ok (tests): others answered 00" : "");
	}
}

/* the client's side (kctl_send): a vendor command's first translation */
static void
vsc_xnote(void)
{
	if (vsc.xnote) {
		vsc.xnote = false;
		say("bt: vendor command %#06x: sent as %#06x for this chip: %s\n", bt_vsc_table[vsc.xnote_rule].opcode,
		    bt_vsc_table[vsc.xnote_rule].to, bt_vsc_table[vsc.xnote_rule].what);
	}
}

/* the chip's side (the pump): a vendor command's first rejection */
static void
vsc_note(void)
{
	if (vsc.note) {
		vsc.note = false;
		say("bt: vendor command %#06x: status %02x from the chip%s%s\n", vsc.note_opcode, vsc.note_status, vsc.note_rule >= 0 ?
		    ": answered for iOS: " : vsc.note_rule == -2 ? ": answered 00 for iOS (bt_vsc_ok)" : "", vsc.note_rule >= 0 ?
		    bt_vsc_table[vsc.note_rule].what : "");
	}
}

bool
bt_kctl_tx(const uint8_t *b, size_t n, uint32_t timeout_ms)
{
	if (n == 0) {
		return true;
	}
	if (!bt_write(b, n, timeout_ms)) {
		return false;
	}
	bt_trace_bytes(&bt_trace_out, b, n);
	if (census_s != 0) {
		bt_census_bytes(&census, true, b, n);
	}
	return true;
}

static errno_t
kctl_connect(__unused kern_ctl_ref ref, struct sockaddr_ctl *sac, void **unitinfo)
{
	*unitinfo = NULL;
	if (!bt_resident) {
		return ENXIO;
	}
	if (bt_kctl_owns) {
		/* the newest client has it: BlueTool keeps its socket after its script, and bluetoothd comes next */
		say("bt: com.apple.uart.bluetooth: unit %u gives way to pid %d\n", kctl_unit, proc_pid(current_proc()));
	} else if (!OSCompareAndSwap(0, 1, &bt_busy)) {
		say("bt: com.apple.uart.bluetooth: refused to pid %d: the UART is in use\n", proc_pid(current_proc()));
		return EBUSY;
	}
	kctl_unit = sac->sc_unit;
	kctl_rx_len = 0;
	bt_vsc_reset(&vsc);
	bt_layer_client();
	kctl_bytes_in = kctl_bytes_out = 0;
	bt_trace_restart();
	bt_census_restart(&census);
	bt_fifo_reset();
	OSCompareAndSwap(0, 1, &bt_kctl_owns);
	say("bt: com.apple.uart.bluetooth: connected (unit %u) by pid %d, the chip at %u baud\n", sac->sc_unit,
	    proc_pid(current_proc()), bt_port->link.baud);
	return 0;
}

/* hakios_dev_strict=1: the control too only for root, bluetoothd and BlueTool (as /dev/cu.bluetooth) */
static errno_t
kctl_connect_strict(kern_ctl_ref ref, struct sockaddr_ctl *sac, void **unitinfo)
{
	*unitinfo = NULL;
	if (hakios_dev_open_check("the kernel control com.apple.uart.bluetooth", bt_open_programs) != 0) {
		return EPERM;
	}
	return kctl_connect(ref, sac, unitinfo);
}

static errno_t
kctl_disconnect(__unused kern_ctl_ref ref, u_int32_t unit, __unused void *unitinfo)
{
	if (unit == kctl_unit && OSCompareAndSwap(1, 0, &bt_kctl_owns)) {
		kctl_unit = 0;
		OSCompareAndSwap(1, 0, &bt_busy);
	}
	say("bt: com.apple.uart.bluetooth: unit %u closed (%u bytes to the chip, %u from it)\n", unit, kctl_bytes_out,
	    kctl_bytes_in);
	bt_layer_summary();
	if (census_s != 0) {
		census_say();
	}
	return 0;
}

static errno_t
kctl_send(__unused kern_ctl_ref ref, u_int32_t unit, __unused void *unitinfo, mbuf_t m, __unused int flags)
{
	uint8_t buf[256], out[2 * BT_VSC_OUT_MAX];
	size_t len = mbuf_pkthdr_len(m), off = 0, olen = 0;
	errno_t error = 0;

	if (!bt_kctl_owns || unit != kctl_unit) {
		error = ENXIO;
	}
	while (error == 0 && off < len) {
		size_t n = len - off < sizeof(buf) ? len - off : sizeof(buf);

		if (mbuf_copydata(m, off, n, buf) != 0) {
			error = EINVAL;
			continue;
		}
		/* bt_vsc: a command is held until it is whole, and may go as another (hakios.bt_vsc.h) */
		for (size_t k = 0; vsc_on && k < n && error == 0; k++) {
			olen += bt_vsc_host_byte(&vsc, buf[k], out + olen);
			if (olen > sizeof(out) - BT_VSC_OUT_MAX || k == n - 1) {
				error = bt_kctl_tx(out, olen, 2000) ? 0 : EIO;
				olen = 0;
			}
		}
		if (vsc_on) {
			vsc_xnote();
		} else if (!(bt_layer_on() ? bt_layer_send(buf, n) : bt_kctl_tx(buf, n, 2000))) {
			error = EIO;
		}
		if (error == 0) {
			off += n;
			kctl_bytes_out += (uint32_t)n;
		}
	}
	mbuf_freem(m);
	return error;
}

/* the termios BlueTool reads and sets: 8 bits, RTS/CTS, the kernel's rate */
static void
kctl_termios(struct termios *t)
{
	bzero(t, sizeof(*t));
	t->c_cflag = CS8 | CREAD | CLOCAL | CRTSCTS;
	t->c_ispeed = t->c_ospeed = (speed_t)bt_port->link.baud;
}

static errno_t
kctl_getopt(__unused kern_ctl_ref ref, __unused u_int32_t unit, __unused void *unitinfo, int opt, void *data,
    size_t *len)
{
	if ((u_long)(u_int)opt != (u_long)(u_int)TIOCGETA) {
		return ENOPROTOOPT;
	}
	if (data != NULL) {
		struct termios t;

		if (*len < sizeof(t)) {
			return EINVAL;
		}
		kctl_termios(&t);
		memcpy(data, &t, sizeof(t));
	}
	*len = sizeof(struct termios);
	return 0;
}

static errno_t
kctl_setopt(__unused kern_ctl_ref ref, __unused u_int32_t unit, __unused void *unitinfo, int opt, void *data,
    size_t len)
{
	u_int o = (u_int)opt;

	if (o != (u_int)TIOCSETA && o != (u_int)TIOCSETAW && o != (u_int)TIOCSETAF) {
		return ENOPROTOOPT;
	}
	if (data != NULL && len >= sizeof(struct termios)) {
		const struct termios *t = data;

		if (t->c_ospeed != 0 && t->c_ospeed != (speed_t)bt_port->link.baud) {
			say("bt: com.apple.uart.bluetooth: %lu baud asked; the chip stays at %u\n", (unsigned long)t->c_ospeed,
			    bt_port->link.baud);
		}
	}
	return 0;
}

/* from the pump: what the chip sent, to the socket, while it has room */
void
bt_kctl_pump(int *in)
{
	u_int32_t unit = kctl_unit;
	int c;

	census_tick();
	bt_layer_pump();
	while (bt_kctl_owns && *in < 1024) {
		while (kctl_rx_len + BT_VSC_OUT_MAX <= sizeof(kctl_rx)) {
			c = bt_getc();
			if (c < 0) {
				break;
			}
			if (census_s != 0) {
				bt_census_byte(&census, false, (uint8_t)c);     /* the chip's own bytes, before bt_vsc */
			}
			if (vsc_on) {
				kctl_rx_len += bt_vsc_chip_byte(&vsc, (uint8_t)c, kctl_rx + kctl_rx_len);
				vsc_note();
			} else if (bt_layer_on()) {
				kctl_rx_len += bt_layer_receive(c, kctl_rx + kctl_rx_len);
			} else {
				kctl_rx[kctl_rx_len++] = (uint8_t)c;
			}
		}
		if (bt_layer_on() && kctl_rx_len + BT_LAYER_OUT_MAX <= sizeof(kctl_rx)) {
			kctl_rx_len += bt_layer_receive(-1, kctl_rx + kctl_rx_len);
		}
		if (kctl_rx_len == 0) {
			return;
		}
		if (ctl_enqueuedata(kctl_ref, unit, kctl_rx, kctl_rx_len, 0) != 0) {
			if (bt_trace_on() && kctl_full++ % 1000 == 0) {
				(void)say("bt: com.apple.uart.bluetooth: the reader is behind (%u times): %zu bytes wait\n", kctl_full, kctl_rx_len);
			}
			return;                         /* ENOBUFS: the reader is behind; RTS holds the chip meanwhile */
		}
		bt_trace_bytes(&bt_trace_in, kctl_rx, kctl_rx_len);
		kctl_bytes_in += (uint32_t)kctl_rx_len;
		*in += (int)kctl_rx_len;
		kctl_rx_len = 0;
	}
}

void
bt_kctl_publish(void)
{
	struct kern_ctl_reg reg;
	errno_t e;

	bzero(&reg, sizeof(reg));
	strlcpy(reg.ctl_name, "com.apple.uart.bluetooth", sizeof(reg.ctl_name));
	reg.ctl_flags = CTL_FLAG_REG_SOCK_STREAM;      /* a stream, as BlueTool's socket; not privileged: it runs as mobile */
	reg.ctl_recvsize = 64 * 1024;
	reg.ctl_connect = kctl_connect_strict;
	reg.ctl_disconnect = kctl_disconnect;
	reg.ctl_send = kctl_send;
	reg.ctl_getopt = kctl_getopt;
	reg.ctl_setopt = kctl_setopt;
	bt_trace_start(!bt_port->link.say_no_address);
	if (PE_parse_boot_argn("bt_census", &census_s, sizeof(census_s)) && census_s != 0) {
		say("bt: census every %u s: counts of discovery, connection and pairing on com.apple.uart.bluetooth, no addresses\n",
		    census_s);
	}
	vsc_init();
	e = ctl_register(&reg, &kctl_ref);
	say("bt: com.apple.uart.bluetooth: %s (%d)\n", e == 0 ? "the kernel control for BlueTool" : "not registered", e);
}
