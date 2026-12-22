/*
 * What a phone's own driver gives the shared half of the Wi-Fi (hakios.lx.c: the kernel's side of the Linux driver's object;
 * brcmfmac/hakios.brcmfmac.c: its PCIe device, its start and its end) when its radio is not on the Galaxy S9's root complex.
 * One phone, one radio: one of these, set once and before anything of the Linux driver runs, never changed after that.
 *
 * While it is NULL, the default, every question goes where it always went (hakios.exynos_pcie.c, hakios.bcm4361.c, or the
 * WCN6750's hakios.wifi.c), and nothing in either file is any different. The first to set it is the Pixel 10
 * (lga/hakios.lga_wifi.c).
 */
#ifndef _HAKIOS_RADIO_PORT_H_
#define _HAKIOS_RADIO_PORT_H_

#include <stdbool.h>
#include <stdint.h>

struct hakios_radio_port {
	const char *what;                                       /* the chip, for the log */
	bool to_ios;                                            /* en0 is made on it; false: a run of the driver alone */
	bool coherent;                                          /* its reads and writes look in the processors' caches */
	/* a boot-arg of the Linux driver's that this phone answers itself; false: the boot-arg of that name */
	bool (*option)(const char *name, uint32_t *value);
	/* a file by the name Linux has for it, in place and for good; NULL: there is none */
	const uint8_t *(*file)(const char *name, uint64_t *size);
	bool (*address)(uint8_t *address);                      /* the phone's own address for it; false: the firmware's own */
	/* the PCIe device: false and nothing written until it is there with its memory decoding */
	bool (*device)(unsigned *vendor, unsigned *device);
	uint32_t (*config_read)(uint32_t offset);
	void (*config_write)(uint32_t offset, uint32_t value);
	bool (*bar)(unsigned bar, uint64_t *address, uint64_t *size);
	void (*say_dma)(const char *when);                      /* what stands between it and memory, said */
	void (*off)(void);                                      /* no more reads or writes of memory, then without power */
};

/* set: the log's lines, kept or said, have no hardware address in them (hakios.mac_scrub.h) */
extern const struct hakios_radio_port *hakios_radio_port;

/*
 * hakios.brcmfmac.c: the Linux driver begun and taken `steps` far (brcmfmac='s steps, 1 to 8) on the radio that is there: 0,
 * or an errno. It returns before it is done from step 2 on; hakios_wifi_stop() (sys/hakios.input.h) is the end of it.
 */
int hakios_brcmfmac_run(uint32_t steps);

#endif /* _HAKIOS_RADIO_PORT_H_ */
