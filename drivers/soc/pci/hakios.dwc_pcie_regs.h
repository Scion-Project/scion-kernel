/*
 * The registers of Synopsys's DesignWare PCIe core that every root complex built on it has: the port logic in its own
 * configuration space (DBI) and the address translation unit (iATU), in both of the layouts the core is delivered
 * with. Numbers only. The glue around the core (resets, the PHY, how the link is started and read) is each SoC's.
 *
 *   the iATU, "unrolled"  a block of its own, 0x200 a region: outbound at +0, inbound at +0x100 (Tensor G5: "atu")
 *   the iATU, "viewport"  one region at a time behind an index, in DBI at 0x900 (Exynos 9810)
 *
 * Sources: the register names and offsets are Synopsys's, as the core's users publish them (the DesignWare Cores PCI
 * Express databook's port logic chapter; Linux's pcie-designware.h and U-Boot's pcie_dw_common.h read for the numbers,
 * no code taken).
 */
#ifndef _HAKIOS_DWC_PCIE_REGS_H_
#define _HAKIOS_DWC_PCIE_REGS_H_

#include <stdint.h>

/* port logic, in DBI */
#define DWC_PORT_LINK_CTRL              0x710
#define   DWC_PORT_LINK_DLL_EN          (1u << 5)
#define   DWC_PORT_LINK_MODE_MASK       (0x3fu << 16)
#define   DWC_PORT_LINK_MODE(lanes)     ((uint32_t)(2 * (lanes) - 1) << 16)    /* 1, 2, 4, 8 lanes: 1, 3, 7, 15 */
#define DWC_PORT_DEBUG1                 0x72c
#define   DWC_DEBUG1_LINK_UP            (1u << 4)
#define   DWC_DEBUG1_IN_TRAINING        (1u << 29)
#define DWC_VC0_P_RX_Q_CTRL             0x748
#define   DWC_VC0_P_DATA_CREDIT_MASK    0xfffu
#define DWC_LINK_WIDTH_SPEED_CTRL       0x80c
#define   DWC_NUM_LANES_MASK            (0x1fu << 8)
#define   DWC_NUM_LANES(lanes)          ((uint32_t)(lanes) << 8)
#define   DWC_SPEED_CHANGE              (1u << 17)
#define DWC_GEN3_RELATED                0x890
#define   DWC_GEN3_EQ_DISABLE           (1u << 16)          /* generation 3 and 4, for all its name says */
#define DWC_MISC_CONTROL_1              0x8bc
#define   DWC_DBI_RO_WR_EN              (1u << 0)           /* the read-only fields of the header writable */

/* the iATU's registers, from a region's base (unrolled) or from the viewport's first register */
#define DWC_ATU_CTRL1                   0x00
#define   DWC_ATU_TYPE_MEM              0x0
#define   DWC_ATU_TYPE_CFG0             0x4                 /* to the function right below the root port */
#define   DWC_ATU_TYPE_CFG1             0x5                 /* to anything further down */
#define DWC_ATU_CTRL2                   0x04
#define   DWC_ATU_ENABLE                (1u << 31)
#define DWC_ATU_LOWER_BASE              0x08
#define DWC_ATU_UPPER_BASE              0x0c
#define DWC_ATU_LIMIT                   0x10
#define DWC_ATU_LOWER_TARGET            0x14
#define DWC_ATU_UPPER_TARGET            0x18

#define DWC_ATU_UNROLL_REGION           0x200               /* a region's block; outbound at +0 */
#define DWC_ATU_VIEWPORT                0x900               /* in DBI: the region's index, outbound with bit 31 clear */
#define DWC_ATU_VIEWPORT_REGS           0x904               /* in DBI: DWC_ATU_CTRL1 of the region chosen */

/* a configuration request's target, as the iATU's target address carries it */
#define DWC_CFG_TARGET(bus, dev, fn)    (((uint32_t)(bus) << 24) | ((uint32_t)(dev) << 19) | ((uint32_t)(fn) << 16))

/* of the PCI Express capability, from its offset */
#define DWC_EXP_LNKCAP                  0x0c                /* 3:0 the highest speed */
#define DWC_EXP_LNKCTL                  0x10                /* with LNKSTA in the upper half */
#define   DWC_EXP_LNKCTL_RETRAIN        (1u << 5)
#define   DWC_EXP_LNKSTA_SPEED(w)       (((w) >> 16) & 0xf)
#define   DWC_EXP_LNKSTA_WIDTH(w)       (((w) >> 20) & 0x3f)
#define   DWC_EXP_LNKSTA_TRAINING       (1u << (16 + 11))
#define DWC_EXP_LNKCTL2                 0x30                /* 3:0 the target speed */

#endif /* _HAKIOS_DWC_PCIE_REGS_H_ */
