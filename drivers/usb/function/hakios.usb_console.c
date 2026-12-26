/* SPDX-License-Identifier: MIT-0 */
/*
 * The line console (usb_gadget=5, lga_usb=5). Lines typed on the host, ended by Enter; the device echoes the line
 * ("usb> ...") and answers. The answers and the echo go into the kernel's log (and so to the host), not to the screen.
 *   help              these
 *   stat              the link's counters
 *   uptime            seconds since boot
 *   sysctl NAME       a sysctl's value (an integer or a string)
 *   sysctl NAME=N     an integer sysctl set to N, then read back. From here only a sysctl marked CTLFLAG_KERN can be
 *                     read or set: XNU's sysctl_root() refuses the others to the kernel with EPERM (whatever user
 *                     space may do), and the answer says so, with the error, instead of "no such name"
 *   bl                the panel's brightness: kern.hakios.brightness (0-255; -1 never set)
 *   bl N              the panel's brightness set to N (0-255) through hakios_panel_brightness(), as iOS's sets reach
 *                     it, and what came back: sent, the DSIM refused it (EIO), or no panel driver (ENODEV). The
 *                     Galaxy S9's driver also logs each set it sent ("s6e3ha8: brightness N sent ...", once a second)
 *   log               the kernel's log again from its start (what the kernel keeps of it: the first 256 KB)
 *   shot [N]          the panel's picture as it is now (what the display controller scans out: the boot framebuffer,
 *                     or with fb_dpp=1 / fb_flip=1 the presenter's buffer shown now, hakios_fb_scanned()), every
 *                     Nth pixel of every Nth row (1-16; 4 when not given), as binary on bulk IN, framed:
 *                       "SHOT w h stride rgb888 bytes\n", then the bytes (rows top to bottom, R G B), then "END\n"
 *                     The log is held back meanwhile (what came before the command is sent first, what comes during
 *                     it after END), so the picture is never mixed with it. tools/usb-shot.py asks for one and writes
 *                     a PNG. The panel is read while the display may be drawing it: a shot can catch half a frame
 *   camshot [N] [tp]  a picture from the Galaxy S9's front camera (hakios.exynos_camera.c, boot-arg cam_s9=6 or 7):
 *                     the camera's thread powers it up, meters and exposes, takes one RAW10 frame through CSIS1's WDMA,
 *                     powers it down (cam_s9=7: the newest frame of the stream, nothing powered up or down), demosaics
 *                     it (the whole 1632 x 1224 at N = 1, every Nth pixel for N of 2-16; 1 when not given) and
 *                     hands it here; it goes out framed as a shot's does, after the camera's log lines. "tp": CSIS1's
 *                     test pattern instead of the sensor. A capture that fails says "usb: camshot failed: ..." with
 *                     the link's and the WDMA's status registers instead. tools/usb-shot.py --cam
 *   irshot [N]        a picture from the Galaxy S9's iris camera (hakios.exynos_iris.c, boot-arg iris_s9=5): its
 *                     thread powers the S5K5F1 up, streams it (its IR LED pulsing with each frame) for one frame at the
 *                     most iris_s9_ms long, powers it down, and hands every Nth pixel (N of 2-8, 2 when not given:
 *                     1200 x 1200) here as grey RGB; it goes out as a camshot's does. tools/usb-shot.py --iris
 *   ufs               what the storage's ufs=3 did (hakios_ufs_summary in hakios.ufs.c): the step reached, the
 *                     self-test's and the fence test's results, the mode (native, or fallen back to ufs=2 and why),
 *                     reads, writes and refusals with the first three refusals' reasons. Said by itself too when
 *                     the host configures the link (ufs=3 only)
 *   wifi ...          the radio and en0: wifi, wifi scan, wifi ip, wifi ping [A.B.C.D] [SIZE], wifi dns NAME [A.B.C.D],
 *                     wifi tcp HOST [PORT [PATH]], wifi stat, wifi names [off] (drivers/wifi/hakios.wifi.c, hakios.sta.c,
 *                     drivers/net/hakios.net.c: what each does is said there)
 *   touch X Y [X2 Y2 [MS]]  a tap, or a swipe over MS milliseconds, given to iOS as the panel's are (X and Y in
 *                     thousandths of the screen's width and height): "shot" shows the result
 *   button NAME       a press of lock, home, up or down, as its driver would give it
 *   usb               the link as it stands: the controller's registers, endpoint 0's state, the restarts, VBUS, the
 *                     USB-C switch (hakios.max77705.c). usb restart: the link restarted, as after a replug. usb drop MS:
 *                     the pull-up off for MS ms and on again, nothing else (the host sees an unplug). usb unplug MS: the
 *                     switch open and VBUS taken as gone for MS ms (an unplug from this side, the port's). usb muic MS:
 *                     the switch open for MS ms and nothing told to the link. usb vbus MS: VBUS taken as gone for MS ms,
 *                     the switch left alone. usb watch off/on: the check for a link
 *                     that gets bus resets and no SETUP (hakios.dwc3_link.c)
 *   return            end the run: the data volume saved, the drivers given back, the loader restarts the phone (into
 *                     TWRP on the S9). Done on a thread call of its own; should that not have ended the run after
 *                     RETURN_FORCE_SECONDS (the save or a driver's stop waiting on something under load), the poll goes
 *                     back to the loader without them, as a panic does
 * Not a shell: user space is not reached from here.
 */
#include <stdarg.h>
#include <mach/mach_time.h>
#include <kern/clock.h>
#include <kern/thread_call.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/hakios.input.h>
#include <sys/hakios.log.h>
#include <sys/hakios.xnu.h>

#include "hakios.dwc3.h"
#include "hakios.usb_function.h"
#include "hakios.usb_peers.h"

static bool want_return;                /* the console asked to end the run */
void hakios_shannon_console(const char *arg);  /* hakios.shannon_fmt.c: the console's "cp" */
extern volatile uint64_t loader_return_boot_pmu;        /* osfmk/arm64/loader_return.c: "reboot" (into BOOT, not recovery) */
extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
#define S9_PMU_PA       0x14060000u     /* the Exynos 9810's PMU (socs/exynos9810, EXYNOS_PMU_PA) */
static bool wifi_report_said, want_wifi_report;           /* the console is up: the radio's log said again, once (hakios.lx.c) */
static thread_call_t return_call;       /* what end_the_run() does, on a thread of its own */
static uint64_t return_asked_at;        /* when it was started (mach_absolute_time), 0: not yet */
#define RETURN_FORCE_SECONDS    15      /* then the poll returns to the loader itself, without the save and the stops */

void
usb_con(const char *format, ...)
{
	char line[300];
	va_list list;

	va_start(list, format);
	vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	loader_log_line(line);
}

/* A printf-style logger that returns int, for dwc3_link_say(). */
int
usb_con_say(const char *format, ...)
{
	char line[600];
	va_list list;

	va_start(list, format);
	vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	loader_log_line(line);
	return 0;
}

uint32_t
usb_console_number(const char **arg, uint32_t otherwise, uint32_t least, uint32_t most)
{
	uint32_t n = 0;
	bool any = false;

	while (**arg == ' ') {
		(*arg)++;
	}
	for (; **arg >= '0' && **arg <= '9' && n < 100000; (*arg)++) {
		n = n * 10 + (uint32_t)(**arg - '0');
		any = true;
	}
	return !any ? otherwise : n < least ? least : n > most ? most : n;
}

static const char *
errno_name(int error)
{
	switch (error) {
	case ENOENT: return "ENOENT: no such name";
	case EPERM: return "EPERM: not marked CTLFLAG_KERN, so the kernel may not reach it (user space may)";
	case EISDIR: return "EISDIR: a node, not a value";
	case EINVAL: return "EINVAL: the value was refused";
	case EIO: return "EIO: the hardware did not take it";
	case ENODEV: return "ENODEV: no driver behind it";
	case ENOMEM: return "ENOMEM: longer than 256 bytes";
	default: return "error";
	}
}

/* sysctl NAME: read; sysctl NAME=N: an integer set, then read back */
static void
console_sysctl(char *arg)
{
	union { char s[256]; int32_t i; int64_t q; } v;
	size_t len = sizeof(v.s);
	bool text = true;
	char *equals = strchr(arg, '=');
	int error;

	if (equals != NULL) {
		const char *p = equals + 1;
		bool negative = *p == '-';
		int32_t value = 0;

		*equals = 0;
		p += negative ? 1 : 0;
		if (*p < '0' || *p > '9') {
			usb_con("usb: sysctl %s=%s: an integer is wanted\n", arg, equals + 1);
			return;
		}
		while (*p >= '0' && *p <= '9' && value < 100000000) {
			value = value * 10 + (*p++ - '0');
		}
		value = negative ? -value : value;
		error = kernel_sysctlbyname(arg, NULL, NULL, &value, sizeof(value));
		usb_con("usb: sysctl %s=%d: %s (%d)\n", arg, value, error == 0 ? "set" : errno_name(error), error);
		if (error != 0) {
			return;
		}
	}
	memset(&v, 0, sizeof(v));
	if ((error = kernel_sysctlbyname(arg, &v, &len, NULL, 0)) != 0) {
		usb_con("usb: sysctl %s: %s (%d)\n", arg, errno_name(error), error);
		return;
	}
	for (size_t i = 0; i < len; i++) {
		if (v.s[i] == 0 && i + 1 == len) {
			break;
		}
		if (v.s[i] < 32 || v.s[i] > 126) {
			text = false;
		}
	}
	if (text && len > 0) {
		v.s[MIN(len, sizeof(v.s) - 1)] = 0;
		usb_con("usb: %s = %s\n", arg, v.s);
	} else if (len == 4) {
		usb_con("usb: %s = %d\n", arg, v.i);
	} else if (len == 8) {
		usb_con("usb: %s = %lld\n", arg, v.q);
	} else {
		usb_con("usb: %s: %zu bytes, not shown\n", arg, len);
	}
}

/* bl: the panel's brightness; bl N: set, straight to the panel driver (not through sysctl), and the answer */
static void
console_bl(const char *arg)
{
	int level = 0, error;
	uint64_t t0, t1;

	if (*arg == 0) {
		console_sysctl((char *)(uintptr_t)"kern.hakios.brightness");
		return;
	}
	if (*arg < '0' || *arg > '9') {
		usb_con("usb: bl %s: a level 0-255 is wanted\n", arg);
		return;
	}
	while (*arg >= '0' && *arg <= '9' && level < 1000) {
		level = level * 10 + (*arg++ - '0');
	}
	if (level > 255) {
		usb_con("usb: bl %d: 0-255\n", level);
		return;
	}
	t0 = mach_absolute_time();
	error = hakios_panel_brightness(level);
	t1 = mach_absolute_time();
	absolutetime_to_nanoseconds(t1 - t0, &t1);
	usb_con("usb: bl %d: %s (%d) in %llu us%s\n", level, error == 0 ? "sent: the panel driver took it and the DSIM took "
	    "every packet" : errno_name(error), error, t1 / NSEC_PER_USEC, error == ENODEV ? " (panel=1 not given?)" : "");
}

/* usb, usb restart, usb drop MS, usb unplug MS, usb muic MS, usb watch on|off */
static void
console_usb(const char *arg)
{
	if (*arg == 0) {
		dwc3_link_say(usb_con_say, "now");
		if (dwc3.glue->cable_console != NULL) {
			dwc3.glue->cable_console("");
		}
	} else if (strcmp(arg, "restart") == 0) {
		dwc3_link_ask_restart();
	} else if (strncmp(arg, "drop ", 5) == 0) {
		const char *p = arg + 5;

		dwc3_link_ask_drop(usb_console_number(&p, 3000, 1, 60000));
	} else if (strcmp(arg, "watch off") == 0 || strcmp(arg, "watch on") == 0) {
		bool on = arg[7] == 'n';

		dwc3_link_check(on);
		usb_con("usb: the check for resets with no SETUP: %s\n", on ? "on" : "off");
	} else if (strncmp(arg, "unplug ", 7) == 0 || strncmp(arg, "muic ", 5) == 0 || strncmp(arg, "vbus ", 5) == 0) {
		if (dwc3.glue->cable_console != NULL) {
			dwc3.glue->cable_console(arg);
		} else {
			usb_con("usb: this kernel drives no USB-C switch on this phone\n");
		}
	} else {
		usb_con("usb: usb [restart | drop MS | unplug MS | muic MS | vbus MS | watch on|off]\n");
	}
}

/* ---- hakios (#11): the KDP debugger session, started from this console --------------------------------
 * 'kdp' hands the ACM link to the kernel debugger (osfmk/kdp): hakios.usb_acm.c then carries the debugger's
 * raw SKDP bytes instead of console lines, and kdp_call() runs the session on a thread of its own while the
 * rest of the machine waits. 'kdpoff' asks a session to leave. The failsafes live in kdp_udp.c (240 s with
 * no client at all, 120 s of silence inside a session), so a bridge that never sees a client again cannot
 * hold the machine here. Note: while a session owns the link, the host's bytes go to the debugger's RX ring,
 * so 'kdpoff' only lands in the window after the client is gone but before the daemon tore down; for a
 * wedged session the watchdogs (and a reboot) are the failsafe. Deliberately not in help: the verb list and
 * the boot log stay exactly as in #10. */
extern volatile int hakios_kdp_mode;         /* hakios.usb_acm.c: 1 = the link belongs to KDP */
extern void hakios_kdp_rx_reset(void);       /* hakios.usb_acm.c: empty the debugger's RX ring */
extern volatile int hakios_kdp_leave_flag;   /* osfmk/kdp/kdp_udp.c: raised to end a session */
extern void kdp_call(void);                  /* osfmk/kdp/kdp_machdep.c: the session itself */

static volatile bool kdp_daemon_running;     /* one session at a time (console lines are serialized) */

static void
kdp_daemon(__unused void *parameter, __unused wait_result_t result)
{
	kdp_call();                      /* connects, serves, and returns when the session ends */
	hakios_kdp_mode = 0;             /* the link is the console's again before anything is said */
	hakios_kdp_rx_reset();           /* and its ring is emptied for whoever comes next */
	kdp_daemon_running = false;
	usb_con("usb: kdp: session over; the console is back on this port\n");
	thread_terminate(current_thread());
}

static void
kdp_console_begin(void)
{
	thread_t thread;

	if (kdp_daemon_running) {
		usb_con("usb: kdp: a session is already running\n");
		return;
	}
	kdp_daemon_running = true;
	hakios_kdp_leave_flag = 0;       /* a stale flag from an earlier session: not this one's */
	/* said BEFORE the mode goes on: from then tap() drops the log, and nothing here would be seen */
	usb_con("usb: kdp: arming the debugger link (SKDP on this port; idle timeout 240 s, session silence 120 s)\n");
	hakios_kdp_mode = 1;
	if (kernel_thread_start(kdp_daemon, NULL, &thread) != KERN_SUCCESS) {
		hakios_kdp_mode = 0;
		kdp_daemon_running = false;
		usb_con("usb: kdp: no thread for the session\n");
		return;
	}
	thread_deallocate(thread);        /* the daemon has its own stack; this reference is spent (hakios.sound.c's way) */
}

static void
kdp_console_stop(void)
{
	if (!kdp_daemon_running) {
		usb_con("usb: kdp: no session running\n");
		return;
	}
	hakios_kdp_leave_flag = 1;       /* consumed at the debugger's next check (kdp_udp.c, E5d) */
	usb_con("usb: kdp: leaving asked; the session ends at its next packet or watchdog\n");
}

/* the verbs that reach the Galaxy S9's own drivers: not to be run on another SoC's registers */
static bool
s9_verb(const char *verb)
{
	static const char *const verbs[] = { "camshot", "irshot", "abox", "codec", "sensors", "bt", "warm", "reboot", "cp" };

	for (unsigned i = 0; i < sizeof(verbs) / sizeof(verbs[0]); i++) {
		if (strcmp(verb, verbs[i]) == 0) {
			return true;
		}
	}
	return false;
}

void
usb_console_line(char *line)
{
	char *arg = line;

	while (*arg != 0 && *arg != ' ') {
		arg++;
	}
	if (*arg == ' ') {
		*arg++ = 0;
		while (*arg == ' ') {
			arg++;
		}
	}
	usb_con("usb> %s%s%s\n", line, *arg ? " " : "", arg);
	if (!dwc3.glue->s9_console && s9_verb(line)) {
		usb_con("usb: %s: the Galaxy S9's only\n", line);
	} else if (strcmp(line, "help") == 0) {
		usb_con("usb: help, stat, uptime, sysctl NAME, sysctl NAME=N, bl (the panel's brightness), bl N (set it, 0-255), "
		    "log (the kernel's log again from its start), shot [N] (the panel's picture, binary: tools/usb-shot.py), "
		    "camshot [N] [tp] (the S9's front camera, cam_s9=6: tools/usb-shot.py --cam), "
		    "irshot [N] (the S9's iris camera, iris_s9=5: tools/usb-shot.py --iris), "
		    "ufs (the storage's ufs=3 summary), "
		    "abox [tone [S] | rec [S] | r BLOCK OFF [N] | w BLOCK OFF VALUE | set NAME VALUE] (the S9's speaker path, abox=N; "
		    "rec: S seconds of the codec's microphone, sent as a camshot's bytes), "
		    "codec [power | r REG [N] | w REG VALUE] (the S9's audio codec, cs47l93=N), "
		    "swipe [l|r|u|d|lr|ud] [N] [MS] [GAP] (a finger drawn across the screen N times, MS each, GAP apart; default "
		    "lr 6 250 1000), "
		    "sensors [on N | off N | fake X Y Z S | pins | retry ...] (the S9's sensor hub and its sensors' last samples, shub=N), "
		    "wifi (the radio's log kept, and its driver's state now), wifi scan (a scan of every channel by the station, and "
		    "the access points heard), bt (the S9's Bluetooth at bt=7: its state), bt scan (an inquiry and an LE scan: the devices "
		    "heard), wifi ip (en0's address and gateway), wifi ping [A.B.C.D] [SIZE] (four echo requests; the "
		    "gateway by default, 64 bytes), wifi dns NAME [A.B.C.D] (a DNS question; DHCP's server by default), wifi tcp HOST "
		    "[PORT [PATH]] (a TCP connection and an HTTP GET, the bytes back), wifi stat (en0's frames by size and kind, IP, UDP "
		    "and TCP counts), wifi names [off] (DNS questions and answers, TCP connections, as they come), touch X Y "
		    "[X2 Y2 [MS]] (a tap or a swipe, in thousandths of the screen), button lock|home|up|down (a press), usb [restart | "
		    "drop MS | unplug MS | muic MS | vbus MS | watch on|off] (the link and the cable), sh LINE (devsh=1: a line for the test "
		    "root's helper; a trailing backslash continues it), warm [dry | recovery | line L | ARGS] (restart without a reset, "
		    "sweetwarm=), return (end the run), reboot (the S9: end the run as return does, then straight into BOOT, "
		    "not recovery)\n");
	} else if (strcmp(line, "stat") == 0) {
		usb_con("usb: %s, %s speed, %llu resets, %llu requests (%llu stalled), %llu bytes sent, %llu received, %u lost, %llu events, "
		    "%llu shots, %llu restarts\n", dwc3.state, dwc3.high_speed ? "high" : "full", dwc3.n_resets, dwc3.n_setups, dwc3.n_stalls, usb_fn.n_in, usb_fn.n_out,
		    usb_fn.ring_dropped, dwc3.n_events, usb_shot_count(), dwc3.n_restarts);
	} else if (strcmp(line, "usb") == 0) {
		console_usb(arg);
	} else if (strcmp(line, "uptime") == 0) {
		uint64_t ns;

		absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
		usb_con("usb: up %llu.%03llu s\n", ns / NSEC_PER_SEC, (ns / NSEC_PER_MSEC) % 1000);
	} else if (strcmp(line, "sysctl") == 0 && *arg != 0) {
		console_sysctl(arg);
	} else if (strcmp(line, "bl") == 0) {
		console_bl(arg);
	} else if (strcmp(line, "swipe") == 0) {
		usb_swipe_begin(arg);
	} else if (strcmp(line, "wifi") == 0 && strcmp(arg, "scan") == 0) {
		hakios_sta_console_scan();
	} else if (strcmp(line, "wifi") == 0 && strcmp(arg, "ip") == 0) {
		hakios_net_console_ip();
	} else if (strcmp(line, "wifi") == 0 && strncmp(arg, "ping", 4) == 0 && (arg[4] == 0 || arg[4] == ' ')) {
		const char *to = arg + 4;

		while (*to == ' ') {
			to++;
		}
		hakios_net_console_ping(to);
	} else if (strcmp(line, "wifi") == 0 && strncmp(arg, "dns", 3) == 0 && (arg[3] == 0 || arg[3] == ' ')) {
		hakios_net_console_dns(arg + 3 + (arg[3] == ' '));
	} else if (strcmp(line, "wifi") == 0 && strncmp(arg, "tcp", 3) == 0 && (arg[3] == 0 || arg[3] == ' ')) {
		hakios_net_console_tcp(arg + 3 + (arg[3] == ' '));
	} else if (strcmp(line, "wifi") == 0 && strcmp(arg, "stat") == 0) {
		hakios_net_console_stat();
	} else if (strcmp(line, "wifi") == 0 && strncmp(arg, "names", 5) == 0 && (arg[5] == 0 || arg[5] == ' ')) {
		hakios_net_console_names(arg + 5 + (arg[5] == ' '));
	} else if (strcmp(line, "wifi") == 0) {
		hakios_wifi_report(false);
	} else if (strcmp(line, "touch") == 0) {
		hakios_input_console_touch(arg);
	} else if (strcmp(line, "button") == 0) {
		hakios_input_console_button(arg);
	} else if (strcmp(line, "log") == 0) {
		usb_con("usb: the kernel's log from its start:\n");
		usb_acm_log_from_start();
		usb_con("usb: (end of what the kernel keeps; the rest was sent as it came)\n");
	} else if (strcmp(line, "shot") == 0) {
		usb_shot_begin(arg);
	} else if (strcmp(line, "camshot") == 0) {
		usb_camshot_begin(arg);
	} else if (strcmp(line, "irshot") == 0) {
		usb_irshot_begin(arg);
	} else if (strcmp(line, "abox") == 0) {
		hakios_abox_console(arg);
	} else if (strcmp(line, "codec") == 0) {
		hakios_cs47l93_console(arg);
	} else if (strcmp(line, "sensors") == 0) {
		hakios_ssp_console(arg);
	} else if (strcmp(line, "bt") == 0) {
		hakios_bt_console(arg);
	} else if (strcmp(line, "ufs") == 0) {
		hakios_ufs_summary("asked on the USB console", 1);
	} else if (strcmp(line, "sh") == 0) {
		usb_devsh_line(arg);
	} else if (strcmp(line, "put") == 0) {
		usb_devsh_put(arg);             /* a file for the devsh helper: "put N", then N raw bytes */
	} else if (strcmp(line, "cp") == 0) {
		hakios_shannon_console(arg);   /* the modem's control messages: calls, voice domain (hakios.shannon_fmt.c) */
	} else if (strcmp(line, "warm") == 0) {
		hakios_warm_console(arg);       /* a restart without a reset (sweetwarm=); "warm dry" only checks */
	} else if (strcmp(line, "kdp") == 0) {
		kdp_console_begin();            /* hand this link to the kernel debugger (#11) */
	} else if (strcmp(line, "kdpoff") == 0) {
		kdp_console_stop();
	} else if (strcmp(line, "reboot") == 0) {
		vm_offset_t pmu = ml_io_map(S9_PMU_PA, 0x1000);

		if (pmu == 0) {
			usb_con("usb: reboot: the PMU cannot be mapped: not done (return ends the run into recovery)\n");
		} else {
			loader_return_boot_pmu = pmu;
			usb_con("usb: ending the run, then the PMU's software reset with INFORM2/3 cleared: S-Boot starts BOOT\n");
			want_return = true;
		}
	} else if (strcmp(line, "return") == 0) {
		usb_con("usb: ending the run: the loader will restart the phone\n");
		want_return = true;     /* done by tick() once this event is handled and the controller let go */
	} else {
		usb_con("usb: %s: not a command (help)\n", line);
	}
}

/*
 * The console's "return": what loader_return_timer() does before it returns, then the return. Not on the poll's thread:
 * the save can wait for the storage, and the poll is what moves the log meanwhile.
 */
static void
end_the_run(__unused thread_call_param_t p0, __unused thread_call_param_t p1)
{
	hakios_var_save_on_return();
	hakios_adreno_stop();
	hakios_wifi_stop();
	hakios_adsp_stop();
	loader_return();
}

/* from the poll, once the console has asked: start the end of the run, or force it when it has not come */
static void
return_check(void)
{
	uint64_t now = mach_absolute_time(), ns;

	if (return_asked_at == 0) {
		return_asked_at = now;
		if (return_call != NULL) {
			thread_call_enter(return_call);
		} else {
			end_the_run(NULL, NULL);
		}
		return;
	}
	absolutetime_to_nanoseconds(now - return_asked_at, &ns);
	if (ns >= (uint64_t)RETURN_FORCE_SECONDS * NSEC_PER_SEC) {
		say("usb: the run has not ended %u s after \"return\" (the data volume's save or a driver's stop is waiting): "
		    "back to the loader without them\n", RETURN_FORCE_SECONDS);
		loader_return();
	}
}

void
usb_console_start(void)
{
	return_call = thread_call_allocate(end_the_run, NULL);
}

void
usb_console_configured(void)
{
	hakios_ufs_summary("the USB console is up", 1 | 4);    /* ufs=3 only: what the storage did before the link */
	if (!wifi_report_said) {
		wifi_report_said = true;
		want_wifi_report = true;
	}
}

void
usb_console_poll(void)
{
	if (want_wifi_report) {
		want_wifi_report = false;
		hakios_wifi_report(true);
	}
	if (want_return) {
		return_check();
	}
}
