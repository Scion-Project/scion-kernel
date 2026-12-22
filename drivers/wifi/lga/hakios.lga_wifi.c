/*
 * The Pixel 10's Wi-Fi (frankel: Broadcom's BCM4383, revision a3, behind port 1 of the Tensor G5's PCIe): this phone's half.
 * The driver itself is Linux's brcmfmac, the same as the Galaxy S9's (hakios.brcmfmac.c, hakios.lx.c, tools/mk-brcmfmac.sh
 * bcm4383); this file gives it the port, the files and the address, takes it as far as asked, and switches the chip off.
 *
 *   lga_wifi=1   a look: the port's facts and its subsystem's state, and the IOMMU in front of it, read. Nothing switched
 *   lga_wifi=2   the chip powered and the link brought up, its PCI name read, brcmfmac's probe: which chip, which cores.
 *                Its memory is not written and it is told no address of ours
 *   lga_wifi=3   ... the phone's own firmware and NVRAM written into it and its processor started. From here on it reads
 *                and writes our memory
 *   lga_wifi=4   ... the firmware's interface, the station up, and one scan: how many networks and how strong, no names.
 *                iOS does not see it
 *   lga_wifi=5   ... en0 and iOS's own Wi-Fi above it, as on the Galaxy S9; it stays up. With wifi_ssid= and wifi_psk= that
 *                network is joined at once (hakios.brcmfmac.c says how they are written); without, Settings does it
 * Off by default. Steps 2 to 4 switch the chip off again by themselves, and so does every failure of any step: no more reads
 * or writes of memory, the link stopped, the chip without power, the port's domain off (hakios_lga_pcie_down()).
 *
 * It needs lga_cpm=3 (the port's domain), lga_gpio=2 (the chip's power and reset pads) and, from step 2 on for the PHY's
 * corrections and from step 3 on for the firmware, the phone's storage (hakios.lga_wifi_phone.c: also lga_wifi_slot=,
 * lga_wifi_phy=). No rail, PMIC or SPMI register is written: the chip's supplies are on when Google's boot loader is done,
 * which the Pixel 10 Pro's port saw on its phone.
 *
 * Memory. The chip is shown physical addresses. In front of the port is inf_smmu, which the phone's storage and USB go
 * through too: it is read here and never written. On a Pixel 10 Pro the boot loader leaves it passing everything through as it
 * is; found in any other state, step 3 and up refuse before anything has power. The port is coherent (its node in the stock
 * tree says so), so the memory shared with the chip is ordinary cached memory; lga_wifi_coherent=0 takes the uncached view.
 *
 * The chip is polled (no interrupt is taken from it): brcmfmac_poll_ms= and the like are hakios.brcmfmac.c's. No line of the
 * log has the phone's address or any other: hakios.radio_port.h.
 *
 * Compiled; its decisions are tested on a computer (tools/lga-wifi-test.sh, tools/bcm4383-test.sh, tools/android-super-test.sh,
 * tools/lga-pcie-test.sh). Not run on a phone: docs/pixel10-wifi.md has the first runs, step by step.
 */
#include <kern/clock.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/hakios.input.h>
#include <sys/hakios.log.h>
#include <sys/hakios.sta.h>
#include <sys/hakios.xnu.h>
#include <sys/systm.h>
#include "hakios.bcm4383.h"
#include "hakios.lga_pcie.h"
#include "hakios.lga_wifi_internal.h"
#include "hakios.lga_wifi_plan.h"
#include "hakios.radio_port.h"

#define START_WAIT_MS           2000            /* after the CPM's, the pads' and the storage's own start */
#define PROBE_WAIT_S            5               /* step 2: what brcmfmac says of the chip */
#define FIRMWARE_WAIT_S         15              /* step 3: the firmware is waited for up to 5 s by brcmfmac */
#define STATION_WAIT_S          60              /* step 4 and 5: every command has timed out by then, if it is going to */
#define SCAN_WAIT_S             30

static uint32_t step;                           /* lga_wifi= */
static struct lga_wifi_plan plan;
static struct lga_wifi_phone phone;
static struct hakios_lga_pcie_endpoint chip;
static volatile bool chip_there;                /* the port is up and chip is what is behind it */
static vm_offset_t smmu;

/* ---- the SMMU in front of the port: read, never written ----------------------------------------------------- */

static enum lga_wifi_smmu
smmu_look(const char *when)
{
	static const char *const does[] = {
		[LGA_WIFI_SMMU_BYPASS] = "everything passes through it as it is",
		[LGA_WIFI_SMMU_REFUSES] = "IT REFUSES what it does not translate",
		[LGA_WIFI_SMMU_TRANSLATES] = "IT TRANSLATES",
		[LGA_WIFI_SMMU_CHANGING] = "IT IS BEING CHANGED",
	};
	uint32_t cr0, ack, gbpa;
	enum lga_wifi_smmu state;

	if (smmu == 0 && (smmu = ml_io_map(LGA_WIFI_SMMU_PA, LGA_WIFI_SMMU_SIZE)) == 0) {
		say("lga_wifi: the port's SMMU cannot be mapped\n");
		return LGA_WIFI_SMMU_CHANGING;
	}
	cr0 = *(volatile uint32_t *)(smmu + LGA_WIFI_SMMU_CR0);
	ack = *(volatile uint32_t *)(smmu + LGA_WIFI_SMMU_CR0ACK);
	gbpa = *(volatile uint32_t *)(smmu + LGA_WIFI_SMMU_GBPA);
	state = lga_wifi_smmu_does(cr0, ack, gbpa);
	say("lga_wifi: %s: the port's SMMU: CR0 %x (acknowledged %x), GBPA %x: %s\n", when, cr0, ack, gbpa, does[state]);
	return state;
}

/* ---- what the shared half asks (hakios.radio_port.h) ---------------------------------------------------------- */

static bool
radio_option(const char *name, uint32_t *value)
{
	if (strcmp(name, "brcmfmac") == 0) {
		*value = plan.driver;
		return true;
	}
	if (strcmp(name, "brcmfmac_poll") == 0) {
		*value = 1;
		return true;
	}
	return false;
}

static const uint8_t *
radio_file(const char *name, uint64_t *size)
{
	int i = bcm4383_file(name);

	if (i < 0 || phone.file[i].data == NULL) {
		return NULL;
	}
	*size = phone.file[i].size;
	return phone.file[i].data;
}

static bool
radio_address(uint8_t *address)
{
	if (phone.has_address) {
		memcpy(address, phone.address, sizeof(phone.address));
	}
	return phone.has_address;
}

static bool
radio_device(unsigned *vendor, unsigned *device)
{
	if (!chip_there) {
		return false;
	}
	*vendor = chip.ident.vendor;
	*device = chip.ident.device;
	return true;
}

/* (all ones without the chip, as from a bus with nobody on it) */
static uint32_t
radio_config_read(uint32_t offset)
{
	return chip_there && offset < 0x1000 ? chip.cfg.rd32(chip.cfg.ctx, (uint16_t)offset) : ~0u;
}

static void
radio_config_write(uint32_t offset, uint32_t value)
{
	if (chip_there && offset < 0x1000) {
		chip.cfg.wr32(chip.cfg.ctx, (uint16_t)offset, value);
	}
}

static bool
radio_bar(unsigned bar, uint64_t *address, uint64_t *size)
{
	if (!chip_there || bar >= PCI_CFG_BARS || !chip.bars[bar].present || chip.bars[bar].io) {
		return false;
	}
	*address = chip.bars[bar].addr;
	*size = chip.bars[bar].size;
	return true;
}

static void
radio_say_dma(const char *when)
{
	(void)smmu_look(when);
	if (chip_there) {
		say("lga_wifi: %s: the chip's command and status %08x\n", when, radio_config_read(PCI_CFG_COMMAND));
	}
}

static void
radio_off(void)
{
	chip_there = false;
	hakios_lga_pcie_down(LGA_WIFI_PORT);
	say("lga_wifi: the chip is switched off\n");
}

static struct hakios_radio_port radio = {
	.what = "the Pixel 10's BCM4383",
	.option = radio_option,
	.file = radio_file,
	.address = radio_address,
	.device = radio_device,
	.config_read = radio_config_read,
	.config_write = radio_config_write,
	.bar = radio_bar,
	.say_dma = radio_say_dma,
	.off = radio_off,
};

/* ---- the steps ---------------------------------------------------------------------------------------------------- */

/* the port and its link up, and behind it the chip this driver knows */
static bool
chip_up(void)
{
	const struct hakios_lga_pcie_want want = { .step = plan.pcie, .mastering = false, .phy_table = phone.phy.data,
		.phy_table_length = (size_t)phone.phy.size };
	const char *why = hakios_lga_pcie_bring_up(LGA_WIFI_PORT, &want);

	if (why != NULL) {
		say("lga_wifi: the port: %s\n", why);
		return false;                   /* (it is switched off again) */
	}
	if (plan.pcie < 5) {
		return true;
	}
	if (!hakios_lga_pcie_endpoint(LGA_WIFI_PORT, &chip) || !bcm4383_is(chip.ident.vendor, chip.ident.device)) {
		say("lga_wifi: WHAT IS BEHIND THE PORT IS NOT THE BCM4383 (%04x:%04x): left alone\n", chip.ident.vendor, chip.ident.device);
		radio_off();
		return false;
	}
	say("lga_wifi: THE BCM4383 IS THERE: %04x:%04x, link generation %u on %u lane(s)\n", chip.ident.vendor, chip.ident.device,
	    chip.speed, chip.width);
	chip_there = true;
	return true;
}

static bool
wait_until(bool (*done)(void), unsigned seconds)
{
	for (unsigned tenths = 0; tenths < seconds * 10; tenths++) {
		if (done()) {
			return true;
		}
		delay_for_interval(100, NSEC_PER_MSEC);
	}
	return done();
}

static bool
station_idle(void)
{
	return !hakios_sta_busy();
}

/* step 4: one scan of every channel; what was heard is counted, not named */
static bool
scan(void)
{
	static struct hakios_sta_scan every;
	static struct hakios_sta_bss bss;
	unsigned networks = 0, low = 0;
	int strongest = -200, error = hakios_sta_powered() ? 0 : hakios_sta_ask_power(true);

	if (error != 0 || !wait_until(station_idle, SCAN_WAIT_S) || (error = hakios_sta_ask_scan(&every)) != 0) {
		say("lga_wifi: the station does not take a scan (%d)\n", error);
		return false;
	}
	if (!wait_until(station_idle, SCAN_WAIT_S)) {
		say("lga_wifi: the scan is not over after %u s\n", SCAN_WAIT_S);
		return false;
	}
	for (; hakios_sta_heard(networks, &bss); networks++) {
		low += bss.frequency < 3000;
		strongest = bss.rssi > strongest ? bss.rssi : strongest;
	}
	if (networks == 0) {
		say("lga_wifi: the scan heard nobody\n");
		return false;
	}
	say("lga_wifi: THE SCAN HEARD %u NETWORKS: %u at 2.4 GHz, %u above; the strongest at %d dBm\n", networks, low, networks - low,
	    strongest);
	return true;
}

static void
run(void)
{
	bool good = true;

	say("lga_wifi: lga_wifi=%u: %s, step by step (docs/pixel10-wifi.md)\n", step, radio.what);
	if (step >= 2) {
		uint32_t coherent = 1;

		PE_parse_boot_argn("lga_wifi_coherent", &coherent, sizeof(coherent));
		radio.coherent = coherent != 0;
		radio.to_ios = plan.ios;
		hakios_radio_port = &radio;
		/* the driver's memory, in one piece of 44 MB: now, while there is one */
		if (hakios_lx_prepare() != 0) {
			say("lga_wifi: no memory for the driver: nothing is switched on\n");
			return;
		}
		lga_wifi_read_tree(&phone);
		if (!lga_wifi_read_files(&phone, plan.files)) {
			say("lga_wifi: nothing is switched on\n");
			return;
		}
	}
	if (!lga_wifi_smmu_ok(smmu_look("before anything")) && plan.dma) {
		say("lga_wifi: THE CHIP'S READS AND WRITES WOULD NOT REACH OUR MEMORY AS THEY ARE: nothing is switched on. That SMMU is the "
		    "phone's storage's too, and this driver does not write it\n");
		return;
	}
	if (!chip_up() || plan.driver == 0) {
		return;
	}
	if (plan.ios) {
		hakios_net_init();
	}
	good = hakios_brcmfmac_run(plan.driver) == 0;
	if (good && plan.station) {
		good = wait_until(hakios_sta_present, STATION_WAIT_S);
		say("lga_wifi: %s\n", good ? "THE STATION IS THERE" : "NO STATION: the driver did not get that far");
	} else if (good) {
		delay_for_interval(plan.files ? FIRMWARE_WAIT_S : PROBE_WAIT_S, NSEC_PER_SEC);
	}
	if (good && plan.ios) {
		say("lga_wifi: iOS has the radio\n");
		return;
	}
	if (good && plan.station) {
		good = scan();
	}
	say("lga_wifi: lga_wifi=%u is over%s: the chip goes off\n", step, good ? "" : ", NOT AS IT SHOULD");
	hakios_wifi_stop();                     /* the driver down in its own order, then radio_off() */
}

static void
runs(__unused void *parameter, __unused wait_result_t result)
{
	run();
	thread_terminate(current_thread());
}

/* a thread of its own: the waits are long */
static void
start(__unused thread_call_param_t a, __unused thread_call_param_t b)
{
	thread_t thread;

	if (kernel_thread_start(runs, NULL, &thread) != KERN_SUCCESS) {
		say("lga_wifi: no thread: nothing started\n");
		return;
	}
	thread_set_thread_name(thread, "lga-wifi");
	thread_deallocate(thread);
}

__startup_func
static void
lga_wifi_init(void)
{
	static thread_call_t start_call;
	uint64_t deadline;

	if (!PE_parse_boot_argn("lga_wifi", &step, sizeof(step)) || step == 0) {
		return;
	}
	if (!lga_wifi_plan(step, &plan)) {
		say("lga_wifi: no step %u: nothing started\n", step);
		return;
	}
	start_call = thread_call_allocate(start, NULL);
	if (start_call == NULL) {
		say("lga_wifi: no call to start from: nothing started\n");
		return;
	}
	clock_interval_to_deadline(START_WAIT_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(start_call, deadline);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, lga_wifi_init);
