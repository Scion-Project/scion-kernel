/*
 * The Galaxy S9's Wi-Fi, stage 2 (starlte, devices/starlte/WIFI.md): the kernel's side of brcmfmac, Broadcom's FullMAC
 * driver of Linux, compiled outside this tree on the same layer as the POCO's ath11k (tools/mk-brcmfmac.sh, wifi/lx)
 * and linked in as one object when it is there (xnu-build.sh). hakios.lx.c gives that object memory, time, threads
 * and the station; this file gives hakios.lx.c what it asks of the phone's radio -- the log, the options, the files,
 * how the radio sees memory -- and the object its PCIe device: the BCM4361 at 1:00.0 behind the root complex of
 * hakios.exynos_pcie.c (sys/hakios.exynos_pcie.h), which brcmfmac takes as a struct pci_dev (wifi/lx/brcmfmac/lx_pci.c).
 *
 * Only with boot-args wifi_pcie=6 (stage 1, then the device handed over) and brcmfmac=N; nothing is touched without
 * them. The steps are the object's (wifi/lx/brcmfmac/lx_brcmf.c), each said before it is taken:
 *   brcmfmac=1   brcmfmac's probe: its PCI device table, BAR0 and BAR1 mapped, bus mastering on, the chip's ID,
 *                revision and cores read through BAR0's window; the firmware is not asked for
 *   brcmfmac=2   ... the firmware, NVRAM and CLM asked for (fw/brcmfmac4361b2-pcie.bin, .txt, .clm_blob of the small
 *                image, or under bcmdhd's names from devices/starlte/firmware/wifi there or from the phone's own VENDOR
 *                partition at run time, ufs=2: hakios.bcm4361.c), the NVRAM the module's, read from the
 *                chip's OTP first (lx_os_radio_identity()); checked, not loaded
 *   brcmfmac=3   ... the firmware and NVRAM written to the chip's RAM (through BAR1), its processor started, its
 *                shared area read, the rings set up in memory the chip is to read and write
 *   brcmfmac=4   ... the firmware's interface: the first command over the rings (the first time the chip reads and
 *                writes memory: DMA), events, cfg80211's wiphy; the chip's interrupt looked at by a thread of the object
 *                every brcmfmac_poll_ms
 *   brcmfmac=5   ... the interrupt by INTx instead: SPI 253 of the GIC, level high, through the root complex's latch
 *                (ELBI's PCIE_IRQ_PULSE, cleared before the driver's handler runs). brcmfmac_poll=1 keeps the thread
 *   brcmfmac=6   ... the phone's own address: boot-arg wifi_mac, else fw/mac.info of the small image (the phone's
 *                /efs/wifi/.mac.info), given to brcmfmac, which sets it in the firmware (cur_etheraddr); without
 *                either, the firmware's own (its NVRAM's or OTP's), as at 4 and 5
 *   brcmfmac=7   ... the station: the interface up (the firmware's "up"), en0 on it and the station given to the
 *                kernel (sys/hakios.sta.h), so that iOS's Wi-Fi settings scan through it; nothing is joined
 *   brcmfmac=8   ... joining: an open network, or WPA2 with a passphrase (the four-way handshake by the object's
 *                lx_wpa.c, the keys given to the firmware), then frames; and the network of fw/network of the small
 *                image (its name on the first line, its passphrase on the second), if there is one, joined at once
 * The files and the network (all optional; the firmware, NVRAM and CLM are found in fw/ or the phone's VENDOR):
 *   wifi_vendor=0        never read the radio's files from the phone's VENDOR partition (default: read them there, ufs=2)
 *   wifi_vendor_part=<name>  the partition the radio's files are read from (default VENDOR)
 *   wifi_fw=<name>       the station firmware's bcmdhd name, in fw/ or VENDOR (default bcmdhd_sta.bin_b2 for B2)
 *   wifi_nvram=<name>    the NVRAM's name there (default: the module's, from the chip's OTP; else a guess, logged)
 *   wifi_ssid=<name>     brcmfmac=8 without fw/network: the network's name, a byte as %XX (a space is %20)
 *   wifi_psk=<text>      its passphrase, the same way (8 to 63 bytes); never logged, but the command line is the image's
 * The way back to the loader (hakios_wifi_stop(), hakios_wifi_quiesce()): the driver taken down in order when it got as far
 * as its interface (lx_stop()), then the radio held in reset and unpowered (hakios_exynos_pcie_quiesce()).
 *
 * Memory the chip reads and writes is shown to it at its physical addresses: the PCIe SysMMU (0x11420000), which
 * Android puts in between, is not touched. Whether the controller's master then reaches memory is the open question
 * step 4 answers.
 *
 * What was checked: compiled, and the object built and linked (tools/mk-brcmfmac.sh); it has not run on the phone.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/hakios.exynos_pcie.h>
#include <sys/hakios.input.h>
#include <sys/hakios.lx.h>
#include <sys/hakios.sta.h>
#include <sys/systm.h>
#include <sys/hakios.xnu.h>

#include "hakios.brcmfmac_internal.h"
#include "hakios.radio_port.h"

static LCK_GRP_DECLARE(brcmfmac_lock_group, "hakios-brcmfmac");
static LCK_MTX_DECLARE(say_lock, &brcmfmac_lock_group);
uint32_t brcmfmac_steps;                /* brcmfmac=N */
static bool started;                    /* the driver was started (brcmfmac=1 and up) */

/*
 * The hooks below (hakios_wifi_*()) are weak: a kernel built with the WCN6750's driver as well (WIFI, every driver being
 * built unless a configuration leaves it out) has that driver's, and that driver's object (xnu-build.sh); brcmfmac is then
 * not started (hakios_brcmfmac_start()).
 */

/* ---- the log: every line both into the loader's log (pstore on this phone) and the console -------------------- */

static void
say_line(const char *line)
{
	lck_mtx_lock(&say_lock);
	loader_log_line(line);
	printf("%s", line);
	lck_mtx_unlock(&say_lock);
}

__attribute__((weak)) int
hakios_wifi_say(const char *format, ...)
{
	char line[400];
	va_list list;

	va_start(list, format);
	vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	say_line(line);
	return 0;
}

/* (no line is kept back here: what the WCN6750's driver keeps for a quiet session, this one says) */
__attribute__((weak)) int
hakios_wifi_tell(const char *format, ...)
{
	char line[400];
	va_list list;

	va_start(list, format);
	vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	say_line(line);
	return 0;
}

__attribute__((weak)) uint32_t
hakios_wifi_option(const char *name)
{
	uint32_t value = 0;

	if (strcmp(name, "brcmfmac") == 0) {
		return brcmfmac_steps;
	}
	PE_parse_boot_argn(name, &value, sizeof(value));
	return value;
}

/* ---- what hakios.lx.c asks of the radio --------------------------------------------------------------------- */

/* There is no processor to start before the driver: the radio's own is started by brcmfmac (step 3). */
__attribute__((weak)) bool
hakios_wifi_dsp_is_up(void)
{
	return true;
}

/* At its physical address: the PCIe SysMMU is not used (above). */
__attribute__((weak)) bool
hakios_wifi_radio_map(uint64_t physical, uint64_t size, unsigned long long *address)
{
	static bool said;

	if (!said) {
		said = true;
		say("brcmfmac: memory for the radio is shown to it at its physical addresses (the first: %#llx, %llu KB); "
		    "the PCIe SysMMU is not used\n", physical, size >> 10);
	}
	*address = physical;
	return true;
}

/* MSI is off on this root complex (the device tree's use-msi = "false"): no vectors */
__attribute__((weak)) bool
hakios_wifi_radio_msi(__unused unsigned long long *address, __unused uint32_t *data, __unused uint32_t *first_spi)
{
	return false;
}

/*
 * brcmfmac=8: the network to join: fw/network of the small image (fw-wifi/network: its name on the first line, its
 * passphrase on the second; hakios.wifi.c reads the same file on the POCO), else boot-args wifi_ssid and wifi_psk (a
 * space or any other byte as %XX, so that a name with spaces fits on the command line; an image made with them carries
 * them: keep it to yourself). Only the lengths are said, never the name or the passphrase.
 */
static unsigned
unescape(const char *text, uint8_t *out, unsigned room)
{
	unsigned n = 0;

	for (const char *p = text; *p != 0; p++) {
		int c = (unsigned char)*p;

		if (c == '%' && p[1] != 0 && p[2] != 0) {
			char hex[3] = { p[1], p[2], 0 };
			char *end;
			unsigned long v = strtoul(hex, &end, 16);

			if (*end == 0) {
				c = (int)v;
				p += 2;
			}
		}
		if (n == room) {
			return room + 1;
		}
		out[n++] = (uint8_t)c;
	}
	return n;
}

static bool
network_from_args(uint8_t *name, unsigned *name_length, uint8_t *passphrase, unsigned *passphrase_length)
{
	char text[200];
	unsigned n, p;

	if (!PE_parse_boot_arg_str("wifi_ssid", text, sizeof(text)) || text[0] == 0) {
		return false;
	}
	n = unescape(text, name, *name_length);
	p = 0;
	if (PE_parse_boot_arg_str("wifi_psk", text, sizeof(text))) {
		p = unescape(text, passphrase, *passphrase_length);
	}
	memset(text, 0, sizeof(text));
	say("brcmfmac: 8: boot-args wifi_ssid, wifi_psk: a name of %u bytes and a passphrase of %u bytes%s\n", n, p,
	    n == 0 || n > 32 || p < 8 || p > 63 ? ": NOT A NAME OF 1 TO 32 BYTES AND A PASSPHRASE OF 8 TO 63" : "");
	if (n == 0 || n > 32 || p < 8 || p > 63) {
		return false;
	}
	*name_length = n;
	*passphrase_length = p;
	return true;
}

/* The network to join (above): fw/network first, the boot-args when there is none */
__attribute__((weak)) bool
hakios_wifi_network(uint8_t *name, unsigned *name_length, uint8_t *passphrase, unsigned *passphrase_length)
{
	uint64_t size = 0;
	const uint8_t *file = brcmfmac_steps >= 8 ? hakios_image_file("fw", "network", &size, NULL) : NULL, *end = file + size, *line = file;
	unsigned lengths[2] = { 0, 0 }, sizes[2] = { *name_length, *passphrase_length };
	uint8_t *where[2] = { name, passphrase };

	if (file == NULL) {
		return brcmfmac_steps >= 8 && network_from_args(name, name_length, passphrase, passphrase_length);
	}
	for (unsigned n = 0; n < 2 && line < end; n++) {
		const uint8_t *stop = line;

		while (stop < end && *stop != '\n') {
			stop++;
		}
		lengths[n] = (unsigned)(stop - line) - (stop > line && stop[-1] == '\r' ? 1 : 0);
		if (lengths[n] > sizes[n]) {
			lengths[n] = 0;
		} else {
			memcpy(where[n], line, lengths[n]);
		}
		line = stop + 1;
	}
	say("brcmfmac: 8: fw/network: a name of %u bytes and a passphrase of %u bytes%s\n", lengths[0], lengths[1],
	    lengths[0] == 0 || lengths[0] > 32 || lengths[1] < 8 || lengths[1] > 63 ? ": NOT A NAME OF 1 TO 32 BYTES AND A "
	    "PASSPHRASE OF 8 TO 63" : "");
	if (lengths[0] == 0 || lengths[0] > 32 || lengths[1] < 8 || lengths[1] > 63) {
		return false;
	}
	*name_length = lengths[0];
	*passphrase_length = lengths[1];
	return true;
}

/* ---- the radio on PCIe, for the object's struct pci_dev (sys/hakios.lx.h) ------------------------------------- */

int
lx_os_pci_device(unsigned *vendor, unsigned *device)
{
	uint32_t id;

	if (hakios_radio_port != NULL) {
		return hakios_radio_port->device(vendor, device);
	}
	if (!hakios_exynos_pcie_ready()) {
		return 0;
	}
	id = hakios_exynos_pcie_config_read(0);
	*vendor = id & 0xffff;
	*device = id >> 16;
	return 1;
}

unsigned
lx_os_pci_config_read(unsigned offset)
{
	return hakios_radio_port != NULL ? hakios_radio_port->config_read(offset) : hakios_exynos_pcie_config_read(offset);
}

void
lx_os_pci_config_write(unsigned offset, unsigned value)
{
	if (hakios_radio_port != NULL) {
		hakios_radio_port->config_write(offset, value);
		return;
	}
	hakios_exynos_pcie_config_write(offset, value);
}

int
lx_os_pci_bar(unsigned bar, unsigned long long *address, unsigned long long *size)
{
	uint64_t a, s;

	if (!(hakios_radio_port != NULL ? hakios_radio_port->bar(bar, &a, &s) : hakios_exynos_pcie_bar(bar, &a, &s))) {
		return 0;
	}
	*address = a;
	*size = s;
	return 1;
}

void
lx_os_pci_say_dma(const char *when)
{
	if (hakios_radio_port != NULL) {
		hakios_radio_port->say_dma(when);
		return;
	}
	hakios_exynos_pcie_say_dma(when);
}

/*
 * ---- the way back to the loader. hakios_wifi_stop(): where a run ends in order (loader_return_after, the host's "xl
 * stop", too hot, the battery low), on a thread: the driver taken down in order (lx_stop(): the network left, the
 * interface down, brcmfmac's removal, which resets the chip) if it got as far as its interface, then the radio held in
 * reset and unpowered (hakios_exynos_pcie_quiesce(), the same that loader_return() calls). hakios_wifi_quiesce(): on
 * every way back, after a panic too, with one processor left and interrupts off: no lock and no sleep, only SPI 253
 * masked; loader_return() calls hakios_exynos_pcie_quiesce() after it for the rest. Weak: a kernel with the WCN6750's
 * driver too has that driver's (it does not start this one).
 */
__attribute__((weak)) void
hakios_wifi_stop(void)
{
	static bool stopped;

	if (stopped) {
		return;
	}
	stopped = true;
	if (started) {
		say("brcmfmac: the run ends in order: the driver taken down (lx_stop)\n");
		hakios_lx_stop();
	}
	if (hakios_radio_port != NULL) {
		hakios_radio_port->off();
		return;
	}
	hakios_exynos_pcie_quiesce();
}

#ifdef HAKIOS_WIFI_STA
/*
 * brcmfmac=8 with fw/network: the network joined the way anybody joins one, by asking the station (sys/hakios.sta.h),
 * as soon as the object has offered it; and again whenever the radio is turned on, until iOS asks for another.
 */
static void
join_given(__unused void *parameter, __unused wait_result_t result)
{
	static struct hakios_sta_join what;
	struct hakios_sta_state state;
	unsigned name_length = sizeof(what.ssid), passphrase_length = sizeof(what.passphrase), waited;
	int error;

	bzero(&what, sizeof(what));
	if (!hakios_wifi_network(what.ssid, &name_length, what.passphrase, &passphrase_length)) {
		say("brcmfmac: 8: no network given to join at the start (fw-wifi/network): the station waits to be asked\n");
		thread_terminate(current_thread());
	}
	what.ssid_length = (uint8_t)name_length;
	what.passphrase_length = (uint8_t)passphrase_length;
	what.security = HAKIOS_STA_WPA2_PSK;
	for (waited = 0; !hakios_sta_present() && waited < 1200; waited++) {
		delay_for_interval(100, NSEC_PER_MSEC);
	}
	if (!hakios_sta_present()) {
		say("brcmfmac: 8: no station was offered in 120 s: the network of fw/network is not joined\n");
		bzero(&what, sizeof(what));
		thread_terminate(current_thread());
	}
	say("brcmfmac: 8: the station is there, %u.%u s after the driver began: the network of fw/network is asked for\n",
	    waited / 10, waited % 10);
	error = hakios_sta_ask_join_standing(&what);
	bzero(&what, sizeof(what));
	for (waited = 0; error == 0 && hakios_sta_busy() && waited < 600; waited++) {
		delay_for_interval(100, NSEC_PER_MSEC);
	}
	hakios_sta_state(&state);
	say("brcmfmac: 8: %s (%d, %d)\n", state.phase == HAKIOS_STA_JOINED ? "THE NETWORK OF FW/NETWORK IS JOINED" :
	    "THE NETWORK OF FW/NETWORK IS NOT JOINED", error, state.last_error);
	thread_terminate(current_thread());
}
#endif

/* ---- the start: called by wifi_pcie=6 on stage 1's thread, or by the driver of another phone's radio ----------- */

void
hakios_brcmfmac_start(void)
{
#ifdef HAKIOS_WIFI
	say("brcmfmac: this kernel has the WCN6750's driver, and its object: brcmfmac is not started\n");
	return;
#endif
	if (!PE_parse_boot_argn("brcmfmac", &brcmfmac_steps, sizeof(brcmfmac_steps)) || brcmfmac_steps == 0) {
		say("brcmfmac: the device is handed over but the driver is not started (brcmfmac=N, 1 to 8)\n");
		return;
	}
	say("brcmfmac: brcmfmac=%u: Linux's brcmfmac on the BCM4361, step by step (devices/starlte/WIFI.md)\n", brcmfmac_steps);
	(void)hakios_brcmfmac_run(brcmfmac_steps);
}

int
hakios_brcmfmac_run(uint32_t steps)
{
	int error;

	brcmfmac_steps = steps;
	if ((error = hakios_lx_prepare()) != 0) {
		say("brcmfmac: the driver's preparation fails: %d\n", error);
		return error;
	}
	started = true;
	if (brcmfmac_steps >= 7) {
		/* en0 made now on the phone's address, if it has one: iOS's Wi-Fi side looks for it early, and once */
		hakios_lx_net_early();
	}
	if (brcmfmac_steps >= 8) {
#ifdef HAKIOS_WIFI_STA
		thread_t thread;

		if (kernel_thread_start(join_given, NULL, &thread) == KERN_SUCCESS) {
			thread_set_thread_name(thread, "brcmfmac-join");
			thread_deallocate(thread);
		}
#else
		say("brcmfmac: 8: this kernel has no station layer (WIFI_STA): nothing above the driver asks it to join\n");
#endif
	}
	error = hakios_lx_start();
	say("brcmfmac: the driver's start returns %d\n", error);
	return error;
}
