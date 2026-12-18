/*
 * SPDX-License-Identifier: MIT-0
 * gnss_bringup.c: see gnss_bringup.h.
 */
#include "gnss_bringup.h"

#include <dirent.h>
#include <stdio.h>
#include <string.h>

int
gb_find_esw(const char *dir, struct gb_esw *e)
{
	DIR *d = opendir(dir);
	struct dirent *de;

	memset(e, 0, sizeof(*e));
	if (d == NULL) return -1;
	while ((de = readdir(d)) != NULL) {
		unsigned idx, addr;
		char tail[8];

		if (sscanf(de->d_name, "gnss-esw-%u-%x.%7s", &idx, &addr, tail) != 3 || strcmp(tail, "bin") != 0) continue;
		if (idx >= GB_MAX_PIECES) continue;
		snprintf(e->paths[idx], sizeof(e->paths[idx]), "%s/%s", dir, de->d_name);
		e->seg[idx] = (struct gc_segment){ e->paths[idx], addr };
		if ((int)idx + 1 > e->n) e->n = (int)idx + 1;
	}
	closedir(d);
	for (int i = 0; i < e->n; i++)
		if (e->seg[i].path == NULL) return -1;
	return e->n > 0 ? e->n : -1;
}

const char *
gb_power_on(const struct gb_esw *e)
{
	static const uint8_t pin_mux[2] = { 17, 1 }, pvt_on[1] = { 1 };
	static const unsigned facilities[] = { 0x0e, 0x16, 0x4f, 0x97 };

	if (gc_ar_table_cut() < 0) return "AR table cut";
	if (gc_rpc(0x34, pin_mux, sizeof(pin_mux)) != 0) return "LNA pin mux";
	if (gc_pvt("enable_log_to_host_LOG_INFO_Overwrite") != 0) return "hub log to host";
	for (unsigned i = 0; i < sizeof(facilities) / sizeof(facilities[0]); i++) {
		if (gc_log_facility(facilities[i]) != 0) return "log facility";
		gc_poll(2);                                      /* a few, 2 s apart (docs/gnss.md) */
	}
	if (gc_rpc(0x1c, pvt_on, sizeof(pvt_on)) != 0) return "GnssPvtDataStart";
	if (gc_esw_load(e->seg, e->n) != 0) return "ESW load";
	if (gc_engine_on() != 0) return "engine ON";
	return NULL;
}

int
gb_search_start(bool gps_only)
{
	uint32_t flags = gps_only ? GB_GPS_ONLY : GB_MULTI_CONSTELLATION;
	/* [u16 0][u32 flags][u16 0: no other options][u16 0] */
	uint8_t config[10] = { 0, 0, flags & 0xff, flags >> 8 & 0xff, flags >> 16 & 0xff, flags >> 24 & 0xff, 0, 0, 0, 0 };

	if (gc_pvt("disable_indoor") != 0) return -1;
	gc_poll(1);
	if (gc_pvt("gnss_start") != 0) return -1;
	gc_poll(3);                                      /* the MicroNav starts ("HybridMode BatchMeasAndPvt") */
	return gc_meif(0x8183, config, sizeof(config));
}

int
gb_search_stop(void)
{
	return gc_pvt("gnss_stop");
}
