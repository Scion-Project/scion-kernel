/*
 * hakios.ufshc_link.c: the link: the controller found on the PCI bus, register polls, UniPro attributes read by DME_GET, Hibern8 exit, the link looked at, and QEMU's controller enabled from reset.
 */
#include "hakios.ufshc_internal.h"

/* ---- own mode ---- */

/* the first UFSHCI on the PCI bus: its registers (BAR0), mapped, memory decoding and bus mastering on */
uint64_t
hc_pci_find(void)
{
	if (hakios_pci_init() != 0) {
		hc_say("ufs: own: no PCI bus\n");
		return 0;
	}
	for (unsigned i = 0; i < hakios_pci_count(); i++) {
		struct hakios_pci_dev *d = hakios_pci_device(i);
		uint32_t bar0, bar1;
		uint16_t cmd;

		if ((d->class_rev >> 8) != 0x010901 && !(d->vendor == 0x1b36 && d->device == 0x0013)) {
			continue;
		}
		hc_qemu_ufs = (d->vendor == 0x1b36 && d->device == 0x0013);
		bar0 = hakios_pci_cfg_read32(d, 0x10);
		bar1 = hakios_pci_cfg_read32(d, 0x14);
		cmd = hakios_pci_cfg_read16(d, 0x04);
		hc_say("ufs: own: PCI %02x:%02x.%x, %04x:%04x, class %06x: BAR0 %llx, %llu KB (its configuration space, at ECAM "
		    "offset %x: BAR0 %08x BAR1 %08x, command %04x)%s\n", d->bus, d->slot, d->func, d->vendor, d->device,
		    d->class_rev >> 8, d->bar_pa[0], d->bar_size[0] >> 10, (uint32_t)d->bus << 20 | (uint32_t)d->slot << 15 |
		    (uint32_t)d->func << 12, bar0, bar1, cmd, d->firmware ? "; the firmware's: left alone" : "");
		if (d->firmware || d->bar_pa[0] == 0 || (d->bar_flags[0] & HAKIOS_PCI_BAR_IO) || d->bar_size[0] < 0x200) {
			continue;
		}
		hakios_pci_enable(d, false);
		hc_base = hakios_pci_map_bar(d, 0, 0, d->bar_size[0] < UFSHC_SIZE ? d->bar_size[0] : UFSHC_SIZE);
		return hc_base != 0 ? d->bar_pa[0] : 0;
	}
	hc_say("ufs: own: no UFS host controller on the PCI bus (class 01/09/01)\n");
	return 0;
}

bool
hc_poll(uint32_t reg, uint32_t mask, uint32_t want, uint32_t ms)
{
	for (uint64_t t = mach_absolute_time(); hc_us_since(t) < ms * 1000ULL;) {
		if ((hc_read(reg) & mask) == want) {
			return true;
		}
		delay(10);
	}
	return (hc_read(reg) & mask) == want;
}

/*
 * A local UniPro/M-PHY attribute, read with DME_GET (UFSHCI 5.6.4): the only UIC command this
 * driver sends to a controller it did not enable itself, and it reads. 0: read, the value in *v.
 */
static int
hc_dme_get(uint16_t attr, uint16_t sel, uint32_t *v)
{
	uint32_t result;

	if ((hc_read(UFSHC_HCS) & HCS_UCRDY) == 0) {
		return EBUSY;
	}
	hc_write(UFSHC_IS, IS_UCCS);
	hc_write(UFSHC_UICCMDARG1, (uint32_t)attr << 16 | sel);
	hc_write(UFSHC_UICCMDARG2, 0);
	hc_write(UFSHC_UICCMDARG3, 0);
	hc_write(UFSHC_UICCMD, UIC_DME_GET);
	if (!hc_poll(UFSHC_IS, IS_UCCS, IS_UCCS, 100)) {
		return ETIMEDOUT;
	}
	result = hc_read(UFSHC_UICCMDARG2) & 0xff;
	*v = hc_read(UFSHC_UICCMDARG3);
	hc_write(UFSHC_IS, IS_UCCS);
	return result == 0 ? 0 : EIO;
}

/*
 * DME_HIBERNATE_EXIT (UIC 0x18): the link out of Hibern8, where ABL's shutdown left the Pixel 6a's (PixOS, "ABL's UFS
 * shutdown"; its own softer alternative, untested there). Only with ufs_native_h8exit=1 and a SoC that allows it.
 */
int
hc_h8_exit(void)
{
	uint32_t result;

	if ((hc_read(UFSHC_HCS) & HCS_UCRDY) == 0) {
		return EBUSY;
	}
	hc_write(UFSHC_IS, IS_UCCS);
	hc_write(UFSHC_UICCMDARG1, 0);
	hc_write(UFSHC_UICCMDARG2, 0);
	hc_write(UFSHC_UICCMDARG3, 0);
	hc_write(UFSHC_UICCMD, UIC_DME_HIBERNATE_EXIT);
	if (!hc_poll(UFSHC_IS, IS_UCCS, IS_UCCS, 500)) {
		return ETIMEDOUT;
	}
	result = hc_read(UFSHC_UICCMDARG2) & 0xff;
	hc_write(UFSHC_IS, IS_UCCS);
	return result == 0 ? 0 : EIO;
}

/*
 * The link look (ufs_native_step=2): the link as UEFI left it, from the host's own attributes (PA layer, UniPro 1.6): the
 * lanes there are, connected and active, the gears, the power mode and the HS series. The S9's
 * device tree asks for two lanes at HS-G3 (ufs,pmd-attr-lane, ufs,pmd-attr-gear) and Silicium's
 * UFS driver sets FAST mode, rate B (UfsDxe.h UFS_POWER_MODE, UFS_RATE). Only a link that is up
 * and has a lane each way is taken on; the rest is said.
 */
const char *
hc_link_look(void)
{
	static const struct {
		uint16_t attr;
		const char *name;
	} pa[] = {
		{ 0x1520, "PA_AvailTxDataLanes" }, { 0x1540, "PA_AvailRxDataLanes" }, { 0x1561, "PA_ConnectedTxDataLanes" },
		{ 0x1581, "PA_ConnectedRxDataLanes" }, { 0x1560, "PA_ActiveTxDataLanes" }, { 0x1580, "PA_ActiveRxDataLanes" },
		{ 0x1568, "PA_TxGear" }, { 0x1583, "PA_RxGear" }, { 0x1571, "PA_PWRMode" }, { 0x156a, "PA_HSSeries" },
		{ 0x1587, "PA_MaxRxHSGear" },
	};
	uint32_t v[sizeof(pa) / sizeof(pa[0])] = { 0 }, hcs = hc_read(UFSHC_HCS), failed = 0;

	for (unsigned i = 0; i < sizeof(pa) / sizeof(pa[0]); i++) {
		int e = hc_dme_get(pa[i].attr, 0, &v[i]);

		if (e != 0) {
			failed |= 1u << i;
		}
		hc_say("ufs: own: link: %-24s %04x: %s%u\n", pa[i].name, pa[i].attr, e == 0 ? "" : "NOT READ, ", e == 0 ? v[i] :
		    (uint32_t)e);
	}
	hc_say("ufs: own: link: HCS %08x (device %s, UIC %s); %u lanes each way connected (%u, %u), gear %u/%u, power mode "
	    "%02x (%s), series %s\n", hcs, (hcs & HCS_DP) ? "present" : "ABSENT", (hcs & HCS_UCRDY) ? "ready" : "NOT READY",
	    v[2] < v[3] ? v[2] : v[3], v[2], v[3], v[6], v[7], v[8], v[8] == 0x11 ? "FAST both ways" : v[8] == 0x22 ?
	    "SLOW both ways" : v[8] == 0x44 ? "FASTAUTO" : v[8] == 0x55 ? "SLOWAUTO" : "other", v[9] == 2 ? "B" : v[9] == 1 ?
	    "A" : "?");
	if ((hcs & HCS_DP) == 0) {
		return "no device present";
	}
	if (failed & (3u << 2)) {
		return hc_soc->may_enable ? NULL : "the connected lanes could not be read (DME_GET)";
	}
	if (v[2] == 0 || v[3] == 0) {
		return "no lane connected one way or the other: the link is down";
	}
	return NULL;
}

/* QEMU's alone: the controller enabled, the link started, a device present */
const char *
hc_enable_from_reset(void)
{
	hc_write(UFSHC_HCE, 1);
	if (!hc_poll(UFSHC_HCE, 1, 1, 100)) {
		return "HCE did not read 1";
	}
	if (!hc_poll(UFSHC_HCS, HCS_UCRDY, HCS_UCRDY, 100)) {
		return "not ready for a UIC command";
	}
	for (int tries = 1; tries <= 3; tries++) {
		uint32_t result;

		hc_write(UFSHC_IS, hc_read(UFSHC_IS));
		hc_write(UFSHC_UICCMDARG1, 0);
		hc_write(UFSHC_UICCMDARG2, 0);
		hc_write(UFSHC_UICCMDARG3, 0);
		hc_write(UFSHC_UICCMD, UIC_LINK_STARTUP);
		if (!hc_poll(UFSHC_IS, IS_UCCS, IS_UCCS, 500)) {
			hc_say("ufs: own: DME_LINKSTARTUP %d: no completion\n", tries);
			continue;
		}
		result = hc_read(UFSHC_UICCMDARG2) & 0xff;
		hc_write(UFSHC_IS, IS_UCCS);
		hc_say("ufs: own: DME_LINKSTARTUP %d: result %u, HCS %08x\n", tries, result, hc_read(UFSHC_HCS));
		if (result == 0 && hc_poll(UFSHC_HCS, HCS_DP, HCS_DP, 500)) {
			return NULL;
		}
	}
	return "the link did not start, or no device came up";
}
