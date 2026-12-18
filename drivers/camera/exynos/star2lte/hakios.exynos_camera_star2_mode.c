#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_star2_mode.c: what the sensors' setfiles made at build time are used for, the one file that
 * includes them: the paths' table (front, rear, tele: CSIS, D-PHY, WDMA, lanes, mode, bus, address; paths_init), the
 * rear's and the telephoto's modes loaded (rear_table, rear_mode_load, tele_mode_load). One file of the Galaxy S9+'s
 * camera driver (original port by Anan Jaser): hakios.exynos_camera_star2.c says what the driver does,
 * hakios.exynos_camera_star2_internal.h what each file owns.
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/hakios.exynos_hsi2c.h>
#include <sys/hakios.input.h>
#include <kern/locks.h>
#include <miscfs/devfs/devfs.h>
#include <sys/conf.h>
#include <sys/hakios.camera.h>
#include <sys/hakios.exynos9810_mem.h>
#include <sys/hakios.physmap.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <vm/vm_kern.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.xnu.h>
#include <sys/sysctl.h>
#ifdef HAKIOS_DEVICE_IS_STAR2LTE

/* the two sensors' tables, made at build time for this phone only (tools/mk-star2-setfiles.sh): not asked of any other build */
#include "hakios.s5k2l3_setfiles.h"
#include "hakios.s5k3m3_setfiles.h"
#include "hakios.dev_strict.h"
#include "hakios.exynos_gpio.h"
#include "hakios.exynos_camera_hw.h"
#include "hakios.exynos_camera_math.h"

#include "hakios.exynos_camera_star2_internal.h"

#define PMU_DPHY_ISO_CSIS1      EXYNOS_CAM_PMU_DPHY_ISO_CSIS1          /* bit 0: 1 the isolation bypassed (CSIS1 and CSIS3's M0S4S2) */

#define CSIS1_PA                EXYNOS_CSIS1_PA

#define CSIS1_PHY_PA            EXYNOS_CSIS1_PHY_PA
#define SETTLE_719              36              /* fimc-is-hw-settle-10nm-lpp.h at 720 */

#define CSIS1_WDMA_PA           EXYNOS_CSIS1_WDMA_PA    /* VC0's; the DMA common of CSIS1 at +0x400 */

/*
 * Star2's rear camera, from Apollo (exynos9810-star2lte_*.dts: fimc_is_sensor@16230000 -- CSIS0, its D-PHY's registers at
 * 0x16160000, VC0's WDMA at 0x162B0000 -- and dphy_m4s4_csis0: isolation PMU 0x70C, shared with phy_m4s4top_dsi0, the
 * display's; reset bit 0 of 0x16210500; fimc-is-hw-csi-v5_1.h's CSI_ID_A PHY registers, the CSIS1 ones + 0x1400), the
 * module file (fimc-is-device-module-2l3.c: mode 14, 2016 x 1512 at 30, four lanes at 1352 Mb/s, CSI_MODE_VC_ONLY,
 * PD_NONE) and fimc-is-cis-2l3.c/.h (GR_BG, the integration margin 0x30; the line is 0x338 clocks of 1011.1 MHz, 815 ns).
 * The settle, 66, is fimc-is-hw-settle-10nm-lpp.h's at 1350-1360 Mb/s.
 */
#define REAR_CSIS_PA            0x16230000ULL
#define REAR_PHY_PA             0x16160000ULL
#define REAR_WDMA_PA            0x162B0000ULL
#define REAR_ISO                0x70C
#define REAR_SETTLE             66
#define REAR_LINE_NS            815
#define REAR_MARGIN             0x30
/*
 * Star2's telephoto, from Apollo: fimc_is_sensor@16250000 (CSIS2; its D-PHY's registers at 0x16170000, VC0's WDMA at
 * 0x162D0000, its DMA common at 0x162D0400), dphy_m4s4_csis2 (isolation PMU 0x710, reset bit 1 of 0x16210500), the
 * settle of 1196 Mb/s (59), SENSOR_3M3_COARSE_INTEGRATION_TIME_MAX_MARGIN 0x1C
 */
#define TELE_CSIS_PA            0x16250000ULL
#define TELE_PHY_PA             0x16170000ULL
#define TELE_WDMA_PA            0x162D0000ULL
#define TELE_ISO                0x710
#define TELE_SETTLE             59
#define TELE_MARGIN             0x1C

#define REAR_BURST_WORDS        64              /* a burst's words in one message at most */

void
paths_init(void)
{
	paths[FRONT] = (struct cam_path){
		.name = "the front camera (S5K3H1 on CSIS1)", .sensor = 2, .bus = &sensor_bus, .addr = &sensor_addr,
		.csis_pa = CSIS1_PA, .phy_pa = CSIS1_PHY_PA, .wdma_pa = CSIS1_WDMA_PA, .phy_size = 0x3000, .phy_off = 0,
		.iso_off = PMU_DPHY_ISO_CSIS1, .reset_bit = 2, .iso_shared = false, .bias = false,
		.lanes = 2, .settle = SETTLE_719, .interleave = 3, .w = 1632, .h = 1224, .slot_bytes = BUF_BYTES,
		.mode_lines = 0x04F2, .margin = 4, .line_ns = 26283, .bayer = 1, .turn = true, .exp = 1000, .gain = 0x40,
	};
	paths[REAR] = (struct cam_path){
		.name = "the rear camera (S5K2L3 on CSIS0)", .sensor = 1, .bus = &rear_bus, .addr = &rear_addr,
		.csis_pa = REAR_CSIS_PA, .phy_pa = REAR_PHY_PA, .wdma_pa = REAR_WDMA_PA, .phy_size = 0x4000, .phy_off = 0x1400,
		.iso_off = REAR_ISO, .reset_bit = 0, .iso_shared = true, .bias = true,
		.lanes = 4, .settle = REAR_SETTLE, .interleave = 0, .w = 2016, .h = 1512, .slot_bytes = 6u << 20,
		.mode_lines = S2L3_MODE_LINES, .margin = REAR_MARGIN, .line_ns = REAR_LINE_NS, .bayer = 1, .turn = false,
		.exp = 30000, .gain = 0x80,     /* (indoors the auto-exposure settled at 40656 lines and ~13x: start nearer) */
	};
	/* (the telephoto: see the head of this file; slot as the rear's, 2016 x 1512 x 2 bytes in 6 MB) */
	paths[TELE] = (struct cam_path){
		.name = "the telephoto camera (S5K3M3 on CSIS2)", .sensor = TELE_SENSOR, .bus = &tele_bus, .addr = &tele_addr,
		.csis_pa = TELE_CSIS_PA, .phy_pa = TELE_PHY_PA, .wdma_pa = TELE_WDMA_PA, .phy_size = 0x4000, .phy_off = 0x1400,
		.iso_off = TELE_ISO, .reset_bit = 1, .iso_shared = false, .bias = false,
		/* CSI_MODE_VC_ONLY is 2: VC0 carries pixels and VC1 carries the PDAF tail. */
		.lanes = 4, .settle = TELE_SETTLE, .interleave = 2, .w = 2016, .h = 1512, .slot_bytes = 6u << 20,
		.mode_lines = S3M3_MODE_LINES, .margin = TELE_MARGIN, .line_ns = S3M3_MODE_LINE_NS, .bayer = 1, .turn = false,
		.exp = 1000, .gain = 0x80,
	};
}

/* one of the setfile's tables; a burst's words in messages of REAR_BURST_WORDS at most (the port increments itself) */
bool
rear_table(const struct s2l3_reg *t, uint32_t n, const char *what)
{
	uint8_t buf[2 + 2 * REAR_BURST_WORDS];
	uint32_t i = 0, messages = 0, words = 0, error;
	uint64_t start = mach_absolute_time();
	const char *who = cur == &paths[TELE] ? "tele" : "rear";     /* (the telephoto's tables come through here too) */

	delay_for_interval(3, NSEC_PER_MSEC);           /* sensor_cis_set_registers' 3 ms */
	while (i < n) {
		if (t[i].op == S2L3_BURST) {
			uint16_t port = t[i].addr;
			uint32_t k = 0;

			buf[0] = (uint8_t)(port >> 8);
			buf[1] = (uint8_t)port;
			while (i < n && t[i].op == S2L3_BURST && t[i].addr == port && k < REAR_BURST_WORDS) {
				buf[2 + 2 * k] = (uint8_t)(t[i].value >> 8);
				buf[3 + 2 * k] = (uint8_t)t[i].value;
				k++;
				i++;
			}
			error = hakios_hsi2c_message(cur->bus, *cur->addr, false, buf, 2 + 2 * k, true);
			if (error != 0) {
				say("exynos_camera: %s: %s: a burst of %u words to %#06x not taken at entry %u (%#x)\n", who, what, k, port,
				    i - k, error);
				sensor_broken = true;
				return false;
			}
			messages++;
			words += k;
			continue;
		}
		if (t[i].op == S2L3_DELAY) {
			delay_for_interval(t[i].value, NSEC_PER_USEC);
		} else if (!sensor_put(t[i].addr, t[i].value, t[i].op == S2L3_W8 ? 1 : 2)) {
			say("exynos_camera: %s: %s: entry %u of %u not taken\n", who, what, i, n);
			return false;
		} else {
			messages++;
		}
		i++;
	}
	say("exynos_camera: %s: %s: %u entries, %u messages (%u burst words) in %llu ms\n", who, what, n, messages, words,
	    absolutetime_ms(mach_absolute_time() - start));
	return true;
}

/* the setfile of the sensor's revision, then the exposure; false if the sensor did not take them */
bool
rear_mode_load(void)
{
	const struct s2l3_reg *tnp, *global, *mode;
	uint32_t ntnp, nglobal, nmode, exp = cur->exp;
	char set;

	switch (rear_rev) {
	case 0xA2: case 0xA3: case 0xA4:
		set = 'A';
		tnp = s2l3_a_reset_tnp; ntnp = sizeof(s2l3_a_reset_tnp) / sizeof(s2l3_a_reset_tnp[0]);
		global = s2l3_a_global; nglobal = sizeof(s2l3_a_global) / sizeof(s2l3_a_global[0]);
		mode = s2l3_a_mode_2016x1512_30; nmode = sizeof(s2l3_a_mode_2016x1512_30) / sizeof(s2l3_a_mode_2016x1512_30[0]);
		break;
	case 0xA5:
		set = 'B';
		tnp = s2l3_b_reset_tnp; ntnp = sizeof(s2l3_b_reset_tnp) / sizeof(s2l3_b_reset_tnp[0]);
		global = s2l3_b_global; nglobal = sizeof(s2l3_b_global) / sizeof(s2l3_b_global[0]);
		mode = s2l3_b_mode_2016x1512_30; nmode = sizeof(s2l3_b_mode_2016x1512_30) / sizeof(s2l3_b_mode_2016x1512_30[0]);
		break;
	default:
		say("exynos_camera: rear: revision %#x: Apollo has no setfile for it (0xA2-0xA4 A, 0xA5 B): no stream\n", rear_rev);
		return false;
	}
	exp = exp < 2 ? 2 : (exp > MODE_LINES - MODE_MARGIN ? MODE_LINES - MODE_MARGIN : exp);
	say("exynos_camera: rear: the mode: setfile %c's Reset_TnP, Global and 2016 x 1512 at 30 (mode 14); exposure %u "
	    "lines of %u ns, gain %#x\n", set, exp, cur->line_ns, cur->gain);
	if (!rear_table(tnp, ntnp, "Reset_TnP") || !rear_table(global, nglobal, "Global") ||
	    !rear_table(mode, nmode, "2016 x 1512 at 30")) {
		return false;
	}
	if (!sensor_put(0x0702, 0x0000, 2) || !sensor_put(0x021E, 0x0000, 2)) {       /* no CIT shifter; no WDR */
		return false;
	}
	if (rear_tp != 0) {
		/* MIPI CCS test_pattern_mode (0x0600): 1 solid colour, 2 colour bars, ... -- the link checked without the optics */
		say("exynos_camera: rear: cam_s9_rear_tp=%u: the sensor's test pattern (0x0600) instead of the picture\n", rear_tp);
		if (!sensor_put(0x0600, (uint16_t)rear_tp, 2)) {
			return false;
		}
	}
	gains_read();
	if (!exposure_put(exp, cur->gain, 0x100)) {
		return false;
	}
	say("exynos_camera: rear: read back: output %u x %u, frame %#x lines of %#x clocks, exposure %u, gain %#x, digital %#x\n",
	    sensor_get16(0x034C), sensor_get16(0x034E), sensor_get16(0x0340), sensor_get16(0x0342), sensor_get16(0x0202),
	    sensor_get16(0x0204), sensor_get16(0x020E));
	return true;
}

/* Global, then mode 4's table, then the exposure; false if the sensor did not take them */
bool
tele_mode_load(void)
{
	uint32_t exp = cur->exp;

	exp = exp < 2 ? 2 : (exp > MODE_LINES - MODE_MARGIN ? MODE_LINES - MODE_MARGIN : exp);
	say("exynos_camera: tele: the mode: setfile A's Global and 2016 x 1512 at 30 (mode 4, %u Mb/s a lane, settle %u); "
	    "exposure %u lines of %u ns, gain %#x\n", S3M3_MODE_MIPI_MBPS, cur->settle, exp, cur->line_ns, cur->gain);
	if (!rear_table(s3m3_global, sizeof(s3m3_global) / sizeof(s3m3_global[0]), "Global") ||
	    !rear_table(s3m3_mode_2016x1512_30, sizeof(s3m3_mode_2016x1512_30) / sizeof(s3m3_mode_2016x1512_30[0]),
	    "2016 x 1512 at 30")) {
		return false;
	}
	/* sensor_3m3_cis_mode_change, CAMERA_REAR2: not the live focus's 24 frames a second, so no dual sync */
	if (!sensor_put(0x30DA, 0x0016, 2) || !sensor_put(0x30DC, 0x0016, 2)) {
		return false;
	}
	if (tele_tp != 0) {
		say("exynos_camera: tele: cam_s9_tele_tp=%u: the sensor's test pattern (0x0600) instead of the picture\n", tele_tp);
		if (!sensor_put(0x0600, (uint16_t)tele_tp, 2)) {
			return false;
		}
	}
	gains_read();
	if (!exposure_put(exp, cur->gain, 0x100)) {
		return false;
	}
	say("exynos_camera: tele: read back: output %u x %u, frame %#x lines of %#x clocks, exposure %u, gain %#x, digital %#x\n",
	    sensor_get16(0x034C), sensor_get16(0x034E), sensor_get16(0x0340), sensor_get16(0x0342), sensor_get16(0x0202),
	    sensor_get16(0x0204), sensor_get16(0x020E));
	return true;
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
