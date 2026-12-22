/*
 * The Galaxy S9's Wi-Fi chip, the BCM4361, as its phone has it (hakios.brcmfmac.c starts its driver): which maker's module it
 * is, from its OTP; the names the vendor gives its firmware, NVRAM and CLM; the phone's own address.
 */
#include <libkern/libkern.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.bcm4361_cis.h>
#include <sys/hakios.input.h>
#include <sys/hakios.lx.h>
#include <sys/hakios.macaddr.h>
#include <sys/systm.h>
#include <sys/hakios.xnu.h>

#include "hakios.brcmfmac_internal.h"

/*
 * Which module this phone's chip is: brcmfmac's probe reads the CIS the module's maker wrote into the chip's OTP, the way
 * bcmdhd does (wifi/lx/brcmfmac/lx_brcmf.c, lx_brcmf_identify()), and gives it here before it asks for any file. What it
 * says (xnu/files/bsd/sys/hakios.bcm4361_cis.h: Murata or SEMCO, and the NVRAM bcmdhd would take) chooses the NVRAM
 * below, and Bluetooth's patch (hakios_bcm4361_module(), for drivers/bluetooth/bcm4361/hakios.bcm4361_bt.c).
 */
static struct bcm4361_module module;
static bool module_read;

void
lx_os_radio_identity(const unsigned char *cis, unsigned long length, unsigned chip, unsigned revision)
{
	const char *tag = revision >= 5 ? "b2" : "b0";
	char bytes[3 * 16 + 1] = "";
	int found = bcm4361_cis_parse(cis, (size_t)length, &module);

	for (unsigned i = 0; i < 16 && i < length; i++) {
		snprintf(bytes + 3 * i, sizeof(bytes) - 3 * i, " %02x", cis[i]);
	}
	say("brcmfmac: 2: the chip's CIS (OTP), its first bytes:%s\n", bytes);
	if (!found) {
		say("brcmfmac: 2: NO MODULE ID IN THE CIS (%s): the NVRAM and Bluetooth's patch are guessed\n",
		    length > 0 && cis[0] != 0x80 ? "it does not begin with the start tag 80" : "no tuple 81");
		return;
	}
	bcm4361_module_files(&module, tag);
	module_read = true;
	say("brcmfmac: 2: chip %x revision %u (%s); the module's ID %02x %02x (%s), board type %d: %s%s%s\n", chip, revision,
	    tag, module.vid[0], module.vid_length > 1 ? module.vid[1] : 0, module.maker[0] ? module.maker : "a maker not known",
	    module.boardtype, module.nvram[0] ? module.nvram : "no NVRAM of the vendor's for it",
	    module.nvram[0] && !module.known ? " (THE MAKER'S ONLY ONE: its ID is not in bcmdhd's table)" : "",
	    module.nvram[0] && module.known ? " (as bcmdhd chooses)" : "");
}

/* "murata" or "semco" once Wi-Fi has read the chip's OTP in this run (brcmfmac=2 and up); NULL before, or without it */
const char *
hakios_bcm4361_module(void)
{
	return module_read && module.maker[0] != 0 ? module.maker : NULL;
}

/*
 * brcmfmac asks for "brcm/brcmfmac4361b2-pcie.bin" and the like (and first for a board's own name of each, which is
 * not there). Each is looked for, in order:
 *   1. under that name in fw/ of the small image (a developer's own, fw-wifi/ of userland/build.sh);
 *   2. under the name Samsung's bcmdhd gives it, in fw/ of the small image (devices/starlte/firmware/wifi/, which
 *      userland/build.sh DEVICE=starlte puts there);
 *   3. under that name in the phone's own VENDOR partition, read at run time (drivers/storage/hakios.ext4.c, with
 *      ufs=2): LineageOS keeps them in /vendor/firmware, Samsung's Android in /vendor/etc/wifi; both are looked in.
 *      wifi_vendor=0 leaves VENDOR alone.
 *
 *   brcmfmac4361<rev>-pcie.bin       bcmdhd_sta.bin_<rev>             (the station firmware; boot-arg wifi_fw=<name>)
 *   brcmfmac4361<rev>-pcie.txt       nvram.txt_..._<rev>              (boot-arg wifi_nvram=<name>; else the module's, from
 *                                                                      the chip's OTP, above; else a guess, logged as one)
 *   brcmfmac4361<rev>-pcie.clm_blob  bcmdhd_clm.blob                  (the regulatory data)
 */
#define WIFI_FILE_MAX   (4u << 20)

static const uint8_t *
radio_file(const char *name, uint64_t *size, const char **from)
{
	static const char *const dirs[] = { "/firmware/", "/etc/wifi/" };
	char partition[24] = "VENDOR", path[96];
	const uint8_t *data = hakios_image_file("fw", name, size, NULL);
	uint32_t enabled = 1;

	if (data != NULL) {
		*from = "fw/ of the small image";
		return data;
	}
	PE_parse_boot_argn("wifi_vendor", &enabled, sizeof(enabled));
	if (enabled == 0) {
		return NULL;
	}
	PE_parse_boot_arg_str("wifi_vendor_part", partition, sizeof(partition));
	for (unsigned d = 0; d < sizeof(dirs) / sizeof(dirs[0]) && data == NULL; d++) {
		snprintf(path, sizeof(path), "%s%s", dirs[d], name);
		if (hakios_partition_file(partition, "/vendor", path, WIFI_FILE_MAX, &data, size) != 0) {
			data = NULL;
		}
	}
	*from = "the phone's VENDOR";
	return data;
}

static const uint8_t *
bcmdhd_wifi_file(const char *last, uint64_t *size, char *used, size_t room, const char **from)
{
	static const char *const nvrams_b2[] = { "nvram.txt_r02a_b2", "nvram.txt_r02b_b2", "nvram.txt_murata_r041_b2", "nvram.txt_b2" };
	static const char *const nvrams_b0[] = { "nvram.txt_b0", "nvram.txt_r01i_b0" };
	char rev[3] = "";
	const char *suffix;
	const uint8_t *data;

	/* only brcmfmac's own names for this chip: brcmfmac4361b2-pcie.bin and so on (a board's own name is not mapped) */
	if (strncmp(last, "brcmfmac4361", 12) != 0 || last[12] == 0 || last[13] == 0 || strncmp(last + 14, "-pcie.", 6) != 0) {
		return NULL;
	}
	rev[0] = last[12];
	rev[1] = last[13];
	suffix = last + 20;
	if (strcmp(suffix, "bin") == 0) {
		snprintf(used, room, "bcmdhd_sta.bin_%s", rev);
		PE_parse_boot_arg_str("wifi_fw", used, (int)room);
		return radio_file(used, size, from);
	}
	if (strcmp(suffix, "clm_blob") == 0) {
		snprintf(used, room, "bcmdhd_clm.blob");
		return radio_file(used, size, from);
	}
	if (strcmp(suffix, "txt") == 0) {
		const char *const *list = strcmp(rev, "b2") == 0 ? nvrams_b2 : nvrams_b0;
		unsigned count = strcmp(rev, "b2") == 0 ? sizeof(nvrams_b2) / sizeof(nvrams_b2[0]) : sizeof(nvrams_b0) / sizeof(nvrams_b0[0]);

		if (PE_parse_boot_arg_str("wifi_nvram", used, (int)room) && used[0] != 0) {
			say("brcmfmac: the NVRAM is %s (boot-arg wifi_nvram)\n", used);
			return radio_file(used, size, from);
		}
		if (module_read && module.nvram[0] != 0) {
			snprintf(used, room, "%s", module.nvram);
			if ((data = radio_file(used, size, from)) != NULL) {
				say("brcmfmac: the NVRAM is %s: the module's (%s, from the chip's OTP)\n", used, module.maker);
				return data;
			}
			say("brcmfmac: the module's NVRAM %s IS NOT THERE: one is guessed\n", used);
		}
		for (unsigned i = 0; i < count; i++) {
			snprintf(used, room, "%s", list[i]);
			if ((data = radio_file(used, size, from)) != NULL) {
				say("brcmfmac: the NVRAM is %s: A GUESS, the first of the S9's there (the chip's OTP did not say which "
				    "module it is); wifi_nvram=<name> chooses another\n", used);
				return data;
			}
		}
	}
	return NULL;
}

__attribute__((weak)) const uint8_t *
hakios_wifi_driver_file(const char *name, uint64_t *size)
{
	const char *last = strrchr(name, '/'), *from = "";
	char used[64] = "";
	const uint8_t *data;

	last = last == NULL ? name : last + 1;
	data = hakios_image_file("fw", last, size, NULL);  /* (hakios.image.c) */
	if (data != NULL) {
		say("brcmfmac: the driver asks for %s: fw/%s of the small image, %llu bytes\n", name, last, *size);
		return data;
	}
	data = bcmdhd_wifi_file(last, size, used, sizeof(used), &from);
	if (data != NULL) {
		say("brcmfmac: the driver asks for %s: %s, from %s, %llu bytes\n", name, used, from, *size);
	} else {
		say("brcmfmac: the driver asks for %s: not there%s%s\n", name, used[0] ? " (nor " : "", used[0] ? used : "");
		if (used[0]) {
			say("brcmfmac: ... in fw/ or the phone's VENDOR)\n");
		}
	}
	return data;
}

/*
 * brcmfmac=6: the phone's own address, which Android keeps in /efs/wifi/.mac.info and bcmdhd sets in the firmware
 * (dhd_custom_cis.c, dhd_set_macaddr_from_file(): "cur_etheraddr"); the firmware's own is its NVRAM's or OTP's. Boot-arg
 * wifi_mac first (as on the POCO), else fw/mac.info of the small image (userland/build.sh puts fw-wifi/mac.info there).
 * The log says where it came from and its first three bytes (the maker's), not the rest.
 */
__attribute__((weak)) bool
hakios_wifi_radio_address(uint8_t *address)
{
	static int said;
	char text[32] = "";
	const uint8_t *file = NULL;
	uint64_t size = 0;
	const char *from;
	bool good;

	if (brcmfmac_steps < 6) {
		return false;
	}
	if (PE_parse_boot_arg_str("wifi_mac", text, sizeof(text)) && text[0] != 0) {
		from = "boot-arg wifi_mac";
		good = hakios_macaddr_parse(text, strlen(text), address) != 0;
	} else if ((file = hakios_image_file("fw", "mac.info", &size, NULL)) != NULL) {
		from = "fw/mac.info";
		good = hakios_macaddr_parse((const char *)file, size > 64 ? 64 : (size_t)size, address) != 0;
	} else {
		if (said++ == 0) {
			say("brcmfmac: 6: no address of the phone's (wifi_mac, fw/mac.info: the phone's /efs/wifi/.mac.info): the "
			    "firmware's own is used\n");
		}
		return false;
	}
	if (said++ == 0) {
		if (good) {
			say("brcmfmac: 6: the phone's address, from %s: %02x:%02x:%02x:..:..:..\n", from, address[0], address[1],
			    address[2]);
		} else {
			say("brcmfmac: 6: %s IS NOT AN ADDRESS (six bytes in hexadecimal with colons, not all zeroes, not a group's): "
			    "the firmware's own is used\n", from);
		}
	}
	return good;
}
