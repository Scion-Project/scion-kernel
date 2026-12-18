#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_side.c: the front and rear cameras' numbers (CSIS, D-PHY, WDMA, lanes, mode, bus, address) and
 * side_set(), which puts one camera's in. One file of the Galaxy S9's camera driver: hakios.exynos_camera.c says what
 * the driver does, hakios.exynos_camera_internal.h what each file owns.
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
#include <sys/fcntl.h>
#include <sys/sysctl.h>
#include <sys/vnode.h>
#include <kern/kalloc.h>
#include <vm/vm_kern.h>
#include <sys/hakios.exynos_soc.h>
#include <sys/hakios.xnu.h>
#include "hakios.dev_strict.h"
#include "hakios.exynos_camera_switch.h"
#include "hakios.exynos_gpio.h"
#include "hakios.exynos_camera_hw.h"
#include "hakios.exynos_camera_math.h"
#ifndef HAKIOS_DEVICE_IS_STAR2LTE

#include "hakios.exynos_camera_internal.h"
void hakios_ak737x_side(bool rear);

#define HW_FORMAT_RAW10         0x2B
#define HW_FORMAT_EMBEDDED      0x12
#define HW_FORMAT_UNKNOWN       0x3F

/*
 * The rear camera's way in (cam_rear=1), in place of the front's: CSIS0 (fimc_is_sensor@16230000), its D-PHY (the slave
 * half of the M4S4 "top" PHY at 0x16160000, whose master half is the display's DSI: its isolation word, PMU 0x70C, is
 * found bypassed while the panel runs and is then left alone; its reset is bit 0 of SYSREG_ISPPRE's 0x500), VC0's WDMA at
 * 0x162B0000 (its DMA common at +0x400), whose input mux, SYSREG_ISPPRE's ISPPRE_SC_CON2 (0x40C), is set to 1, the CSIS
 * itself (the test pattern did not reach this WDMA with the 0 the boot leaves there). The S5K2L3's mode: 2016 x 1512 RAW10 at 30 frames a second on four lanes at
 * 1352 Mb/s (module-2l3's mode 14, "2016x1512_30fps_mode2": no phase-detection channel), CSI_MODE_VC_ONLY, the settle
 * 66 (fimc-is-hw-settle-10nm-lpp.h at 1350). Its frame is 0x9F00 lines of 0x338 clocks of 1011.1 MHz: a line is 815 ns,
 * the margin 0x30 lines (SENSOR_2L3_COARSE_INTEGRATION_TIME_MAX_MARGIN). A frame is 2016 x 1512 x 2 = 6096384 bytes as
 * the WDMA writes it: the ring's four slots and the still take 30.5 MB of the camera's 32, so camshot's picture is at
 * most 1008 x 756 (N from 2). The sensor has no grouped parameter hold in Android's driver (USE_GROUP_PARAM_HOLD 0).
 * read() gives the frame as the sensor does: which way up iOS wants it is not known yet.
 */
void
rear_side(void)
{
	static const uint32_t format[4] = { HW_FORMAT_RAW10, HW_FORMAT_UNKNOWN, HW_FORMAT_UNKNOWN, HW_FORMAT_UNKNOWN };
	static const uint32_t vc[4] = { 0, 0, 2, 3 };

	csis_pa = 0x16230000UL;
	phy_pa = 0x16160000UL;
	phy_bytes = 0x4000;
	wdma_pa = 0x162B0000UL;
	iso_off = 0x070C;
	dphy_reset_bit = 1u << 0;
	dphy_base = 0x1400;
	dphy_bias = true;
	dma_mux_off = 0x040C;
	cam_lanes = 4;
	cam_settle = 66;
	cam_interleave = 2;
	for (uint32_t ch = 0; ch < 4; ch++) {
		ch_format[ch] = format[ch];
		ch_vc[ch] = vc[ch];
	}
	frame_w = 2016;
	frame_h = 1512;
	slot_bytes = 0x5D1000;
	mode_lines = 0x9F00;
	mode_margin = 0x30;
	line_ns = 815;
	sensor_hold = false;
	/*
	 * Turned half a turn as well: with 0x0101 = 3 (mirrored and flipped, as Android has it) the rear picture reaches iOS's
	 * preview upside down, as the front one did before it was turned (the owner, phone 1, 28 November 2026: "camera looks
	 * good, still upside down"). cam_s9_rear_turn=0 gives the frames as the sensor sends them.
	 */
	frame_xform = cam_rear_xform <= 3 ? cam_rear_xform : (cam_rear_turn != 0 ? 3 : 0);
	csis_name = "CSIS0";
	cam_name = "the rear camera";
	asked_sensor = 1;
	cam_exp = 12000;
	/*
	 * CLKCMU_ISPPRE_BUS undivided, 466 MHz, Android's own: the sensor sends its lines at 4 x 1352 Mb/s, 540 million
	 * pixels a second, and the CSIS takes two a clock. At the front camera's 233 MHz CSIS0 overflowed and the WDMA's
	 * FIFO filled in every frame (the phone, 12 November); at 466 MHz there was not one error. cam_s9_ispdiv says other
	 */
	cam_ispdiv = 0;
}

/*
 * The switch: the front camera's way in, as the declarations above have it before rear_side() (the S5K3H1 on CSIS1:
 * its D-PHY M0S4S2, VC0's WDMA at 0x162C0000 with the input mux the boot leaves, two lanes at 719 Mb/s, 1632 x 1224)
 */
static void
front_side(void)
{
	static const uint32_t format[4] = { HW_FORMAT_RAW10, HW_FORMAT_UNKNOWN, HW_FORMAT_EMBEDDED, HW_FORMAT_UNKNOWN };
	static const uint32_t vc[4] = { 0, 1, 0, 3 };

	csis_pa = EXYNOS_CSIS1_PA;
	phy_pa = EXYNOS_CSIS1_PHY_PA;
	phy_bytes = 0x3000;
	wdma_pa = EXYNOS_CSIS1_WDMA_PA;
	iso_off = EXYNOS_CAM_PMU_DPHY_ISO_CSIS1;
	dphy_reset_bit = 1u << 2;
	dphy_base = 0;
	dphy_bias = false;
	dma_mux_off = 0;
	cam_lanes = 2;
	cam_settle = 36;
	cam_interleave = 3;
	for (uint32_t ch = 0; ch < 4; ch++) {
		ch_format[ch] = format[ch];
		ch_vc[ch] = vc[ch];
	}
	frame_w = 1632;
	frame_h = 1224;
	slot_bytes = 4u << 20;
	mode_lines = 0x04F2;
	mode_margin = 4;
	line_ns = 26283;
	sensor_hold = true;
	frame_xform = cam_front_xform & 3;
	csis_name = "CSIS1";
	cam_name = "the front camera";
}

/*
 * The switch: what is each camera's and is kept across a change (index 1 the rear camera): its first exposure, the ISPPRE
 * bus's divider, its sensor's bus and address (the front's may be the scan's), its blocks once mapped
 */
uint32_t side_exp[2] = { 1000, 12000 }, side_ispdiv[2] = { 1, 0 };
struct hakios_hsi2c *side_bus[2];
uint8_t side_addr[2], side_addr_given[2];
static vm_offset_t side_csis[2], side_dphy[2], side_wdma[2];

/* the switch's step 5: the other camera's numbers in. Only between two streams: nothing powered, no reader holding a slot */
void
side_set(bool rear)
{
	uint32_t from = cam_rear ? 1 : 0, to = rear ? 1 : 0;

	side_addr[from] = sensor_addr;
	side_addr_given[from] = sensor_addr_given;
	side_csis[from] = csis;
	side_dphy[from] = dphy;
	side_wdma[from] = wdma;
	if (rear) {
		rear_side();
	} else {
		front_side();
	}
	cam_exp = side_exp[to];
	cam_ispdiv = side_ispdiv[to];
	sbus = side_bus[to];
	sensor_addr = side_addr[to];
	sensor_addr_given = side_addr_given[to];
	csis = side_csis[to];           /* (0 the first time: isp_up() maps it) */
	dphy = side_dphy[to];
	wdma = side_wdma[to];
	cam_rear = to;
	hakios_ak737x_side(rear);       /* the lens of that camera (cam_af): both are asleep between two streams */
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
