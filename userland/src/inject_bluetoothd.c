/*
 * libhakios.bluetoothd.dylib: bluetoothd on the Galaxy S9 (build.sh BT=1, which also puts it into bluetoothd through
 * etc/inject.conf).
 *
 * When an accessory offers iAP over Bluetooth (the Sony WH-1000XM3 does, on an RFCOMM channel), bluetoothd 16.5 opens
 * the "Wireless IAP" profile as soon as the device is paired: it makes a PTY (openpty: "Tried to open PTY with central
 * = 17, peripheral = 18"), hands the peripheral end to the accessory server (com.apple.accessories.transport-server,
 * accessoryd: not on this system, "Could not establish connection to IAP") and from then on writes what the
 * accessory sends over iAP into the central end -- from its stack thread, holding the stack's mutex. Nobody reads the
 * other end, so after a few hundred bytes the PTY is full and that write() sleeps in the kernel ("ptcout") for good;
 * 20 s later bluetoothd's own watchdog finds the mutex still taken ("Stack Mutex try lock failed and watchdog has
 * struck twice -- abort"), bluetoothd exits and the headphones are dropped (phone 1, 3 November, 15:26).
 *
 * bluetoothd itself makes the central end non-blocking in one of its configurations (after openpty: fcntl(F_GETFL),
 * "Flags are 0x%08x", fcntl(F_SETFL, | O_NONBLOCK)), only not in the one this phone gets. So here, in bluetoothd and
 * nowhere else, openpty's central end is always made non-blocking: a write the PTY has no room for fails (EAGAIN) and
 * is dropped instead of stopping the stack. iAP itself goes nowhere (there is no accessory server); A2DP, AVRCP and
 * HFP do not use the PTY.
 *
 * And the power-off from Settings (h4_fill below): the H4 transport's entry that the stack's shutdown calls is filled.
 */
#include <crt_externs.h>
#include <dispatch/dispatch.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include <termios.h>
#include <unistd.h>
#include <util.h>

static void
say(const char *format, ...)
{
	char line[300];
	va_list ap;
	int n;

	va_start(ap, format);
	n = vsnprintf(line, sizeof(line), format, ap);
	va_end(ap);
	if (n > 0) {
		write(2, line, (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1);
	}
}

/*
 * The power-off from Settings: bluetoothd's stack shutdown (0x1000f3970 of 20F66's bluetoothd) calls the HCI transport's
 * entry at +96 (0x1000e656c: "if the transport's first word is not 0, branch to its +96") without looking whether it is
 * there -- and the transport this phone gets, "H4" (a UART: BT_HCI_TRANSPORT unset, "Searching for transport: \"H4\""), has
 * first word 1 and NULL at +96 (the iPhones use PCIE, whose table has it). bluetoothd jumped to 0 at every power-off
 * (SIGSEGV at address 0, step 87, 16 November), was started again by launchd, and the switch in Settings took that long.
 * The entry is given a function that does nothing and answers 0, in the H4 table only, and only if it is what was read here:
 * the table at 0x100844218 named "H4", first word 1, +96 NULL.
 */
static int
h4_nothing(void)
{
	return 0;
}

static void
h4_fill(void)
{
	/* bluetoothd's own slide: its header (the main executable's), not image 0's -- step 88 read a wrong address with that */
	intptr_t slide = (intptr_t)_NSGetMachExecuteHeader() - (intptr_t)0x100000000UL;
	uint8_t *table = (uint8_t *)(0x100844218UL + (uintptr_t)slide);
	const char *name = *(const char **)(table + 8);
	void **entry = (void **)(table + 96);
	uintptr_t lo = 0x100000000UL + (uintptr_t)slide, hi = lo + 0x900000;

	if ((uintptr_t)name < lo || (uintptr_t)name >= hi) {
		say("libhakios.bluetoothd: the H4 transport's name pointer %p is not in bluetoothd: its +96 left alone\n", name);
		return;
	}
	if (strcmp(name, "H4") != 0 || *(uint32_t *)table != 1 || *entry != NULL) {
		say("libhakios.bluetoothd: the H4 transport's table is not as read (%s, %u, %p): its +96 left alone\n",
		    name != NULL ? name : "?", *(uint32_t *)table, *entry);
		return;
	}
	*entry = (void *)h4_nothing;
	say("libhakios.bluetoothd: the H4 transport's +96 (called at power-off, NULL in 20F66) given a function that does nothing\n");
}

__attribute__((constructor)) static void
hello(void)
{
	say("libhakios.bluetoothd: in bluetoothd (pid %d): openpty's central end non-blocking\n", getpid());
	/* two seconds on (no power-off comes that soon): the table is read once bluetoothd is running, not from inside dyld */
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 2 * NSEC_PER_SEC), dispatch_get_global_queue(QOS_CLASS_DEFAULT, 0), ^{
		h4_fill();
	});
}

static int
my_openpty(int *central, int *peripheral, char *name, struct termios *termp, struct winsize *winp)
{
	int r = openpty(central, peripheral, name, termp, winp);
	int saved = errno;

	if (r == 0 && central != NULL) {
		int flags = fcntl(*central, F_GETFL);

		if (flags >= 0 && fcntl(*central, F_SETFL, flags | O_NONBLOCK) == 0) {
			say("libhakios.bluetoothd: PTY %s: central end %d non-blocking (nothing reads the other end here)\n",
			    name != NULL ? name : "?", *central);
		}
	}
	errno = saved;
	return r;
}

__attribute__((used)) static const struct { const void *replacement, *replacee; } interposers[]
    __attribute__((section("__DATA,__interpose"))) = {
	{ (const void *)my_openpty, (const void *)openpty },
};
