#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_star2_link.c: the CSIS link and its D-PHY per path: isolation (shared with the display) and
 * reset, the settle, the link set up and stopped, the test pattern's frame. One file of the Galaxy S9+'s camera driver
 * (original port by Anan Jaser): hakios.exynos_camera_star2.c says what the driver does,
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
#include "hakios.dev_strict.h"
#include "hakios.exynos_gpio.h"
#include "hakios.exynos_camera_hw.h"
#include "hakios.exynos_camera_math.h"

#include "hakios.exynos_camera_star2_internal.h"

#define ISO_BYPASS              1u
#define CSIS_CLK_CTRL           0x008           /* CLKGATE_TRAIL [31:16], CLKGATE_EN [7:4] (reset 0xF), read only here */
#define CSIS_INT_MSK0           0x010
#define CSIS_INT_MSK1           0x018
#define CSIS_ISP_CONFIG(n)      (0x040 + 0x10 * (n))
#define CSIS_ISP_RESOL(n)       (0x044 + 0x10 * (n))
#define CMN_SW_RESET            (1u << 1)
#define CMN_LANES_SHIFT         8               /* [9:8] the lanes less one */
#define CMN_INTERLEAVE_SHIFT    10              /* [11:10]: 3 CSI_MODE_VC_DT */
#define PHY_ENABLE_DAT_SHIFT    1               /* [4:1] */
#define CSIS_IRQ_MASK0          0x011FFF1Fu     /* the BSP's default masks */
#define CSIS_IRQ_MASK1          0x0000FFF0u
#define DPHY_ACTRL_SC_06        0x1018
#define DPHY_DCTRL_SC_02        0x1084
#define DPHY_LANE(n)            (0x400u * (n))
#define DPHY_ACTRL_SD_08        0x143C          /* [6:5] SKEW_DLYSEL */
#define DPHY_DCTRL_SD_05        0x14AC          /* bit 2 HS_MODE_SEL */
#define DPHY_DCTRL_SD_06        0x14B0          /* [7:0] HSSETTLECTL */
#define DPHY_DCTRL_SD_13        0x14E0          /* bit 0 SKEWCAL_EN */
#define DMA_RESOL               0x040
#define DMA_PACK12              (1u << 3)
#define VCMN_DATA_CTRL          0x00
#define VCMN_OTF_FORMAT         0x1C
#define CDMA_CLK_CTRL           0x14            /* COMMON_DMA_CLK_CTRL: bit 0 CLKGATE_OFF, read only here */
#define TP_CTRL                 0x24
#define TP_RESOL                0x28
#define TP_DUAL                 (1u << 30)
#define TP_VBLANK               100000u         /* clocks: a short pause before the frame, whatever the clock is */

#define HW_FORMAT_RAW10         0x2B
#define HW_FORMAT_EMBEDDED      0x12
#define HW_FORMAT_UNKNOWN       0x3F

void
link_stop(void)
{
	if (!link_on || !domain_up) {
		return;
	}
	wr(csis, CSIS_PHY_CMN_CTRL, rd(csis, CSIS_PHY_CMN_CTRL) & ~(PHY_ENABLE_CLK | (0xfu << PHY_ENABLE_DAT_SHIFT)));
	wr(csis, CSIS_CMN_CTRL, (rd(csis, CSIS_CMN_CTRL) & ~CMN_CSI_EN) | CMN_QCHANNEL_EN);
	wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) | CMN_SW_RESET);
	(void)wait_for(csis, CSIS_CMN_CTRL, CMN_SW_RESET, 0, 100, false);
	wr(csis, CSIS_INT_MSK0, 0);
	wr(csis, CSIS_INT_MSK1, 0);
	link_on = false;
}

/* the PHY's reset held and its isolation back as found */
void
phy_off(void)
{
	if (!phy_mine) {
		return;
	}
	if (domain_up && (dphy_reset_found & (1u << cur->reset_bit)) == 0) {
		wr(sysreg_isppre, DPHY_RESET, rd(sysreg_isppre, DPHY_RESET) & ~(1u << cur->reset_bit));
	}
	/* (an isolation shared with the display's DSI is the display's: never set back here) */
	if ((iso_found & ISO_BYPASS) == 0 && !cur->iso_shared) {
		wr(pmu, cur->iso_off, rd(pmu, cur->iso_off) & ~ISO_BYPASS);
	}
	phy_mine = false;
}

/* the D-PHY's isolation off and its reset released (exynos_mipi_phy_power_on) */
void
phy_on(void)
{
	say("exynos_camera: 4: the D-PHY of %s: isolation bypass, PMU %#x %#x |= 1%s; reset bit %u of 0x16210500 (%#x) cleared, "
	    "then set\n", cur->name, cur->iso_off, iso_found, cur->iso_shared ? " (shared with the display's DSI: set already "
	    "if the panel is lit, never cleared)" : "", cur->reset_bit, rd(sysreg_isppre, DPHY_RESET));
	phy_mine = true;
	if ((rd(pmu, cur->iso_off) & ISO_BYPASS) == 0) {
		wr(pmu, cur->iso_off, rd(pmu, cur->iso_off) | ISO_BYPASS);
	}
	wr(sysreg_isppre, DPHY_RESET, rd(sysreg_isppre, DPHY_RESET) & ~(1u << cur->reset_bit));
	wr(sysreg_isppre, DPHY_RESET, rd(sysreg_isppre, DPHY_RESET) | (1u << cur->reset_bit));
	say("exynos_camera: 4: the D-PHY: isolation %#x, resets %#x\n", rd(pmu, cur->iso_off), rd(sysreg_isppre, DPHY_RESET));
}

/* CSIS1 reset and set up for the mode (csi_hw_reset, csi_hw_s_lane, _s_control, _s_config, _s_config_dma(_cmn)) */
bool
link_setup(void)
{
	uint32_t v;

	wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) | CMN_SW_RESET);
	if (!wait_for(csis, CSIS_CMN_CTRL, CMN_SW_RESET, 0, 100, false)) {
		say("exynos_camera: CSIS1's reset does not finish (CMN_CTRL %#x)\n", rd(csis, CSIS_CMN_CTRL));
		return false;
	}
	link_on = true;         /* (from here, the way down resets it again) */
	wr(csis, CSIS_INT_MSK0, CSIS_IRQ_MASK0);
	wr(csis, CSIS_INT_MSK1, CSIS_IRQ_MASK1);
	wr(csis, CSIS_INT_SRC0, rd(csis, CSIS_INT_SRC0));
	wr(csis, CSIS_INT_SRC1, rd(csis, CSIS_INT_SRC1));
	v = rd(csis, CSIS_CMN_CTRL) & ~((3u << CMN_LANES_SHIFT) | (3u << CMN_INTERLEAVE_SHIFT));
	wr(csis, CSIS_CMN_CTRL, v | ((cur->lanes - 1) << CMN_LANES_SHIFT) | (cur->interleave << CMN_INTERLEAVE_SHIFT));
	wr(csis, CSIS_PHY_CMN_CTRL, (rd(csis, CSIS_PHY_CMN_CTRL) & ~(0xfu << PHY_ENABLE_DAT_SHIFT)) |
	    (((1u << cur->lanes) - 1) << PHY_ENABLE_DAT_SHIFT));
	/*
	 * VC0 RAW10 at the mode's size, two pixels a clock; CH1 nothing; CH2 the front's VC0 embedded data (0 x 0) or, rear
	 * (CSI_MODE_VC_ONLY, PD_NONE), nothing on VC2; CH3 nothing
	 */
	wr(csis, CSIS_ISP_CONFIG(0), (rd(csis, CSIS_ISP_CONFIG(0)) & ~0x33ffu) | (1u << 12) | (HW_FORMAT_RAW10 << 2) | 0);
	wr(csis, CSIS_ISP_RESOL(0), (FRAME_H << 16) | FRAME_W);
	if (cur == &paths[TELE]) {
		/* config_module_3m3's mode 4: VC1 carries the phase-detection tail, RAW10 128 x 736 (no WDMA takes it here) */
		wr(csis, CSIS_ISP_CONFIG(1), (rd(csis, CSIS_ISP_CONFIG(1)) & ~0x33ffu) | (1u << 12) | (HW_FORMAT_RAW10 << 2) | 1);
		wr(csis, CSIS_ISP_RESOL(1), (736u << 16) | 128u);
	} else {
		wr(csis, CSIS_ISP_CONFIG(1), (rd(csis, CSIS_ISP_CONFIG(1)) & ~0x33ffu) | (1u << 12) | (HW_FORMAT_UNKNOWN << 2) | 1);
		wr(csis, CSIS_ISP_RESOL(1), 0);
	}
	if (cur != &paths[FRONT]) {
		wr(csis, CSIS_ISP_CONFIG(2), (rd(csis, CSIS_ISP_CONFIG(2)) & ~0x33ffu) | (1u << 12) | (HW_FORMAT_UNKNOWN << 2) | 2);
	} else {
		wr(csis, CSIS_ISP_CONFIG(2), (rd(csis, CSIS_ISP_CONFIG(2)) & ~0x33ffu) | (1u << 12) | (HW_FORMAT_EMBEDDED << 2) | 0);
	}
	wr(csis, CSIS_ISP_RESOL(2), 0);
	wr(csis, CSIS_ISP_CONFIG(3), (rd(csis, CSIS_ISP_CONFIG(3)) & ~0x33ffu) | (1u << 12) | (HW_FORMAT_UNKNOWN << 2) | 3);
	wr(csis, CSIS_ISP_RESOL(3), 0);

	/* VC0's WDMA: 2D, legacy storage, RAW10 (or PACK12), the width; its common: OTF in, RAW10 */
	v = rd(wdma, DMA_FMT) & ~0x3fu;
	wr(wdma, DMA_FMT, v | (cam_pack12 ? DMA_PACK12 : 0));
	wr(wdma, DMA_RESOL, (rd(wdma, DMA_RESOL) & ~0x3fffu) | FRAME_W);
	wr(wdma, VCMN + VCMN_OTF_FORMAT, rd(wdma, VCMN + VCMN_OTF_FORMAT) & ~3u);
	wr(wdma, VCMN + VCMN_DATA_CTRL, rd(wdma, VCMN + VCMN_DATA_CTRL) & ~1u);
	wr(wdma, VCMN + VCMN_INT_MASK, VCMN_IRQ_MASK);
	wr(wdma, VCMN + VCMN_INT_SRC, rd(wdma, VCMN + VCMN_INT_SRC));
	{
		/*
		 * The DMA input mux (Apollo fimc-is-v6_0_0/fimc-is-hw-chain.c, fimc_is_hw_s_sensor_mux? the "DMA input MUX"
		 * loop): SYSREG_ISPPRE SC_CON2/4/6/8 (0x40C/0x414/0x41C/0x424) [1:0] pick what DMA0..3 take; 1: their CSIS's
		 * own (PD_NONE), 2/3: through PDP0/1. CSISn's WDMA is DMA n here (the DT's dma_ch). Never set by us before:
		 * CSIS0/1 worked with what the boot left, the telephoto's DMA2 then saw frame starts and ends and wrote
		 * nothing (12 Nov, build 10: every slot still the fill).
		 */
		static const uint32_t sc_con[3] = { [FRONT] = 0x414, [REAR] = 0x40C, [TELE] = 0x41C };
		uint32_t off = sc_con[cur - paths], was = rd(sysreg_isppre, off);

		if ((was & 3u) != 1u) {
			wr(sysreg_isppre, off, (was & ~3u) | 1u);
		}
		/*
		 * Not SC_CON8 (DMA3's, +0x424): the secure camera's (Apollo writes it only without CONFIG_SECURE_CAMERA_USE),
		 * behind the TrustZone -- reading it was an external abort and a panic at the front camera's first start
		 * (12 Nov, build 11: FAR 0x16210424). Nor MIPI_PHY_MUX (+0x504), which nothing here needs.
		 */
		say("exynos_camera: the DMA input mux: SC_CON2 %#x, SC_CON4 %#x, SC_CON6 %#x; this camera's (+%#x) %#x -> %#x\n",
		    rd(sysreg_isppre, 0x40C), rd(sysreg_isppre, 0x414), rd(sysreg_isppre, 0x41C), off, was,
		    rd(sysreg_isppre, off));
	}
	say("exynos_camera: CSIS1 set up: CMN_CTRL %#x, PHY_CMN_CTRL %#x, CH0 %#x %#x, CH2 %#x; WDMA FMT %#x, RESOL %#x; "
	    "its common: DATA_CTRL %#x, OTF_FORMAT %#x\n", rd(csis, CSIS_CMN_CTRL), rd(csis, CSIS_PHY_CMN_CTRL),
	    rd(csis, CSIS_ISP_CONFIG(0)), rd(csis, CSIS_ISP_RESOL(0)), rd(csis, CSIS_ISP_CONFIG(2)), rd(wdma, DMA_FMT),
	    rd(wdma, DMA_RESOL), rd(wdma, VCMN + VCMN_DATA_CTRL), rd(wdma, VCMN + VCMN_OTF_FORMAT));
	return true;
}

static void
pattern_on_now(void)
{
	wr(cdma, TP_CTRL, (rd(cdma, TP_CTRL) & ~0xffffffu) | (16u << 16) | (8u << 8) | 2u);
	wr(cdma, TP_RESOL, (FRAME_H << 16) | FRAME_W);
	wr(cdma, TP_ENABLE, TP_DUAL | TP_VBLANK);
	pattern_on = true;
	wr(cdma, TP_ENABLE, rd(cdma, TP_ENABLE) | TP_ON);
}

bool
pattern_frame(void)
{
	uint32_t last, cmn;
	bool ended;

	if (mmu_translating()) {
		say("exynos_camera: 4: the SysMMU is on (MMU_CTRL %#x): the WDMA's addresses would be translated by a table "
		    "this driver did not make; no DMA\n", rd(mmu, MMU_CTRL));
		return false;
	}
	if (!buffer_get()) {
		return false;
	}
	buffer_fill();
	phy_on();
	say("exynos_camera: 4: CSIS1 reset and set up for %u x %u RAW10 on VC0 (%s), two lanes\n", FRAME_W, FRAME_H,
	    cam_pack12 ? "PACK12" : "RAW10 as it comes");
	if (!link_setup()) {
		return false;
	}
	dma_common();
	say("exynos_camera: 4: VC0's WDMA to %#llx, the output on; then the test pattern generator, %u x %u, two pixels a "
	    "clock, vertical blank %u clocks: ONE frame, its end waited for (2 s at the most)\n", buffer_pa, FRAME_W, FRAME_H,
	    TP_VBLANK);
	cmn = rd(wdma, VCMN + VCMN_CMN_CTRL);
	if (cmn & 1) {
		wr(wdma, VCMN + VCMN_CMN_CTRL, cmn & ~1u);
	}
	say("exynos_camera: 4: before: WDMA ACT_CTRL %#x (bit 16: aborted, bit 0: active), DMA_CMN_CTRL %#x -> %#x (bit 0: "
	    "abort request); CSIS1 CLK_CTRL %#x; the DMA common: CTRL %#x, CLK_CTRL %#x\n", rd(wdma, DMA_ACT_CTRL), cmn,
	    rd(wdma, VCMN + VCMN_CMN_CTRL), rd(csis, CSIS_CLK_CTRL), rd(cdma, CDMA_CTRL), rd(cdma, CDMA_CLK_CTRL));
	if (cam_mmu_probe) {
		say("exynos_camera: 4: the SysMMU: CTRL %#x, CFG %#x, STATUS %#x\n", rd(mmu, MMU_CTRL), rd(mmu, MMU_CFG),
		    rd(mmu, MMU_STATUS));
	}
	others_watch(true);
	dma_start();
	pattern_on_now();
	ended = wait_for(wdma, VCMN + VCMN_INT_SRC, DMA_FRM_END0, DMA_FRM_END0, 500000, true);
	if (!ended && (rd(wdma, VCMN + VCMN_INT_SRC) & DMA_FRM_START0) == 0) {
		dma_log("4, the link off");
		say("exynos_camera: 4: no frame start on CSIS1's WDMA in 500 ms with the link off (Android's way for the "
		    "pattern): the pattern off, CSIS1's link enabled as csi_hw_enable does (UPDATE_SHADOW, PHY_SEL 0, no "
		    "Q-channel, CSI_EN; no clock lane: no sensor), the pattern on again, 1.5 s\n");
		wr(cdma, TP_ENABLE, rd(cdma, TP_ENABLE) & ~TP_ON);
		delay_for_interval(5, NSEC_PER_MSEC);
		wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) | CMN_UPDATE_SHADOW);
		wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) & ~(CMN_PHY_SEL | CMN_QCHANNEL_EN));
		wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) | CMN_CSI_EN);
		wr(wdma, VCMN + VCMN_INT_SRC, rd(wdma, VCMN + VCMN_INT_SRC));
		pattern_on_now();
		ended = wait_for(wdma, VCMN + VCMN_INT_SRC, DMA_FRM_END0, DMA_FRM_END0, 1500000, true);
		say("exynos_camera: 4: with the link on: %s (CMN_CTRL %#x)\n", ended ? "THE FRAME ENDED" :
		    "no frame end either", rd(csis, CSIS_CMN_CTRL));
	} else if (!ended) {
		/* it started: give it the rest of the 2 s */
		ended = wait_for(wdma, VCMN + VCMN_INT_SRC, DMA_FRM_END0, DMA_FRM_END0, 1500000, true);
	}
	dma_stop();
	delay_for_interval(50, NSEC_PER_MSEC);
	say("exynos_camera: 4: %s; the WDMA and the pattern off\n", ended ? "THE FRAME ENDED" : "no frame end in 2 s");
	dma_log("4");
	others_watch(false);
	if (!ended) {
		isp_status("4");
	}
	if (!dma_quiet()) {
		say("exynos_camera: 4: the WDMA still reads active (ACT_CTRL %#x): no more DMA into the buffer this run\n",
		    rd(wdma, DMA_ACT_CTRL));
		buffer_busy = true;
	}
	last = buffer_report("4");
	if (last == 0) {
		say("exynos_camera: 4: nothing reached the buffer\n");
		return false;
	}
	say("exynos_camera: 4: THE PATTERN REACHED MEMORY: %u bytes (%u x %u RAW10 packed would be %u)\n", last, FRAME_W,
	    FRAME_H, FRAME_W * FRAME_H * 10 / 8);
	return true;
}

/*
 * the D-PHY's timing for the path's rate (csi_hw_s_phy_default_value, csi_hw_s_phy_config, not USE_PHY_LINK): below
 * 1.5 Gb/s a lane both paths are, so no skew calibration and HS_MODE_SEL set. CSI_ID_A (the rear's M4S4) also has its
 * four bias registers set, as Android sets them whenever the rear camera opens with the panel lit
 */
#define DPHY_BIAS_CTRL(n)       (0x400 + 4 * (n))
void
phy_setup(void)
{
	uint32_t o = cur->phy_off;

	if (cur->bias) {
		uint32_t before[4] = { rd(dphy, DPHY_BIAS_CTRL(1)), rd(dphy, DPHY_BIAS_CTRL(3)), rd(dphy, DPHY_BIAS_CTRL(5)),
		    rd(dphy, DPHY_BIAS_CTRL(6)) };

		wr(dphy, DPHY_BIAS_CTRL(1), 0x10);
		wr(dphy, DPHY_BIAS_CTRL(3), 0x05);
		wr(dphy, DPHY_BIAS_CTRL(5), 0x68);
		wr(dphy, DPHY_BIAS_CTRL(6), 0x6C);
		say("exynos_camera: 5: the M4S4 D-PHY's bias 01/03/05/06: %#x %#x %#x %#x -> 0x10 0x5 0x68 0x6c\n", before[0],
		    before[1], before[2], before[3]);
	}
	wr(dphy, o + DPHY_ACTRL_SC_06, 2);
	wr(dphy, o + DPHY_DCTRL_SC_02, (rd(dphy, o + DPHY_DCTRL_SC_02) & ~0xffu) | 1u);
	for (uint32_t lane = 0; lane < cur->lanes; lane++) {
		uint32_t l = o + DPHY_LANE(lane);

		wr(dphy, l + DPHY_ACTRL_SD_08, rd(dphy, l + DPHY_ACTRL_SD_08) & ~(3u << 5));
		wr(dphy, l + DPHY_DCTRL_SD_13, rd(dphy, l + DPHY_DCTRL_SD_13) & ~1u);
		wr(dphy, l + DPHY_DCTRL_SD_05, rd(dphy, l + DPHY_DCTRL_SD_05) | (1u << 2));
		wr(dphy, l + DPHY_DCTRL_SD_06, (rd(dphy, l + DPHY_DCTRL_SD_06) & ~0xffu) | cur->settle);
	}
	say("exynos_camera: 5: the D-PHY (%u lanes, settle %u): SC_06 %#x, SC_02 %#x; lane 0: SD_08 %#x, SD_05 %#x, SD_06 %#x, "
	    "SD_13 %#x; last lane: %#x %#x %#x %#x\n", cur->lanes, cur->settle, rd(dphy, o + DPHY_ACTRL_SC_06),
	    rd(dphy, o + DPHY_DCTRL_SC_02), rd(dphy, o + DPHY_ACTRL_SD_08), rd(dphy, o + DPHY_DCTRL_SD_05),
	    rd(dphy, o + DPHY_DCTRL_SD_06), rd(dphy, o + DPHY_DCTRL_SD_13),
	    rd(dphy, o + DPHY_ACTRL_SD_08 + DPHY_LANE(cur->lanes - 1)), rd(dphy, o + DPHY_DCTRL_SD_05 + DPHY_LANE(cur->lanes - 1)),
	    rd(dphy, o + DPHY_DCTRL_SD_06 + DPHY_LANE(cur->lanes - 1)), rd(dphy, o + DPHY_DCTRL_SD_13 + DPHY_LANE(cur->lanes - 1)));
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
