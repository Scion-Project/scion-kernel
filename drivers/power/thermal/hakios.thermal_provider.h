/* SPDX-License-Identifier: MIT-0 */
/*
 * The SoC's temperature, whichever phone: the driver that reads a phone's sensors registers here
 * (hakios_thermal_register()), and drivers/power/thermal/hakios.thermal_provider.c publishes what it reads under the one set of
 * names, kern.hakios.thermal_max_mc, thermal_hottest, thermal_sensors and thermal_reads, and hands the hottest to other
 * drivers (hakios_thermal_max_mc()). The POCO's Qualcomm TSENS (hakios.thermal.c, thermal=1), the Galaxy S9's
 * Exynos TMU (hakios.exynos_tmu.c, tmu=2) and the Pixel 10's CPM (lga/hakios.lga_thermal.c, lga_thermal=2) register; the first
 * to register keeps the names.
 *
 * A driver that also has a thermal pressure for iOS gives it here, with a table to read: they become kern.hakios.thermal_running,
 * thermal_pressure and thermal, the three names userland/src/thermald.c asks for. Without them thermal_running is 0 and thermald
 * ends at once, as it does in a kernel without the names.
 */
#ifndef _HAKIOS_THERMAL_PROVIDER_H_
#define _HAKIOS_THERMAL_PROVIDER_H_

#include <stdbool.h>

#define HAKIOS_THERMAL_NOT_READ_MC      (-273000)

/* What a driver publishes: its own variables, read each time a name is asked for. */
struct hakios_thermal_provider {
	const char *    name;           /* the driver: "thermal", "exynos_tmu" */
	const int *     max_mc;         /* the hottest valid sensor, millidegrees; HAKIOS_THERMAL_NOT_READ_MC: none read */
	const char *    hottest;        /* that sensor's name */
	const char *    sensors;        /* every sensor and its temperature */
	const int *     reads;          /* how many times the sensors were read */
	const int *     pressure;       /* or NULL: iOS's thermal pressure (OSThermalNotification.h): 0 nominal to 3 trapping */
	const char *    table;          /* with pressure, or NULL: what `thermald show` prints */
};

/* Once, at the driver's start: 0, EBUSY when another driver registered first, EINVAL for a provider missing a field. */
int hakios_thermal_register(const struct hakios_thermal_provider *provider);

/* The provider registered, or NULL. */
const char *hakios_thermal_provider_name(void);

/* For other drivers (a GPU or modem that wants to back off): the hottest temperature, in millidegrees; -273000: not read. */
int hakios_thermal_max_mc(void);

/* ... for one that acts on it many times a second (the Pixel 10's CPU speeds): that temperature, the pressure, and a count that
 * moves with each new reading. False, and nothing set, until a driver has registered that gives a pressure */
bool hakios_thermal_state(int *max_mc, int *pressure, int *reads);

#endif /* _HAKIOS_THERMAL_PROVIDER_H_ */
