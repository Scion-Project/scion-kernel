/*
 * hakios.ufshc_lga.c: the Tensor G5's (Pixel 10's) host: its top registers looked at, the initiator id set in every command; its bring-up from nothing is hakios.ufshc.lga.h, included by hakios.ufshc.c.
 */
#include "hakios.ufshc_internal.h"

/* ---- the Tensor G5's host (ufs_native_soc=lga): ufs-regs-gen.h's offsets, read and never written ---- */

#define LGA_CONFIG              0x300           /* QT 0: single doorbell, 1: multi circular queue; DW2PRDTEN 2 */
#define LGA_CONFIG_QT           (1u << 0)
#define LGA_CONFIG_DW2PRDTEN    (1u << 2)
#define LGA_MCQCONFIG           0x380
#define LGA_TOP_VERSION         0x000
#define LGA_TOP_CARD_DET        0x004
#define LGA_TOP_ENC_STAT        0x008           /* the inline encryption's known-answer test */
#define LGA_ENC_KAT_DONE        (1u << 4)
#define LGA_ENC_KAT_FAIL        0xfu
#define LGA_TOP_PWR_CTRL        0x100           /* 17:16 SRAM_BYPASS, 19:18 SRAM_BOOTLOAD_BYPASS: the M-PHY firmware's source */
#define LGA_TOP_REXT_CTRL       0x110
#define LGA_TOP_AWUSER_VC       0x200           /* Google sets 1 in AWUSER (2:0) and ARUSER (10:8): its TODO b/413175647 */
#define LGA_TOP_PHYCLK_SEL      0x208
#define LGA_TOP_CFG_CLKSEL      0x210
#define LGA_TOP_MPHY_CFG        0x214

const char *
lga_look(bool link)
{
	uint32_t cfg = hc_read(LGA_CONFIG), pwr = vs_read(LGA_TOP_PWR_CTRL), vc = vs_read(LGA_TOP_AWUSER_VC),
	    enc = vs_read(LGA_TOP_ENC_STAT);

	if (link) {
		return NULL;
	}
	hc_say("ufs: own: lga: top: VERSION %08x CARD_DET %08x ENC_STAT %08x PWR_CTRL %08x (M-PHY firmware: %s) REXT_CTRL %08x "
	    "AWUSER_VC %08x (AWUSER %u, ARUSER %u; Google's driver sets 1 and 1) PHYCLK_SEL %08x CFG_CLKSEL %08x MPHY_CFG %08x; "
	    "host: CONFIG %08x MCQCONFIG %08x\n", vs_read(LGA_TOP_VERSION), vs_read(LGA_TOP_CARD_DET), enc,
	    pwr, ((pwr >> 16) & 3) == 3 && ((pwr >> 18) & 3) == 3 ? "the PHY's ROM" : ((pwr >> 16) & 3) == 0 &&
	    ((pwr >> 18) & 3) == 3 ? "the patched SRAM image (Google's mode 2)" : "neither of Google's two", vs_read(LGA_TOP_REXT_CTRL),
	    vc, vc & 7, (vc >> 8) & 7, vs_read(LGA_TOP_PHYCLK_SEL), vs_read(LGA_TOP_CFG_CLKSEL), vs_read(LGA_TOP_MPHY_CFG), cfg,
	    hc_read(LGA_MCQCONFIG));
	hc_say("ufs: own: lga: the encryption's self-test: %s, failures %x\n", enc & LGA_ENC_KAT_DONE ? "done" : "NOT DONE",
	    enc & LGA_ENC_KAT_FAIL);
	if (cfg & LGA_CONFIG_QT) {
		return "the host is in multi circular queue mode (CONFIG.QT): this driver uses the single doorbell only";
	}
	if (cfg & LGA_CONFIG_DW2PRDTEN) {
		return "CONFIG.DW2PRDTEN is set: a descriptor layout this driver does not know";
	}
	return NULL;
}

/* the encryption engine tests itself with a slot that has no key: before it says it is right, no key goes in */
const char *
lga_encrypt_ready(void)
{
	return (vs_read(LGA_TOP_ENC_STAT) & (LGA_ENC_KAT_DONE | LGA_ENC_KAT_FAIL)) == LGA_ENC_KAT_DONE ? NULL :
	       "the encryption engine's self-test is not done, or failed";
}

/* initiator id 1 (the high nibble of the UPIU's byte 4) in every command, as Google's driver sets it on this host */
void
lga_nexus(uint32_t slot, bool scsi)
{
	volatile uint8_t *upiu = (volatile uint8_t *)hc_slots[slot].ucd;

	(void)scsi;
	upiu[4] = (upiu[4] & 0x0f) | 0x10;
}
