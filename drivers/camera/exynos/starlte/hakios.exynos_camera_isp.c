#define HAKIOS_SOC_FIXED
/*
 * hakios.exynos_camera_isp.c: the ISP pipe's power and clocks: the ISPPRE domain and its DTZPC calls, CMU_ISPPRE and
 * CMU_TOP's rate, the SysMMU probe, the blocks mapped, the bounded register wait. One file of the Galaxy S9's camera
 * driver: hakios.exynos_camera.c says what the driver does, hakios.exynos_camera_internal.h what each file owns.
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

#define CMU_TOP_PA      EXYNOS_CMU_TOP_PA
bool hakios_s9rear_map(vm_offset_t peric0, vm_offset_t peric1, vm_offset_t cmu_top);

/* ---- stage 2: the ISPPRE domain, CSIS1, its D-PHY and its DMA ---- */

#define PMU_PA                  EXYNOS_PMU_PA
#define PMU_SIZE                0x5000
/*
 * What differs between the two cameras' ways in (the front's values here; rear_side() puts in the rear's, cam_rear=1):
 * the CSIS, its D-PHY, its WDMA, the PHY's isolation word in the PMU and its reset bit, the lanes, the frame.
 */
uint64_t csis_pa = EXYNOS_CSIS1_PA, phy_pa = EXYNOS_CSIS1_PHY_PA, wdma_pa = EXYNOS_CSIS1_WDMA_PA;
uint32_t phy_bytes = 0x3000;
uint32_t iso_off = EXYNOS_CAM_PMU_DPHY_ISO_CSIS1;        /* PMU: bit 0, 1 the isolation bypassed */
uint32_t dphy_reset_bit = 1u << 2;       /* SYSREG_ISPPRE 0x500: CSIS1's M0S4S2 */
uint32_t dphy_base;                      /* the D-PHY's registers: +0x1400 in CSIS0's block (M4S4 top) */
bool dphy_bias;                          /* CSIS0's: the bias block's four words too */
uint32_t cam_lanes = 2, cam_settle = 36, cam_interleave = 3;
uint32_t ch_format[4] = { 0x2B, 0x3F, 0x12, 0x3F }, ch_vc[4] = { 0, 1, 0, 3 };
uint32_t frame_w = 1632, frame_h = 1224;
uint32_t slot_bytes = 4u << 20;
uint32_t mode_lines = 0x04F2, mode_margin = 4, line_ns = 26283;
uint32_t dma_mux_off;                    /* SYSREG_ISPPRE: the WDMA's input mux, 0: not written (the front's) */
uint32_t dma_mux_found;
bool dma_mux_mine;
bool sensor_hold = true;                 /* the sensor takes the grouped parameter hold (0x0104) */
/*
 * How read() gives the frame: bit 0 its columns reversed, bit 1 its rows reversed; 3 is half a turn (the front sensor's
 * mounting, and the rear's since 28 November). cam_s9_front_xform=N and cam_s9_rear_xform=N (0 to 3) choose another for
 * a camera, so that a phone test can try each without a new kernel (9 December 2026; NOT RUN ON A PHONE): 0 as the
 * sensor sends it, 1 columns reversed, 2 rows reversed, 3 both. The Bayer order the frame's header gives follows (a
 * reversed column swaps the pattern's columns, bit 0; a reversed row its rows, bit 1). Unset, everything is as before.
 */
uint32_t frame_xform = 3;
uint32_t cam_rear_turn = 1;              /* the rear camera's frames turned too (cam_s9_rear_turn=0: as the sensor sends them) */
uint32_t cam_front_xform = 3;            /* cam_s9_front_xform */
uint32_t cam_rear_xform = ~0u;           /* cam_s9_rear_xform (unset: cam_s9_rear_turn's 3 or 0) */
const char *csis_name = "CSIS1", *cam_name = "the front camera";
#define PMU_DPU_STATUS          EXYNOS_CAM_PMU_DPU_STATUS          /* pd-dpu, pd-isppre's parent */
#define PMU_ISPPRE_CONFIG       EXYNOS_CAM_PMU_ISPPRE_CONFIG
#define PMU_ISPPRE_STATUS       EXYNOS_CAM_PMU_ISPPRE_STATUS
#define PMU_ISPPRE_MEMORY       EXYNOS_CAM_PMU_ISPPRE_MEMORY          /* MEMORY_ISPPRE_OPTION: [1:0] = 2 before the power goes */
#define PD_ON                   0xfu
#define PD_WAIT_US              10000u

#define DTZPC_SMC               0x82000410u     /* Samsung's SiP call, SMC_CMD_PREPARE_PD_ONOFF */
#define DTZPC_SAVE              0u
#define DTZPC_RESTORE           1u
#define DTZPC_ISPPRE            EXYNOS_CAM_DTZPC_ISPPRE     /* pd-isppre's need_smc */

#define CMU_ISPPRE_PA           EXYNOS_CMU_ISPPRE_PA
#define ISPPRE_BUS_USER         0x0100          /* bit 4 MUX_SEL (1: CMU_TOP's CLKCMU_ISPPRE_BUS), bit 7 busy */
#define ISPPRE_BUSP_DIV         0x1804
#define QCH_CSIS1               EXYNOS_CAM_QCH_CSIS1
#define QCH_SYSMMU              EXYNOS_CAM_QCH_SYSMMU
/*
 * the Q-channels asked on: the four CSISs' (as setup-fimc-is-sensor.c does), the PDP's DMA's and the SysMMU's, and the
 * way the WDMA's writes leave the block: LHS_AXI_D_ISPPRE (+0x306C, the AXI master to the bus) and BTM_ISPPRE (+0x3010,
 * its traffic monitor), both in pmucal's isppre_save list
 */
static const uint32_t qchs[] = { 0x3020, QCH_CSIS1, 0x3028, 0x302C, 0x3038, QCH_SYSMMU, 0x306C, 0x3010 };
#define NQCHS                   (sizeof(qchs) / sizeof(qchs[0]))
#define QCH_REQ                 (1u << 1)
#define TOP_ISPPRE_MUX          EXYNOS_CAM_TOP_ISPPRE_MUX          /* CMU_TOP: MUX_CLKCMU_ISPPRE_BUS [1:0] */
#define TOP_ISPPRE_DIV          EXYNOS_CAM_TOP_ISPPRE_DIV          /* DIV_CLKCMU_ISPPRE_BUS [3:0] */
#define TOP_ISPPRE_GATE         EXYNOS_CAM_TOP_ISPPRE_GATE          /* GATE_CLKCMU_ISPPRE_BUS: bit 20 manual, 21 on */
#define TOP_BUSY                (1u << 16)      /* the mux's and the divider's busy bit */
#define ISPPRE_MUX_SHARED1_DIV4 1u              /* the mux's parents: 0 SHARED0_DIV4, 1 SHARED1_DIV4, 2 SHARED2_DIV2, 3 */
#define ISPPRE_CTRL_OPTION      0x0800          /* ISPPRE_CMU_ISPPRE_CONTROLLER_OPTION: [29:28] the CMU's power management */
#define QCH_FIRST               EXYNOS_CAM_QCH_FIRST          /* QCH_CON_*: 0x3010 (BTM) to 0x3070 (SYSREG), bit 0 enable, 1 clock request */
#define QCH_LAST                EXYNOS_CAM_QCH_LAST
#define QCH_DBG                 EXYNOS_CAM_QCH_DBG          /* DBG_NFO_QCH_CON_*: each QCH_CON's state at +0x4000 */
#define SYSREG_DRCG_EN          EXYNOS_CAM_SYSREG_DRCG_EN          /* SYSREG_ISPPRE's BUS_COMPONENT_DRCG_EN */

#define SYSREG_ISPPRE_PA        EXYNOS_SYSREG_ISPPRE_PA

#define CSIS1_PA                csis_pa
#define CSIS_VERSION            0x000

#define CSIS1_PHY_PA            phy_pa

#define CSIS1_WDMA_PA           wdma_pa    /* VC0's; the DMA common of CSIS1 at +0x400 */

#define CSIS_DMA_PA             EXYNOS_CSIS_DMA_PA    /* the DMA common of the four */

#define SYSMMU_PA               EXYNOS_CSIS_SYSMMU_PA
#define MMU_VERSION             0x034

static const uint64_t other_cmn_pa[3] = { 0x162B0400, 0x162D0400, 0x162E0400 };        /* CSIS0, 2, 3: read only */

vm_offset_t pmu, cmu_isppre, sysreg_isppre, csis, dphy, wdma, cdma, mmu, other_cmn[3];
bool domain_mine;                /* this run switched ISPPRE on */
bool domain_up;                  /* ISPPRE is on and its blocks may be read */
bool phy_mine, link_on, dma_on, pattern_on, streaming;
uint32_t iso_found, dphy_reset_found, top_gate_found, cdma_found[4];
bool top_gate_mine, cdma_mine, clocks_mine;
static uint32_t top_mux_found, top_div_found;
static bool top_rate_mine;              /* CLKCMU_ISPPRE_BUS's mux and divider are this run's */
uint32_t cam_ispdiv = 1;         /* cam_s9_ispdiv: CLKCMU_ISPPRE_BUS = SHARED1_DIV4 (466 MHz) / (1 + this) */
static uint32_t user_found, isppre_qch_found[NQCHS];
vm_offset_t buffer;              /* the frame's (write-combined: MEM_PA's mapping) */
vm_offset_t frame;               /* the frame looked at: the ring's slot of the frame taken, or the still */
uint64_t buffer_pa;
bool buffer_busy;                /* the WDMA was not seen to stop: no more DMA into it this run */
uint32_t frame_last;             /* buffer_report()'s: the bytes up to the last one the DMA changed */
uint32_t frame_ends;             /* sensor_frame()'s frame ends */
uint32_t cam_exp = 1000, cam_gain = 0x40, cam_pack12;
uint32_t cam_probe, cam_mmu_probe;      /* cam_s9_probe, cam_s9_mmu_probe: the risky reads, off by default */

/*
 * cam_s9_cached=1: read() takes the frame through a second, cached mapping of the ring (hakios_physmap_cached()), read
 * only, each frame's cache lines dropped (DC IVAC) before its lines are copied: what the WDMA wrote is fetched again
 * from memory, and nothing is ever written through this mapping, so no line of it is ever dirty. The write-combined
 * mapping stays the one everything else uses (the fill, the meter, the lens's measure, camshot). Without it a read
 * copies the frame out of the uncached mapping at about 60 MB a second: 102 ms for the rear camera's 6.1 MB (the phone,
 * 12 November), longer than the ring's four frames last.
 */
uint32_t cam_cached;
vm_offset_t buffer_cached;

/* the SysMMU found translating; never read unless cam_s9_mmu_probe=1 (else taken as off: pass-through) */
bool
mmu_translating(void)
{
	return cam_mmu_probe && mmu != 0 && (rd(mmu, MMU_CTRL) & 1);
}


/* (reg & mask) == want within us microseconds, by the clock; sleeping a millisecond at a time when it may */
bool
wait_for(vm_offset_t base, uint32_t off, uint32_t mask, uint32_t want, uint32_t us, bool may_sleep)
{
	uint64_t until;

	nanoseconds_to_absolutetime((uint64_t)us * NSEC_PER_USEC, &until);
	until += mach_absolute_time();
	for (;;) {
		if ((rd(base, off) & mask) == want) {
			return true;
		}
		if (mach_absolute_time() > until) {
			return (rd(base, off) & mask) == want;
		}
		if (may_sleep && !leaving) {
			delay_for_interval(1, NSEC_PER_MSEC);
		} else {
			spin_us(10);
		}
	}
}

/*
 * The domain off again, if this run switched it on (hakios.mali.c's lesson: the low-power setting first, the DTZPC
 * save, then the power; one that does not go off is switched on again with its protection restored, and left on).
 */
void
isp_down(void)
{
	uint64_t answer;
	uint32_t was;

	dma_stop();
	if (others_watched) {
		others_watch(false);
	}
	link_stop();
	phy_off();
	if (dma_mux_mine && domain_up) {
		wr(sysreg_isppre, dma_mux_off, dma_mux_found);
		dma_mux_mine = false;
	}
	if (cdma_mine && domain_up) {
		wr(cdma, CDMA_ARB_PRI, cdma_found[0]);
		wr(cdma, CDMA_CTRL, cdma_found[1]);
		wr(cdma, CDMA_SRAM_SPLIT, cdma_found[2]);
		wr(cdma, CDMA_MATRIX, cdma_found[3]);
		cdma_mine = false;
	}
	if (clocks_mine && !domain_mine && domain_up) {
		/* a domain the boot left on stays on: its clocks as they were found */
		for (uint32_t i = 0; i < NQCHS; i++) {
			wr(cmu_isppre, qchs[i], isppre_qch_found[i]);
		}
		wr(cmu_isppre, ISPPRE_BUS_USER, user_found);
	}
	clocks_mine = false;
	if (domain_mine) {
		was = rd(pmu, PMU_ISPPRE_MEMORY);
		wr(pmu, PMU_ISPPRE_MEMORY, (was & ~3u) | 2u);
		answer = smc(DTZPC_SMC, DTZPC_SAVE, DTZPC_ISPPRE, 0);
		say("exynos_camera: the ISPPRE domain off again: MEMORY_ISPPRE_OPTION %#x -> %#x; SMC %#x (%u, %#x): the DTZPC "
		    "save, returned %#llx\n", was, rd(pmu, PMU_ISPPRE_MEMORY), DTZPC_SMC, DTZPC_SAVE, DTZPC_ISPPRE, answer);
		if ((uint32_t)answer != 0) {
			say("exynos_camera: the protection was not saved: the domain is left ON\n");
		} else {
			domain_up = false;
			wr(pmu, PMU_ISPPRE_CONFIG, rd(pmu, PMU_ISPPRE_CONFIG) & ~PD_ON);
			if (!wait_for(pmu, PMU_ISPPRE_STATUS, PD_ON, 0, PD_WAIT_US, false)) {
				say("exynos_camera: the domain did not go off (status %#x): on again, its protection restored, left on\n",
				    rd(pmu, PMU_ISPPRE_STATUS));
				wr(pmu, PMU_ISPPRE_CONFIG, rd(pmu, PMU_ISPPRE_CONFIG) | PD_ON);
				if (wait_for(pmu, PMU_ISPPRE_STATUS, PD_ON, PD_ON, PD_WAIT_US, false)) {
					answer = smc(DTZPC_SMC, DTZPC_RESTORE, DTZPC_ISPPRE, 0);
					say("exynos_camera: on again; the DTZPC restore returned %#llx\n", answer);
				} else {
					say("exynos_camera: NOT ON AGAIN EITHER: status %#x\n", rd(pmu, PMU_ISPPRE_STATUS));
				}
			}
		}
		domain_mine = false;
		say("exynos_camera: ISPPRE: configuration %#x, status %#x\n", rd(pmu, PMU_ISPPRE_CONFIG),
		    rd(pmu, PMU_ISPPRE_STATUS));
	}
	if (top_rate_mine) {
		/* the divider first, then the mux: the way back goes through the slower of the two */
		wr(cmu_top, TOP_ISPPRE_DIV, top_div_found);
		(void)wait_for(cmu_top, TOP_ISPPRE_DIV, TOP_BUSY, 0, 1000, false);
		wr(cmu_top, TOP_ISPPRE_MUX, top_mux_found);
		(void)wait_for(cmu_top, TOP_ISPPRE_MUX, TOP_BUSY, 0, 1000, false);
		top_rate_mine = false;
	}
	if (top_gate_mine) {
		wr(cmu_top, TOP_ISPPRE_GATE, top_gate_found);
		top_gate_mine = false;
	}
}

/* ---- step 3: the domain on, its clocks, what is there ---- */

/* the power domain's and CMU_ISPPRE's state, every Q-channel with its debug state, for the log (reads only) */
void
isp_status(const char *step)
{
	char line[2][300];
	uint32_t len[2] = { 0, 0 };

	say("exynos_camera: %s: PD: ISPPRE configuration %#x, status %#x (0xf: on), DPU status %#x; CMU_TOP CLKCMU_ISPPRE_BUS "
	    "mux %#x, divider %#x, gate %#x; CMU_ISPPRE: BUS_USER %#x, PLL_CON2 %#x, BUSP divider %#x, CONTROLLER_OPTION %#x; "
	    "SYSREG_ISPPRE DRCG_EN %#x, MIPI PHY resets %#x\n", step, rd(pmu, PMU_ISPPRE_CONFIG), rd(pmu, PMU_ISPPRE_STATUS),
	    rd(pmu, PMU_DPU_STATUS), rd(cmu_top, TOP_ISPPRE_MUX), rd(cmu_top, TOP_ISPPRE_DIV), rd(cmu_top, TOP_ISPPRE_GATE),
	    rd(cmu_isppre, ISPPRE_BUS_USER), rd(cmu_isppre, 0x0108), rd(cmu_isppre, ISPPRE_BUSP_DIV),
	    rd(cmu_isppre, ISPPRE_CTRL_OPTION), rd(sysreg_isppre, SYSREG_DRCG_EN), rd(sysreg_isppre, DPHY_RESET));
	if (!cam_probe) {
		return;         /* the Q-channel sweep aborted on CMU_ISPPRE 0x303C: cam_s9_probe=1 only */
	}
	for (uint32_t off = QCH_FIRST; off <= QCH_LAST; off += 4) {
		uint32_t h = off < 0x3040 ? 0 : 1;

		if (len[h] < sizeof(line[h])) {
			len[h] += (uint32_t)snprintf(line[h] + len[h], sizeof(line[h]) - len[h], " %x:%x/%x", off & 0xff,
			    rd(cmu_isppre, off), rd(cmu_isppre, off + QCH_DBG));
		}
	}
	say("exynos_camera: %s: CMU_ISPPRE Q-channels, 0x30XX: QCH_CON/DBG_NFO (10 BTM, 14 CMU, 18 3AA, 1c 3AAM, 20-2c "
	    "CSIS0-3, 30/34 PDP cores, 38 PDP_DMA, 3c PDP_STAT_DMA):%s\n", step, line[0]);
	say("exynos_camera: %s: CMU_ISPPRE Q-channels, 0x30XX (40/44 PGEN, 48 PPMU, 4c-58 QE, 5c SysMMU, 60 AXI_P, 64/68 ATB, "
	    "6c AXI_D, 70 SYSREG):%s\n", step, line[1]);
}

bool
isp_up(void)
{
	uint64_t answer;
	uint32_t status, user;

	say("exynos_camera: 3: map the PMU; read pd-dpu (the parent) and pd-isppre\n");
	if (pmu == 0) {
		pmu = ml_io_map(PMU_PA, PMU_SIZE);       /* once a run: camshot comes back here (io_submap is 8 MB) */
	}
	if (pmu == 0) {
		say("exynos_camera: 3: the PMU could not be mapped\n");
		return false;
	}
	iso_found = rd(pmu, PMU_DPHY_ISO_CSIS1);
	status = rd(pmu, PMU_ISPPRE_STATUS);
	say("exynos_camera: 3: DPU status %#x; ISPPRE configuration %#x, status %#x; MEMORY_ISPPRE_OPTION %#x; the D-PHY's "
	    "isolation (0x14060730) %#x\n", rd(pmu, PMU_DPU_STATUS), rd(pmu, PMU_ISPPRE_CONFIG), status,
	    rd(pmu, PMU_ISPPRE_MEMORY), iso_found);
	if ((rd(pmu, PMU_DPU_STATUS) & PD_ON) != PD_ON) {
		say("exynos_camera: 3: the parent domain (DPU) is off: ISPPRE is not switched on under it\n");
		return false;
	}
	if ((status & PD_ON) == PD_ON) {
		say("exynos_camera: 3: ISPPRE is on already (the boot left it): used as it is, no SMC, and left on\n");
	} else {
		say("exynos_camera: 3: ISPPRE on: configuration [3:0] = 0xF, status waited for (%u ms at the most)\n",
		    PD_WAIT_US / 1000);
		domain_mine = true;
		wr(pmu, PMU_ISPPRE_CONFIG, rd(pmu, PMU_ISPPRE_CONFIG) | PD_ON);
		if (!wait_for(pmu, PMU_ISPPRE_STATUS, PD_ON, PD_ON, PD_WAIT_US, true)) {
			say("exynos_camera: 3: the domain did not come on (status %#x): its configuration back to off\n",
			    rd(pmu, PMU_ISPPRE_STATUS));
			wr(pmu, PMU_ISPPRE_CONFIG, rd(pmu, PMU_ISPPRE_CONFIG) & ~PD_ON);
			(void)wait_for(pmu, PMU_ISPPRE_STATUS, PD_ON, 0, PD_WAIT_US, true);
			domain_mine = false;
			return false;
		}
		say("exynos_camera: 3: the domain is on (status %#x); about to make SMC %#x (%u, %#x, 0): the DTZPC restore; "
		    "Carbon, at EL2, passes it on to EL3\n", rd(pmu, PMU_ISPPRE_STATUS), DTZPC_SMC, DTZPC_RESTORE, DTZPC_ISPPRE);
		answer = smc(DTZPC_SMC, DTZPC_RESTORE, DTZPC_ISPPRE, 0);
		say("exynos_camera: 3: SMC %#x returned %#llx\n", DTZPC_SMC, answer);
		if ((uint32_t)answer != 0) {
			say("exynos_camera: 3: %s: nothing in the domain is touched; its power goes again (no save: nothing was "
			    "restored)\n", answer == (uint64_t)-1 ? "the call is not known to whoever answered it" : "a refusal");
			wr(pmu, PMU_ISPPRE_CONFIG, rd(pmu, PMU_ISPPRE_CONFIG) & ~PD_ON);
			(void)wait_for(pmu, PMU_ISPPRE_STATUS, PD_ON, 0, PD_WAIT_US, true);
			domain_mine = false;
			return false;
		}
	}
	domain_up = true;

	say("exynos_camera: 3: map CMU_ISPPRE, SYSREG_ISPPRE, CSIS1, its D-PHY, its WDMA and the DMA common%s%s\n",
	    cam_mmu_probe ? ", the SysMMU" : "", cam_probe ? ", the other CSISs' DMA commons" : "");
	if (cmu_isppre == 0) {
		cmu_isppre = ml_io_map(CMU_ISPPRE_PA, 0x8000);    /* the Q-channels' debug states are at +0x7010 */
		sysreg_isppre = ml_io_map(SYSREG_ISPPRE_PA, 0x1000);
		csis = ml_io_map(CSIS1_PA, 0x1000);
		dphy = ml_io_map(CSIS1_PHY_PA, phy_bytes);
		wdma = ml_io_map(CSIS1_WDMA_PA, 0x1000);
		cdma = ml_io_map(CSIS_DMA_PA, 0x1000);
		if (cam_mmu_probe) {
			mmu = ml_io_map(SYSMMU_PA, 0x1000);
		}
		if (cam_probe) {
			for (uint32_t i = 0; i < 3; i++) {
				other_cmn[i] = ml_io_map(other_cmn_pa[i] & ~0xfffULL, 0x1000);
			}
		}
	}
	if (cam_switch && csis == 0) {
		/* the switch's step 5: the other camera's way in, the first time it is brought up in the run (side_set()) */
		csis = ml_io_map(CSIS1_PA, 0x1000);
		dphy = ml_io_map(CSIS1_PHY_PA, phy_bytes);
		wdma = ml_io_map(CSIS1_WDMA_PA, 0x1000);
		say("exynos_camera: switch: 5: %s, its D-PHY and its WDMA mapped (%#llx, %#llx, %#llx)\n", csis_name, CSIS1_PA,
		    CSIS1_PHY_PA, CSIS1_WDMA_PA);
	}
	if (cmu_isppre == 0 || sysreg_isppre == 0 || csis == 0 || dphy == 0 || wdma == 0 || cdma == 0 ||
	    (cam_mmu_probe && mmu == 0) ||
	    (cam_probe && (other_cmn[0] == 0 || other_cmn[1] == 0 || other_cmn[2] == 0))) {
		say("exynos_camera: 3: a block could not be mapped\n");
		return false;
	}

	top_gate_found = rd(cmu_top, TOP_ISPPRE_GATE);
	say("exynos_camera: 3: CMU_TOP's CLKCMU_ISPPRE_BUS: mux %#x, divider %#x, gate %#x; CMU_ISPPRE: BUS_USER %#x, BUSP "
	    "divider %#x, Q-channels CSIS1 %#x, SysMMU %#x\n", rd(cmu_top, TOP_ISPPRE_MUX), rd(cmu_top, TOP_ISPPRE_DIV),
	    top_gate_found, rd(cmu_isppre, ISPPRE_BUS_USER), rd(cmu_isppre, ISPPRE_BUSP_DIV), rd(cmu_isppre, QCH_CSIS1),
	    rd(cmu_isppre, QCH_SYSMMU));
	if ((top_gate_found & (GATE_MANUAL | GATE_ON)) != (GATE_MANUAL | GATE_ON)) {
		wr(cmu_top, TOP_ISPPRE_GATE, top_gate_found | GATE_MANUAL | GATE_ON);
		top_gate_mine = true;
	}
	/*
	 * The bus's rate. The boot leaves CLKCMU_ISPPRE_BUS at its reset setting, mux 2 (SHARED2_DIV2) divided by 16:
	 * about 50 MHz, and at that rate CSIS1 overflowed and VC0's WDMA filled its FIFO (DMA_ERROR) 28 lines into the
	 * frame (cam-fix2, 3 November). Android's INT table (cmucal-vclklut.c, vddi's nm level) has mux 1, SHARED1_DIV4,
	 * undivided: 466 MHz (BUSP, half of it, 233 MHz: blk_isppre). Taken here: mux 1 divided by 1 + cam_s9_ispdiv
	 * (default 1: 233 MHz, half Android's, no voltage asked of INT). Mux first (to the lower rate), then the divider
	 */
	top_mux_found = rd(cmu_top, TOP_ISPPRE_MUX);
	top_div_found = rd(cmu_top, TOP_ISPPRE_DIV);
	if ((top_mux_found & 3u) != ISPPRE_MUX_SHARED1_DIV4 || (top_div_found & 0xfu) != cam_ispdiv) {
		top_rate_mine = true;
		wr(cmu_top, TOP_ISPPRE_MUX, (top_mux_found & ~3u) | ISPPRE_MUX_SHARED1_DIV4);
		if (!wait_for(cmu_top, TOP_ISPPRE_MUX, TOP_BUSY, 0, 1000, true)) {
			say("exynos_camera: 3: CLKCMU_ISPPRE_BUS's mux stays busy (%#x)\n", rd(cmu_top, TOP_ISPPRE_MUX));
		}
		wr(cmu_top, TOP_ISPPRE_DIV, (top_div_found & ~0xfu) | cam_ispdiv);
		if (!wait_for(cmu_top, TOP_ISPPRE_DIV, TOP_BUSY, 0, 1000, true)) {
			say("exynos_camera: 3: CLKCMU_ISPPRE_BUS's divider stays busy (%#x)\n", rd(cmu_top, TOP_ISPPRE_DIV));
		}
	}
	say("exynos_camera: 3: CLKCMU_ISPPRE_BUS: mux %#x -> %#x, divider %#x -> %#x (SHARED1_DIV4, 466 MHz, / %u)\n",
	    top_mux_found, rd(cmu_top, TOP_ISPPRE_MUX), top_div_found, rd(cmu_top, TOP_ISPPRE_DIV), cam_ispdiv + 1);
	user = user_found = rd(cmu_isppre, ISPPRE_BUS_USER);
	for (uint32_t i = 0; i < NQCHS; i++) {
		isppre_qch_found[i] = rd(cmu_isppre, qchs[i]);
	}
	clocks_mine = true;
	if ((user & (1u << 4)) == 0) {
		wr(cmu_isppre, ISPPRE_BUS_USER, user | (1u << 4));
		if (!wait_for(cmu_isppre, ISPPRE_BUS_USER, 1u << 7, 0, 1000, true)) {
			say("exynos_camera: 3: the ISPPRE bus's mux stays busy (%#x)\n", rd(cmu_isppre, ISPPRE_BUS_USER));
		}
	}
	for (uint32_t i = 0; i < NQCHS; i++) {
		wr(cmu_isppre, qchs[i], isppre_qch_found[i] | QCH_REQ);
	}
	say("exynos_camera: 3: clocks: CMU_TOP's gate %#x, BUS_USER %#x (bit 4: CMU_TOP's clock), Q-channels CSIS1 %#x, "
	    "SysMMU %#x (bit 1: requested)\n", rd(cmu_top, TOP_ISPPRE_GATE), rd(cmu_isppre, ISPPRE_BUS_USER),
	    rd(cmu_isppre, QCH_CSIS1), rd(cmu_isppre, QCH_SYSMMU));
	isp_status("3");

	dphy_reset_found = rd(sysreg_isppre, DPHY_RESET);
	say("exynos_camera: 3: CSIS1: version %#x, CMN_CTRL %#x, PHY_STATUS %#x, PHY_CMN_CTRL %#x; the PHYs' resets "
	    "(0x16210500) %#x\n", rd(csis, CSIS_VERSION), rd(csis, CSIS_CMN_CTRL), rd(csis, CSIS_PHY_STATUS),
	    rd(csis, CSIS_PHY_CMN_CTRL), dphy_reset_found);
	say("exynos_camera: 3: VC0's WDMA: CTRL %#x, FMT %#x, ACT_CTRL %#x, ADDR1 %#x; its DMA common: INT_SRC %#x, ERR_CODE "
	    "%#x; the DMA common: ARB_PRI %#x, CTRL %#x, SRAM_SPLIT %#x, MATRIX %#x, TEST_PATTERN %#x\n",
	    rd(wdma, DMA_CTRL), rd(wdma, DMA_FMT), rd(wdma, DMA_ACT_CTRL), rd(wdma, DMA_ADDR(0)),
	    rd(wdma, VCMN + VCMN_INT_SRC),
	    rd(wdma, VCMN + VCMN_ERR_CODE), rd(cdma, CDMA_ARB_PRI), rd(cdma, CDMA_CTRL), rd(cdma, CDMA_SRAM_SPLIT),
	    rd(cdma, CDMA_MATRIX), rd(cdma, TP_ENABLE));
	if (cam_mmu_probe) {
		say("exynos_camera: 3: the SysMMU: MMU_CTRL %#x (bit 0: translating), CFG %#x, STATUS %#x, VERSION %#x\n",
		    rd(mmu, MMU_CTRL), rd(mmu, MMU_CFG), rd(mmu, MMU_STATUS), rd(mmu, MMU_VERSION));
	} else {
		say("exynos_camera: 3: the SysMMU is not read (cam_s9_mmu_probe=1 reads it): taken as off, pass-through\n");
	}
	if ((rd(csis, CSIS_VERSION) == 0 || rd(csis, CSIS_VERSION) == 0xffffffffu)) {
		say("exynos_camera: 3: CSIS1's version reads %#x: is its clock there?\n", rd(csis, CSIS_VERSION));
	}
	return true;
}

/* step 1's blocks: the pins, CMU_TOP, the two buses (once a run) */
bool
map_blocks(void)
{
	if (peric0 != 0) {
		return true;
	}
	say("exynos_camera: 1: map the pins' GPIO blocks, CMU_TOP and the two buses (USI10 of PERIC1 for the S2MPB02, "
	    "USI08_I2C for the sensor)\n");
	peric0 = ml_io_map(GPIO_PERIC0_PA, 0x1000);
	peric1 = ml_io_map(GPIO_PERIC1_PA, 0x1000);
	cmu_top = ml_io_map(CMU_TOP_PA, 0x4000);
	if (peric0 == 0 || peric1 == 0 || cmu_top == 0 || !hakios_hsi2c_map(&pmic_bus, say) ||
	    !hakios_hsi2c_map(&sensor_bus, say)) {
		say("exynos_camera: 1: a block could not be mapped\n");
		peric0 = 0;
		return false;
	}
	if (cam_rear && !hakios_s9rear_map(peric0, peric1, cmu_top)) {
		say("exynos_camera: rear: 1: a block could not be mapped\n");
		peric0 = 0;
		return false;
	}
	if (cam_switch && !cam_rear && !hakios_s9rear_map(peric0, peric1, cmu_top)) {
		say("exynos_camera: switch: the rear camera's blocks could not be mapped: the front camera only in this run\n");
		camsw.rear_offered = false;
	}
	return true;
}

#endif /* HAKIOS_DEVICE_IS_STAR2LTE */
