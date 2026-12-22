/*
 * hakios.ufshc_exynos9810.c: the Exynos 9810's (Galaxy S9's) vendor registers and the blocks beside its UFS controller: looked at, adopted as UEFI left them, the nexus bit per request, given back.
 */
#include "hakios.ufshc_internal.h"

/* ---- the Exynos 9810's vendor registers (the facts are in this file's head) ---- */

#define EXY_TXPRDT_ENTRY_SIZE   0x00
#define EXY_RXPRDT_ENTRY_SIZE   0x04
#define EXY_UTMRL_NEXUS_TYPE    0x44
#define EXY_SW_RST              0x50
#define EXY_DATA_REORDER        0x60
#define EXY_AXIDMA_BURST        0x6c
#define EXY_CLKSTOP_CTRL        0xb0
#define EXY_FORCE_HCS           0xb4
#define EXY_PRDT_SIZE(v)        ((v) & 0x1f)
#define EXY_1US_TO_CNT_VAL      0x0c
#define EXY_VENDOR_IS           0x38
#define EXY_GPIO_OUT            0x70            /* bit 0: the device's RST_n, 1 out of reset */
#define EXY_V2P1_CTRL           0x8c            /* bit 16: IA_TICK_SEL */
#define EXY_UFS_ACG_DISABLE     0xfc
#define EXY_IOP_ACG_DISABLE     0x100
#define EXY_MPHY_REFCLK_SEL     0x108
#define EXY_CLKSTOP_UNIPRO_PCLK (1u << 0)       /* CLKSTOP_CTRL: a one stops the clock */
#define EXY_CLKSTOP_UNIPRO_MCLK (1u << 1)
#define EXY_CLKSTOP_REFCLK      (1u << 2)
#define EXY_CLKSTOP_MPHY_APB    (1u << 3)

/* the blocks beside the controller, read and never written here */
#define EXY_UNIPRO_PA           ((uint64_t)EXYNOS_UFS_UNIPRO_PA)   /* the ufs node's third reg, 32 KB */
#define EXY_UNIPRO_SIZE         0x8000
#define EXY_PMA_PA              ((uint64_t)EXYNOS_UFS_PMA_PA)   /* ufs-phy, 2 KB: the M-PHY's PMA */
#define EXY_PMA_SIZE            0x800
#define EXY_PMU_PHY_PA          ((uint64_t)EXYNOS_UFS_PMU_PHY_PA)   /* ufs-phy-sys: PMU UFS_PHY_CONTROL, bit 0 the isolation bypassed */
#define EXY_SYSREG_COH_PA       ((uint64_t)EXYNOS_UFS_SYSREG_COH_PA)   /* ufs-io-coherency: SYSREG_FSYS0, bits 8-9 */
#define EXY_SYSREG_COH_BITS     EXYNOS_UFS_EXY_SYSREG_COH_BITS
#define UNIP_COMP_VERSION       0x0000
#define UNIP_COMP_INFO          0x0004
#define UNIP_LINKSTARTUP_CNF    0x7854
#define UNIP_H8_ENTER_IND       0x7868
#define UNIP_H8_EXIT_IND        0x7878
#define UNIP_PWR_IND            0x78ec
#define PMA_TRSV(reg, lane)     ((reg) + 0x140u * (lane))
#define PMA_CDR_AFC             0x1fc           /* bit 6: the lane's CDR has locked (the calibration's wait) */
#define PMA_CDR_AFC_DONE        0x40u

static uint32_t exy_nexus_at_start;

static uint32_t
exy_peek(uint64_t pa)
{
	vm_offset_t va = ml_io_map((vm_offset_t)(pa & ~(uint64_t)PAGE_MASK), PAGE_SIZE);

	return va == 0 ? 0xdeadbeef : *(volatile uint32_t *)(va + (pa & PAGE_MASK));
}

/*
 * The look (ufs_native_step=1 and beyond): the power, reset, clocks and coherency the controller needs
 * and UEFI set up, read and compared with what the S9's kernel sets. The link (2 and beyond): UniPro's own
 * results of the last link startup and power mode change, and the M-PHY's PMA as the
 * calibration for HS-G3 on two lanes leaves it. Nothing is written: a block whose clock
 * CLKSTOP_CTRL says is stopped is not read at all (the S9's kernel ungates the PMA's APB clock
 * around every access to it, ufs-exynos.h phy_pma_readl; this kernel does not), it is said so.
 */
const char *
exynos_look(bool link)
{
	uint32_t pmu = exy_peek(EXY_PMU_PHY_PA), coh = exy_peek(EXY_SYSREG_COH_PA);
	uint32_t gpio = vs_read(EXY_GPIO_OUT), stop = vs_read(EXY_CLKSTOP_CTRL), force = vs_read(EXY_FORCE_HCS);
	uint32_t cnt = vs_read(EXY_1US_TO_CNT_VAL), v2p1 = vs_read(EXY_V2P1_CTRL);

	if (!link) {
		hc_say("ufs: own: exynos: PMU UFS_PHY_CONTROL %08x (isolation %s), SYSREG_FSYS0 coherency %08x (bits 8-9 %s), "
		    "GPIO_OUT %08x (the device %s), CLKSTOP_CTRL %08x, FORCE_HCS %08x, UFS_ACG_DISABLE %08x, IOP_ACG_DISABLE %08x, "
		    "MPHY_REFCLK_SEL %08x, 1US_TO_CNT %u (%u MHz), V2P1_CTRL %08x, vendor IS %08x\n", pmu,
		    (pmu & 1) ? "bypassed: the PHY is on" : "ON: THE PHY IS OFF", coh, (coh & EXY_SYSREG_COH_BITS) ==
		    EXY_SYSREG_COH_BITS ? "set: coherent" : "NOT SET", gpio, (gpio & 1) ? "out of reset" : "HELD IN RESET", stop,
		    force, vs_read(EXY_UFS_ACG_DISABLE), vs_read(EXY_IOP_ACG_DISABLE), vs_read(EXY_MPHY_REFCLK_SEL),
		    cnt & 0x3ff, cnt & 0x3ff, v2p1, vs_read(EXY_VENDOR_IS));
		if ((pmu & 1) == 0) {
			return "the PHY is isolated (PMU UFS_PHY_CONTROL bit 0 clear): UEFI has not powered it";
		}
		if ((gpio & 1) == 0) {
			return "the UFS device is held in reset (HCI_GPIO_OUT bit 0 clear)";
		}
		if (stop & (EXY_CLKSTOP_UNIPRO_MCLK | EXY_CLKSTOP_REFCLK)) {
			return "UniPro's main clock or the reference clock is stopped (CLKSTOP_CTRL)";
		}
		return NULL;
	}

	if (stop & EXY_CLKSTOP_UNIPRO_PCLK) {
		hc_say("ufs: own: exynos: UniPro at %llx not read: its APB clock is stopped (CLKSTOP_CTRL %08x)\n", EXY_UNIPRO_PA,
		    stop);
	} else {
		vm_offset_t u = ml_io_map((vm_offset_t)EXY_UNIPRO_PA, EXY_UNIPRO_SIZE);

		if (u != 0) {
#define UNIP(r) (*(volatile uint32_t *)(u + (r)))
			hc_say("ufs: own: exynos: UniPro at %llx: COMP_VERSION %08x, COMP_INFO %08x; results of the last "
			    "DME_LINKSTARTUP %x (0: success), hibernate enter %x, exit %x, power mode change %x (1, PWR_LOCAL: "
			    "success)\n", EXY_UNIPRO_PA, UNIP(UNIP_COMP_VERSION), UNIP(UNIP_COMP_INFO),
			    UNIP(UNIP_LINKSTARTUP_CNF), UNIP(UNIP_H8_ENTER_IND), UNIP(UNIP_H8_EXIT_IND), UNIP(UNIP_PWR_IND));
#undef UNIP
		}
	}
	if (stop & EXY_CLKSTOP_MPHY_APB) {
		hc_say("ufs: own: exynos: the PHY's PMA at %llx not read: its APB clock is stopped (CLKSTOP_CTRL %08x)\n",
		    EXY_PMA_PA, stop);
	} else {
		vm_offset_t m = ml_io_map((vm_offset_t)EXY_PMA_PA, EXY_PMA_SIZE);

		for (uint32_t lane = 0; m != 0 && lane < 2; lane++) {
#define PMA(r) (*(volatile uint32_t *)(m + PMA_TRSV(r, lane)) & 0xff)
			uint32_t c8 = PMA(0xc8), r120 = PMA(0x120), r128 = PMA(0x128), r134 = PMA(0x134), afc = PMA(PMA_CDR_AFC);
#undef PMA
			bool hs3 = c8 == 0xbc && r120 == 0xc0 && r128 == 0x00 && r134 == 0x63;

			hc_say("ufs: own: exynos: PMA lane %u: TRSV C8 %02x, 120 %02x, 128 %02x, 134 %02x (%s), CDR AFC %02x (%s)\n",
			    lane, c8, r120, r128, r134, hs3 ? "HS-G3's calibration on two lanes" : c8 == 0x40 ? "PWM's calibration" :
			    "NOT the calibration of HS-G3 on two lanes", afc, (afc & PMA_CDR_AFC_DONE) ? "locked" : "NOT LOCKED");
		}
	}
	return NULL;
}

const char *
exynos_adopt(void)
{
	uint32_t tx = vs_read(EXY_TXPRDT_ENTRY_SIZE), rx = vs_read(EXY_RXPRDT_ENTRY_SIZE);
	uint32_t rst = vs_read(EXY_SW_RST);

	exy_nexus_at_start = vs_read(EXY_UTRL_NEXUS_TYPE);
	hc_say("ufs: own: exynos: TXPRDT_ENTRY_SIZE %08x, RXPRDT_ENTRY_SIZE %08x, UTRL_NEXUS_TYPE %08x, UTMRL_NEXUS_TYPE %08x, "
	    "SW_RST %08x, DATA_REORDER %08x, AXIDMA_RWDATA_BURST_LEN %08x, CLKSTOP_CTRL %08x, FORCE_HCS %08x\n", tx, rx,
	    exy_nexus_at_start, vs_read(EXY_UTMRL_NEXUS_TYPE), rst, vs_read(EXY_DATA_REORDER), vs_read(EXY_AXIDMA_BURST),
	    vs_read(EXY_CLKSTOP_CTRL), vs_read(EXY_FORCE_HCS));
	if (EXY_PRDT_SIZE(tx) != 12 || EXY_PRDT_SIZE(rx) != 12) {
		return "the PRDT entry size registers are not the 12 the S9's own kernel sets";
	}
	if (rst & 3) {
		return "UniPro or the link is held in software reset (HCI_SW_RST)";
	}
	return NULL;
}

/* the slot's nexus type: one for a SCSI command, zero for a query or NOP (hc_lock held, interrupts off) */
void
exynos_nexus(uint32_t slot, bool scsi)
{
	uint32_t v = vs_read(EXY_UTRL_NEXUS_TYPE), bit = 1u << slot;

	if (((v & bit) != 0) != scsi) {
		vs_write(EXY_UTRL_NEXUS_TYPE, scsi ? v | bit : v & ~bit);
	}
}

void
exynos_give_back(void)
{
	vs_write(EXY_UTRL_NEXUS_TYPE, exy_nexus_at_start);
}
