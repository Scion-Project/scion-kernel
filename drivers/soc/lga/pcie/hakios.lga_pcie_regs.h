/*
 * The registers of the Tensor G5's PCIe glue around its DesignWare core: the two small blocks the device tree calls
 * "top" and "sii". Only what hakios.lga_pcie_seq.h uses. The core's own registers are in hakios.dwc_pcie_regs.h.
 *
 * Sources: offsets and bits are facts read from Google's GPL-2.0 driver for the port (pcie-google.c); none of its
 * code is here.
 */
#ifndef _HAKIOS_LGA_PCIE_REGS_H_
#define _HAKIOS_LGA_PCIE_REGS_H_

/* top */
#define LGA_PCIE_PHY_CFG1               0x00
#define   LGA_PCIE_PG_MODE_EN           (1u << 0)
#define   LGA_PCIE_SRAM_EXT_LD_DONE     (1u << 23)      /* the PHY's firmware is as the kernel wants it: go on */
#define LGA_PCIE_PHY_STATUS1            0x10
#define   LGA_PCIE_SRAM_INIT_DONE       (1u << 2)       /* the PHY has copied its ROM's firmware into its RAM */
#define LGA_PCIE_CTL_CFG1               0x14
#define   LGA_PCIE_LTSSM_ENABLE         (1u << 0)
#define LGA_PCIE_CTL_STATUS1            0x18
#define   LGA_PCIE_LTSSM_STATE(x)       ((x) & 0x3fu)
#define   LGA_PCIE_SMLH_LINKUP          (1u << 6)
#define   LGA_PCIE_RDLH_LINKUP          (1u << 7)
#define   LGA_PCIE_LINKUP               (LGA_PCIE_SMLH_LINKUP | LGA_PCIE_RDLH_LINKUP)
#define LGA_PCIE_AXI_QOS                0x24
#define   LGA_PCIE_AW_VC_MASK           0x07u
#define   LGA_PCIE_AR_VC_MASK           0x38u
#define   LGA_PCIE_VC(aw, ar)           (((aw) & 7u) | (((ar) & 7u) << 3))
#define LGA_PCIE_RESET_STATUS           0x38
#define LGA_PCIE_PIPE_COMMON_STATUS     0x70

/* sii */
#define LGA_PCIE_PM_STATE               0x28

#endif /* _HAKIOS_LGA_PCIE_REGS_H_ */
