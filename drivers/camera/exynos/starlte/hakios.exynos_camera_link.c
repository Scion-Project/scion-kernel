#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_link.c: the CSIS link and its D-PHY: isolation and reset, the settle, the link set up and
 * stopped, the test pattern's frame. One file of the Galaxy S9's camera driver: hakios.exynos_camera.c says what the
 * driver does, hakios.exynos_camera_internal.h what each file owns.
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
#define ISO_BYPASS              1u
#define DPHY_RESET_CSIS1        dphy_reset_bit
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
#define DPHY_BIAS_CTRL(n)       (0x0400 + 4 * (n))      /* BIAS_CTRL_01-06: CSIS0's block only */
#define DPHY_ACTRL_SC_06        (0x1018 + dphy_base)
#define DPHY_DCTRL_SC_02        (0x1084 + dphy_base)
#define DPHY_LANE(n)            (0x400u * (n))
#define DPHY_ACTRL_SD_08        (0x143C + dphy_base)        /* [6:5] SKEW_DLYSEL */
#define DPHY_DCTRL_SD_05        (0x14AC + dphy_base)        /* bit 2 HS_MODE_SEL */
#define DPHY_DCTRL_SD_06        (0x14B0 + dphy_base)        /* [7:0] HSSETTLECTL */
#define DPHY_DCTRL_SD_13        (0x14E0 + dphy_base)        /* bit 0 SKEWCAL_EN */
#define SETTLE_719              cam_settle      /* 36: fimc-is-hw-settle-10nm-lpp.h at 720 */
#define DMA_RESOL               0x040
#define DMA_PACK12              (1u << 3)
#define VCMN_DATA_CTRL          0x00
#define VCMN_OTF_FORMAT         0x1C
#define CDMA_CLK_CTRL           0x14            /* COMMON_DMA_CLK_CTRL: bit 0 CLKGATE_OFF, read only here */
#define TP_CTRL                 0x24
#define TP_RESOL                0x28
#define TP_DUAL                 (1u << 30)
#define TP_VBLANK               100000u         /* clocks: a short pause before the frame, whatever the clock is */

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
	if (domain_up && (dphy_reset_found & DPHY_RESET_CSIS1) == 0) {
		wr(sysreg_isppre, DPHY_RESET, rd(sysreg_isppre, DPHY_RESET) & ~DPHY_RESET_CSIS1);
	}
	if ((iso_found & ISO_BYPASS) == 0) {
		wr(pmu, PMU_DPHY_ISO_CSIS1, rd(pmu, PMU_DPHY_ISO_CSIS1) & ~ISO_BYPASS);
	}
	phy_mine = false;
}

/* the D-PHY's isolation off and its reset released (exynos_mipi_phy_power_on) */
void
phy_on(void)
{
	say("exynos_camera: 4: the D-PHY of %s: isolation bypass, PMU %#x %#x |= 1; reset bit %#x of 0x16210500 (%#x) cleared, "
	    "then set\n", csis_name, iso_off, iso_found, dphy_reset_bit, rd(sysreg_isppre, DPHY_RESET));
	phy_mine = true;
	wr(pmu, PMU_DPHY_ISO_CSIS1, rd(pmu, PMU_DPHY_ISO_CSIS1) | ISO_BYPASS);
	wr(sysreg_isppre, DPHY_RESET, rd(sysreg_isppre, DPHY_RESET) & ~DPHY_RESET_CSIS1);
	wr(sysreg_isppre, DPHY_RESET, rd(sysreg_isppre, DPHY_RESET) | DPHY_RESET_CSIS1);
	say("exynos_camera: 4: the D-PHY: isolation %#x, resets %#x\n", rd(pmu, PMU_DPHY_ISO_CSIS1),
	    rd(sysreg_isppre, DPHY_RESET));
}

/* CSIS1 reset and set up for the mode (csi_hw_reset, csi_hw_s_lane, _s_control, _s_config, _s_config_dma(_cmn)) */
bool
link_setup(void)
{
	uint32_t v;

	if (dma_mux_off != 0 && !dma_mux_mine) {
		/*
		 * the WDMA's input (fimc_is_hw_camif_cfg's "DMA input MUX"): ISPPRE_SC_CON2, GLUEMUX_PDP_DMA0_OTF_SEL, 1 for
		 * a mode without the phase-detection path (the CSIS itself; 2 and 3 are the PDP cores). As found on the way down
		 */
		dma_mux_found = rd(sysreg_isppre, dma_mux_off);
		dma_mux_mine = true;
		wr(sysreg_isppre, dma_mux_off, 1);
		/* (only this word is read: SC_CON8 and PDP_IN_EN beside it are the secure world's, and reading them aborts) */
		say("exynos_camera: %s's WDMA's input mux (SYSREG_ISPPRE %#x): %#x -> %#x (1: the CSIS itself)\n", csis_name,
		    dma_mux_off, dma_mux_found, rd(sysreg_isppre, dma_mux_off));
	}
	wr(csis, CSIS_CMN_CTRL, rd(csis, CSIS_CMN_CTRL) | CMN_SW_RESET);
	if (!wait_for(csis, CSIS_CMN_CTRL, CMN_SW_RESET, 0, 100, false)) {
		say("exynos_camera: %s's reset does not finish (CMN_CTRL %#x)\n", csis_name, rd(csis, CSIS_CMN_CTRL));
		return false;
	}
	link_on = true;         /* (from here, the way down resets it again) */
	wr(csis, CSIS_INT_MSK0, CSIS_IRQ_MASK0);
	wr(csis, CSIS_INT_MSK1, CSIS_IRQ_MASK1);
	wr(csis, CSIS_INT_SRC0, rd(csis, CSIS_INT_SRC0));
	wr(csis, CSIS_INT_SRC1, rd(csis, CSIS_INT_SRC1));
	v = rd(csis, CSIS_CMN_CTRL) & ~((3u << CMN_LANES_SHIFT) | (3u << CMN_INTERLEAVE_SHIFT));
	wr(csis, CSIS_CMN_CTRL, v | ((cam_lanes - 1) << CMN_LANES_SHIFT) | (cam_interleave << CMN_INTERLEAVE_SHIFT));
	wr(csis, CSIS_PHY_CMN_CTRL, (rd(csis, CSIS_PHY_CMN_CTRL) & ~(0xfu << PHY_ENABLE_DAT_SHIFT)) |
	    (((1u << cam_lanes) - 1) << PHY_ENABLE_DAT_SHIFT));
	/* VC0 RAW10 1632 x 1224, two pixels a clock; CH1 nothing; CH2 VC0's embedded data (0 x 0); CH3 nothing */
	/* (the rear camera's mode: VC0 RAW10 2016 x 1512; CH1 nothing of VC0, CH2 nothing of VC2, CH3 nothing of VC3) */
	for (uint32_t ch = 0; ch < 4; ch++) {
		wr(csis, CSIS_ISP_CONFIG(ch), (rd(csis, CSIS_ISP_CONFIG(ch)) & ~0x33ffu) | (1u << 12) | (ch_format[ch] << 2) |
		    ch_vc[ch]);
		wr(csis, CSIS_ISP_RESOL(ch), ch == 0 ? (FRAME_H << 16) | FRAME_W : 0);
	}

	/* VC0's WDMA: 2D, legacy storage, RAW10 (or PACK12), the width; its common: OTF in, RAW10 */
	v = rd(wdma, DMA_FMT) & ~0x3fu;
	wr(wdma, DMA_FMT, v | (cam_pack12 ? DMA_PACK12 : 0));
	wr(wdma, DMA_RESOL, (rd(wdma, DMA_RESOL) & ~0x3fffu) | FRAME_W);
	wr(wdma, VCMN + VCMN_OTF_FORMAT, rd(wdma, VCMN + VCMN_OTF_FORMAT) & ~3u);
	wr(wdma, VCMN + VCMN_DATA_CTRL, rd(wdma, VCMN + VCMN_DATA_CTRL) & ~1u);
	wr(wdma, VCMN + VCMN_INT_MASK, VCMN_IRQ_MASK);
	wr(wdma, VCMN + VCMN_INT_SRC, rd(wdma, VCMN + VCMN_INT_SRC));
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
	say("exynos_camera: 4: %s reset and set up for %u x %u RAW10 on VC0 (%s), %u lanes\n", csis_name, FRAME_W, FRAME_H,
	    cam_pack12 ? "PACK12" : "RAW10 as it comes", cam_lanes);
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
	say("exynos_camera: 4: THE PATTERN REACHED MEMORY through %s's WDMA: %u bytes (%u x %u RAW10 packed would be %u)\n",
	    csis_name, last, FRAME_W, FRAME_H, FRAME_W * FRAME_H * 10 / 8);
	return true;
}

/* the D-PHY's timing for 719 Mb/s a lane (csi_hw_s_phy_default_value, csi_hw_s_phy_config, not USE_PHY_LINK) */
void
phy_setup(void)
{
	if (dphy_bias) {
		/* CSIS0's block (csi_hw_s_phy_default_value, instance A): BIAS_CTRL_01, 03, 05 and 06 */
		wr(dphy, DPHY_BIAS_CTRL(1), 0x00000010);
		wr(dphy, DPHY_BIAS_CTRL(3), 0x00000005);
		wr(dphy, DPHY_BIAS_CTRL(5), 0x00000068);
		wr(dphy, DPHY_BIAS_CTRL(6), 0x0000006C);
	}
	wr(dphy, DPHY_ACTRL_SC_06, 2);
	wr(dphy, DPHY_DCTRL_SC_02, (rd(dphy, DPHY_DCTRL_SC_02) & ~0xffu) | 1u);
	for (uint32_t lane = 0; lane < cam_lanes; lane++) {
		wr(dphy, DPHY_ACTRL_SD_08 + DPHY_LANE(lane), rd(dphy, DPHY_ACTRL_SD_08 + DPHY_LANE(lane)) & ~(3u << 5));
		wr(dphy, DPHY_DCTRL_SD_13 + DPHY_LANE(lane), rd(dphy, DPHY_DCTRL_SD_13 + DPHY_LANE(lane)) & ~1u);
		wr(dphy, DPHY_DCTRL_SD_05 + DPHY_LANE(lane), rd(dphy, DPHY_DCTRL_SD_05 + DPHY_LANE(lane)) | (1u << 2));
		wr(dphy, DPHY_DCTRL_SD_06 + DPHY_LANE(lane), (rd(dphy, DPHY_DCTRL_SD_06 + DPHY_LANE(lane)) & ~0xffu) |
		    SETTLE_719);
	}
	say("exynos_camera: 5: the D-PHY: SC_06 %#x, SC_02 %#x; lane 0: SD_08 %#x, SD_05 %#x, SD_06 %#x (settle), SD_13 %#x; "
	    "lane 1: %#x %#x %#x %#x\n", rd(dphy, DPHY_ACTRL_SC_06), rd(dphy, DPHY_DCTRL_SC_02), rd(dphy, DPHY_ACTRL_SD_08),
	    rd(dphy, DPHY_DCTRL_SD_05), rd(dphy, DPHY_DCTRL_SD_06), rd(dphy, DPHY_DCTRL_SD_13),
	    rd(dphy, DPHY_ACTRL_SD_08 + DPHY_LANE(1)), rd(dphy, DPHY_DCTRL_SD_05 + DPHY_LANE(1)),
	    rd(dphy, DPHY_DCTRL_SD_06 + DPHY_LANE(1)), rd(dphy, DPHY_DCTRL_SD_13 + DPHY_LANE(1)));
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
