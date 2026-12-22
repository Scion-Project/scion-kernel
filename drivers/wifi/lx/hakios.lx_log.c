/*
 * Darwin-on-hakios: what the Wi-Fi driver's object says (hakios.lx.c is the rest of the kernel's side of it): its lines to the
 * kernel's log, the last of them kept, and said again on the USB console.
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <sys/hakios.input.h>
#include <sys/hakios.lx.h>
#include <sys/systm.h>
#include <sys/hakios.xnu.h>
#include "hakios.mac_scrub.h"
#include "hakios.radio_port.h"

#define say hakios_wifi_say

/*
 * The radio's log, kept: what the Linux driver and its bus say (lx_os_print(), lx_os_tell(), hakios_wifi_report_add()),
 * the last REPORT_SIZE bytes of it, whole lines. The kernel's own log is a ring that the boot's chatter wraps before
 * anyone is connected; this is said again on the USB console when it is first up and on its "wifi"
 * (hakios_wifi_report()), with what the driver says of itself at that moment (lx_os_wifi_state()).
 */
#define REPORT_SIZE     (32u * 1024u)
static LCK_GRP_DECLARE(report_group, "hakios-wifi-report");
static LCK_SPIN_DECLARE(report_lock, &report_group);
static char report[REPORT_SIZE];
static uint32_t report_len;
static void (*report_state)(void);
/* what was said when the driver's setup failed (lx_os_failure()): apart, so that the rest of the log does not push it out */
#define FAILURE_SIZE    (16u * 1024u)
static char failure[FAILURE_SIZE];
static uint32_t failure_len;
static bool failure_on;
static uint64_t failure_at;            /* when, in seconds since boot */

void
hakios_wifi_report_add(const char *line)
{
	size_t n = strlen(line);

	if (n == 0) {
		return;
	}
	if (n > REPORT_SIZE / 4) {
		n = REPORT_SIZE / 4;
	}
	lck_spin_lock(&report_lock);
	if (report_len + n > REPORT_SIZE) {
		uint32_t drop = report_len + (uint32_t)n - REPORT_SIZE + REPORT_SIZE / 8;
		char *nl;

		drop = drop < report_len ? drop : report_len;
		nl = memchr(report + drop, '\n', report_len - drop);
		drop = nl != NULL ? (uint32_t)(nl + 1 - report) : report_len;
		memmove(report, report + drop, report_len - drop);
		report_len -= drop;
	}
	memcpy(report + report_len, line, n);
	report_len += (uint32_t)n;
	if (failure_on && failure_len < FAILURE_SIZE) {
		uint32_t room = FAILURE_SIZE - failure_len;

		memcpy(failure + failure_len, line, n < room ? n : room);
		failure_len += (uint32_t)(n < room ? n : room);
	}
	lck_spin_unlock(&report_lock);
}

void
lx_os_failure(bool on)
{
	uint64_t ns;

	lck_spin_lock(&report_lock);
	if (on) {
		failure_len = 0;
		absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
		failure_at = ns / NSEC_PER_SEC;
	}
	failure_on = on;
	lck_spin_unlock(&report_lock);
}

/* lines of a copy of the kept log, one at a time to the loader's log (and so to the USB console) */
static void
report_lines(const char *copy, uint32_t len)
{
	char line[300];
	uint32_t at = 0;

	while (at < len) {
		uint32_t n = 0;

		while (at + n < len && n < sizeof(line) - 2 && copy[at + n] != '\n') {
			n++;
		}
		memcpy(line, copy + at, n);
		line[n] = '\n';
		line[n + 1] = 0;
		loader_log_line(line);
		at += n + (at + n < len && copy[at + n] == '\n' ? 1 : 0);
	}
}

void
lx_os_wifi_state(void (*state)(void))
{
	report_state = state;
}

void
hakios_wifi_report(bool first)
{
	char *copy, line[300];
	uint32_t len, flen;
	uint64_t fat;
	void (*state)(void) = report_state;

	if (first && report_len == 0) {
		return;
	}
	copy = kalloc_data(REPORT_SIZE + FAILURE_SIZE, Z_WAITOK);
	if (copy == NULL) {
		return;
	}
	lck_spin_lock(&report_lock);
	len = report_len;
	memcpy(copy, report, len);
	flen = failure_len;
	memcpy(copy + REPORT_SIZE, failure, flen);
	fat = failure_at;
	lck_spin_unlock(&report_lock);
	snprintf(line, sizeof(line), "wifi: the radio's log so far, %u bytes kept%s:\n", len,
	    first ? " (said again now that the console is up; again with \"wifi\")" : "");
	loader_log_line(line);
	report_lines(copy, len);
	loader_log_line("wifi: (end of what was kept)\n");
	if (flen != 0) {
		snprintf(line, sizeof(line), "wifi: what the driver said of itself when its setup failed, %llu s after boot (%u bytes):\n",
		    fat, flen);
		loader_log_line(line);
		report_lines(copy + REPORT_SIZE, flen);
		loader_log_line("wifi: (end of the failure's account)\n");
	}
	kfree_data(copy, REPORT_SIZE + FAILURE_SIZE);
	if (state != NULL) {
		loader_log_line("wifi: the driver now:\n");
		state();
	} else {
		loader_log_line("wifi: no driver to ask now\n");
	}
}

/* a line of another phone's radio: without the hardware addresses that are in it (hakios.radio_port.h) */
__attribute__((noinline)) static void
port_line(const char *text, int (*to)(const char *format, ...) __printflike(1, 2))
{
	char line[400];

	mac_scrub_copy(line, sizeof(line), text);
	hakios_wifi_report_add(line);
	to("%s", line);
}

void
lx_os_print(const char *text)
{
	if (hakios_radio_port != NULL) {
		port_line(text, hakios_wifi_say);
		return;
	}
	hakios_wifi_report_add(text);
	say("%s", text);
}

void
lx_os_tell(const char *text)
{
	if (hakios_radio_port != NULL) {
		port_line(text, hakios_wifi_tell);
		return;
	}
	hakios_wifi_report_add(text);
	hakios_wifi_tell("%s", text);
}

void
lx_os_panic(const char *text)
{
	panic("%s", text);
}
