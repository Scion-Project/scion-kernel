/*
 * hakios.ufshc.c: own mode's probe and the SoCs' descriptions: the controller found, checked as UEFI left it, this kernel's list put in, the device woken and its logical units found.
 */
#include "hakios.ufshc_internal.h"
#include "hakios.ufshc.lga.h"
#include "hakios.ufs_guard_frankel.h"

const struct ufshc_soc hc_socs[] = {
	{
		.name = "pci", .may_enable = true, .prd_entry = 16, .prd_max = 256u << 10,
		.rsp_offset = 512, .rsp_length = 512, .prdt_offset = 1024, .slot_buffer = SLOT_BUFFER_DEFAULT,
		.default_step = 5,
	},
	{
		.name = "sm7325", .pa = 0x1d84000, .size = UFSHC_SIZE, .prd_entry = 16, .prd_max = 256u << 10,
		.rsp_offset = 512, .rsp_length = 512, .prdt_offset = 1024, .slot_buffer = SLOT_BUFFER_DEFAULT,
		.default_step = 5,
	},
#ifdef EXYNOS9810_MEM_UFS_PA            /* (the iOS 27 path's table of the S9's lower bank has no range for UFS: no own mode there) */
	{
		.name = "exynos9810", .pa = UFSHC_EXY_HCI, .size = 0x200, .vs_pa = UFSHC_EXY_VS, .vs_size = 0x200,
		.prdt_bytes = true, .prd_entry = 128, .prd_max = 4096, .rsp_offset = 1024, .rsp_length = 1024,
		.prdt_offset = 2048, .clear_with_ones = true, .dma32 = true, .slot_buffer = 256u << 10,
		.default_step = 1, .dma_lo = 0x80000000ULL, .dma_hi = 0x100000000ULL,
		.carve_pa = UFSHC_S9_MEM_PA, .carve_size = UFSHC_S9_MEM_BYTES, .carve_wc = 512u << 10,
		/*
		 * Four requests at a time. This controller often ends a request without clearing its doorbell bit (UTRCS
		 * and the slot's UTRLCNR bit set instead), which looks like a hang unless the end is read from the descriptor,
		 * as hc_done_sign does. 221,980 reads at 4 in flight, no error; twice to three times the reads a second of
		 * one at a time, and more slots gain nothing: this flash peaks near 460 MB/s. ufs_native_slots=1 goes back.
		 */
		.default_slots = 4, .cnr = true,
		.look = exynos_look, .adopt = exynos_adopt, .nexus = exynos_nexus, .give_back = exynos_give_back,
	},
#endif
	/*
	 * The Pixel 10's (Tensor G5, "google,ufshc" at 0x3C400000), from Google's ufs-google.c, lga/ufs-platform.h and
	 * lga/ufs-regs-gen.h (private/google-modules/soc/rdo/drivers/ufs at 6f689be7fa23, GPL-2.0, facts only) and the lga
	 * device tree. A standard UFSHCI 4.0 host in single doorbell mode (CONFIG.QT 0; its multi circular queue is not
	 * used here), 16-byte PRDT entries, no vendor nexus bit. What differs: 36-bit DMA whatever CAP says
	 * (UFSHCD_ANDROID_QUIRK_36BIT_ADDRESS_DMA); initiator id 1 in every command UPIU
	 * (UFSHCD_ANDROID_QUIRK_SET_IID_TO_ONE, lga only); the SMMUv3 in front of it is identity-mapped by the tree.
	 * Taken as ABL left it, read only but for what its write guard lets through (.guard); or, with ufs_native_cold=1, brought up from nothing (hakios.ufshc.lga.h: the
	 * CPM's power domains, the reset pad, the reference clock, 40 KB of M-PHY firmware). Whether ABL leaves it up, as
	 * Google's kernel assumes, or shuts it down, as PixOS found on the Pixel 6a, is not known for a Pixel 10 booted by fastboot.
	 */
	{
		.name = "lga", .pa = 0x3c400000, .size = 0x1000, .vs_pa = 0x3c410000, .vs_size = 0x504,
		.prd_entry = 16, .prd_max = 256u << 10, .rsp_offset = 512, .rsp_length = 512, .prdt_offset = 1024,
		.slot_buffer = SLOT_BUFFER_DEFAULT, .default_step = 1, .read_only = true, .dma_bits = 36, .h8_exit = true, .crypto_look = true,
		.guard = &ufs_guard_frankel, .retries = 5, .encrypt_ready = lga_encrypt_ready,
		.look = lga_look, .cold = lga_cold, .nexus = lga_nexus,
	},
	/* QEMU's -device ufs with the lga quirks (IID, 36-bit DMA, read only): what a test can check of the entry above */
	{
		.name = "lga-qemu", .may_enable = true, .prd_entry = 16, .prd_max = 256u << 10, .rsp_offset = 512,
		.rsp_length = 512, .prdt_offset = 1024, .slot_buffer = SLOT_BUFFER_DEFAULT, .default_step = 5,
		.read_only = true, .dma_bits = 36, .h8_exit = true, .crypto_look = true,
		.guard = &ufs_guard_frankel, .retries = 5, .cold = lga_cold, .nexus = lga_nexus,
	},
};

/* step: 0, the controller's default unless ufs_native_step= says; 1-5, that unless ufs_native_step= says */
bool
hc_own_probe(const char *name, uint32_t mode, uint32_t step)
{
	uint32_t cap, hcs, hce, is, ie, base, baseu, db, rsr, tm_db, slots = 15, nfree = 0;
	const char *no = NULL;
	uint64_t pa, list_pa, uefi_pa;
	vm_offset_t list;
	bool dma32;

	if (!hc_whitelist_selftest()) {
		return false;
	}
	hc_soc = NULL;
	for (unsigned i = 0; i < sizeof(hc_socs) / sizeof(hc_socs[0]); i++) {
		if (strcmp(name, hc_socs[i].name) == 0) {
#if HAKIOS_SOC_RUNTIME
			if (hc_socs[i].adopt == exynos_adopt && !HAKIOS_SOC_HAS(UFS_HCI_PA)) {
				return false;
			}
#endif
			hc_soc_own = hc_socs[i];
#if HAKIOS_SOC_RUNTIME
			if (hc_soc_own.adopt == exynos_adopt) {
				hc_soc_own.pa = EXYNOS_UFS_HCI_PA;
				hc_soc_own.vs_pa = EXYNOS_UFS_VS_PA;
			}
#endif
			hc_soc = &hc_soc_own;
		}
	}
	if (hc_soc == NULL) {
		hc_soc = SOC_SHARED;
		hc_say("ufs: own: ufs_native_soc=%s: no such controller (pci, sm7325, exynos9810, lga, lga-qemu)\n", name);
		return false;
	}
	hc_slot_buffer = hc_soc->slot_buffer;
	hc_pol.ro |= hc_soc->read_only;         /* (nothing clears it: a SoC marked read only takes no write but one its guard lets through) */
	hc_boot_args();
	hc_guard_start(hc_soc->guard, hc_pol.force_ro);
	/* ufs_native_step=N: own mode goes as far as step N: 1 look, 2 the link, 3 NOP OUT, 4 READ CAPACITY, 5 all (the GPTs) */
	hc_step = step != 0 ? step : hc_soc->default_step;
	PE_parse_boot_argn("ufs_native_step", &hc_step, sizeof(hc_step));
	if (mode == 5 || hc_step < 1) {
		hc_step = 1;
	} else if (hc_step > 5) {
		hc_step = 5;
	}
	hc_say("ufs: own: %s: step %u of 5 (1 look, 2 the link, 3 NOP OUT, 4 READ CAPACITY, 5 the GPTs and the devices)%s\n",
	    hc_soc->name, hc_step, hc_step == hc_soc->default_step ? ", this controller's default" : "");
	if (hc_slot_buffer > hc_soc->prd_max * 64) {
		hc_slot_buffer = hc_soc->prd_max * 64;
	}
	if (hc_soc->pa == 0) {
		pa = hc_pci_find();
	} else {
		pa = hc_soc->pa;
		hc_base = ml_io_map(hc_soc->pa, hc_soc->size);
		if (hc_soc->vs_pa != 0) {
			hc_vs_base = ml_io_map(hc_soc->vs_pa, hc_soc->vs_size);
		}
	}
	if (pa == 0 || hc_base == 0) {
		return false;
	}
	if (hc_soc->cold != NULL) {
		uint32_t cold = 0;

		PE_parse_boot_argn("ufs_native_cold", &cold, sizeof(cold));
		if (cold == 1) {
			no = hc_soc->cold();
			if (no != NULL) {
				hc_not_used(no);
				return false;
			}
			hc_enabled_here = true;
		}
	}
	cap = hc_read(UFSHC_CAP);
	hc_ver = hc_read(UFSHC_VER);
	hcs = hc_read(UFSHC_HCS);
	hce = hc_read(UFSHC_HCE);
	is = hc_read(UFSHC_IS);
	ie = hc_read(UFSHC_IE);
	base = hc_read(UFSHC_UTRLBA);
	baseu = hc_read(UFSHC_UTRLBAU);
	db = hc_read(UFSHC_UTRLDBR);
	rsr = hc_read(UFSHC_UTRLRSR);
	tm_db = hc_read(UFSHC_UTMRLDBR);
	hc_nutrs = CAP_NUTRS(cap);
	dma32 = hc_soc->dma32 || (hc_soc->dma_bits == 0 && (cap & CAP_64AS) == 0);
	hc_say("ufs: own: %s controller at %llx: CAP %08x (%u slots, 64-bit %s), VER %08x, HCE %08x, HCS %08x, IS %08x, "
	    "IE %08x; transfer list %08x:%08x, doorbell %08x, run %08x; task doorbell %08x\n", hc_soc->name, pa, cap, hc_nutrs,
	    (cap & CAP_64AS) ? "yes" : "no", hc_ver, hce, hcs, is, ie, baseu, base, db, rsr, tm_db);
	if (hc_soc->crypto_look) {
		hc_crypto_look(cap);
	}
	uefi_pa = (uint64_t)baseu << 32 | base;

	if (hc_ver < 0x200 || hc_ver >= 0x500) {
		no = "a controller version other than 2.x, 3.x or 4.x";
	} else if (hc_nutrs < 4) {
		no = "fewer than 4 slots";
	} else if (hce & 1) {
		/* as UEFI left it (ShengUfs's checks, the task list's doorbell among them) */
		if ((hcs & (HCS_DP | HCS_UTRLRDY)) != (HCS_DP | HCS_UTRLRDY)) {
			no = "enabled, but no device present or the transfer list not ready";
		} else if (db != 0 || tm_db != 0) {
			no = "a request of UEFI's in flight";
		} else if (is & IS_FATAL) {
			no = "a fatal status";
		} else if (hc_soc->look != NULL && (no = hc_soc->look(false)) != NULL) {
			/* (said) */
		} else if (hc_soc->adopt != NULL) {
			no = hc_soc->adopt();
		}
		if (no == NULL) {
			int verdict = hc_look_uefi(uefi_pa, hc_nutrs);

			if (hc_soc->prdt_bytes && verdict < 0) {
				/*
				 * UEFI's leftovers do not decide (a read of UEFI's can have a table this file misreads): said, and
				 * the layout read -- this driver's own READ of LUN 0's blocks 0-1 against the loader's -- does.
				 */
				hc_soc_own.prd_entry = 16;
				if (hc_layout_ref == NULL && hc_step >= 4) {
					no = "UEFI's own read is not laid out as this driver would lay out its own, and no reference to "
					    "read against";
				} else {
					hc_say("ufs: own: UEFI's leftover read is not laid out as this driver reads it (above): not "
					    "decisive; PRDT entries of 16 bytes, to be proven by the layout read before anything else\n");
				}
			} else if (hc_soc->prdt_bytes && verdict == 0) {
				/*
				 * No read of UEFI's left to tell the entry size by (UEFI reuses its slots): 16 bytes,
				 * the one that is harmless if wrong -- two 16-byte entries (32 bytes) are no whole
				 * 128-byte entry, so a controller on 128 has no entry to write into and the layout
				 * read fails; one on 16 reads. The layout read before anything else decides.
				 */
				hc_soc_own.prd_entry = 16;
				if (hc_layout_ref == NULL && hc_step >= 4) {
					no = "no read of UEFI's to check this driver's layout against, and no reference to read against";
				} else {
					hc_say("ufs: own: no read of UEFI's to check this driver's layout against: PRDT entries of 16 "
					    "bytes, to be proven by the layout read before anything else is read\n");
				}
			} else if (hc_soc->prdt_bytes) {
				hc_say("ufs: own: UEFI's own read agrees with this driver's layout (PRDT entries of %u bytes): the layout "
				    "read checks it once more\n", hc_soc->prd_entry);
			}
		}
	} else if (!hc_soc->may_enable) {
		no = "not enabled, and on this SoC its PHY, clocks and power are UEFI's to set up, not this kernel's";
	}
	if (no != NULL) {
		hc_not_used(no);
		return false;
	}
	if (hc_step == 1) {
		hc_stopped_at = 1;
		hc_say("ufs: own: step 1 done: looked, nothing changed%s; ufs_native_step=2 looks at the link\n", (hce & 1) ? "" :
		    " (it would be enabled here)");
		return false;
	}
	if (hc_step == 2) {
		hc_stopped_at = 2;
		if ((hce & 1) == 0) {
			hc_say("ufs: own: step 2 done: not enabled, so no link to look at, nothing changed; ufs_native_step=3 enables it "
			    "here, starts the link and sends NOP OUT\n");
			return false;
		}
		no = hc_link_look();
		if (no == NULL && hc_soc->look != NULL) {
			no = hc_soc->look(true);
		}
		hc_say("ufs: own: step 2 done: %s%s; nothing changed but DME_GET's own registers (UICCMD, its arguments, IS's UCCS)%s\n",
		    no == NULL ? "the link is up" : "THE LINK IS NOT USABLE: ", no == NULL ? "" : no,
		    no == NULL ? "; ufs_native_step=3 puts this kernel's list in and sends NOP OUT" : "");
		return false;
	}
	if ((hce & 1) == 0) {
		hc_enabled_here = true;
		hc_say("ufs: own: the controller is not enabled (UEFI has no driver for it): enabling it here\n");
		no = hc_enable_from_reset();
		if (no != NULL) {
			hc_not_used(no);
			hc_write(UFSHC_HCE, 0);
			return false;
		}
		uefi_pa = 0;
		rsr = 0;
	}
	hc_loader.uefi_lo = (uint32_t)uefi_pa;
	hc_loader.uefi_hi = (uint32_t)(uefi_pa >> 32);
	hc_uefi_rsr = rsr;
	hc_uefi_ie = hc_read(UFSHC_IE);

	/* the list (a page), the command descriptors, a page for slot 0's data; the slots' buffers */
	hc_ucd_size = (hc_soc->prdt_offset + hc_soc->prd_entry * (hc_slot_buffer / hc_soc->prd_max + 1) + 127) & ~127u;
	list = hc_dma_alloc(PAGE_SIZE + SLOTS * hc_ucd_size + PAGE_SIZE, &list_pa, dma32, false);
	if (list == 0) {
		hc_not_used(dma32 ? "no memory for the list below 4 GB" : "no memory for the list");
		return false;
	}
	if (hc_soc->default_slots != 0) {
		slots = hc_soc->default_slots;
	}
	PE_parse_boot_argn("ufs_native_slots", &slots, sizeof(slots));
	if (slots < 1 || slots > 15) {
		slots = 15;
	}
	hc_mode = HC_OWN;
	hc_list_lo = (uint32_t)list_pa;
	hc_list_hi = (uint32_t)(list_pa >> 32);
	hc_free = 0;
	for (uint32_t i = 0; i < SLOTS; i++) {
		struct hc_slot *s = &hc_slots[i];
		vm_offset_t ucd = list + PAGE_SIZE + i * hc_ucd_size;

		s->number = i;
		s->utrd = (volatile uint32_t *)(list + 32 * i);
		s->ucd = (volatile uint32_t *)ucd;
		s->ucd_pa = list_pa + (ucd - list);
		if (i == SLOT_CONTROL) {
			s->data = (uint8_t *)(list + PAGE_SIZE + SLOTS * hc_ucd_size);
			s->data_pa = list_pa + PAGE_SIZE + SLOTS * hc_ucd_size;
			s->data_size = PAGE_SIZE;
		} else if (i % 2 == 0 && i < hc_nutrs && nfree < slots) {
			vm_offset_t data = hc_dma_alloc(hc_slot_buffer, &s->data_pa, dma32, true);

			if (data == 0) {
				hc_say("ufs: own: no memory for slot %u's buffer: %u slots it is\n", i, nfree);
				break;
			}
			s->data = (uint8_t *)data;
			s->data_size = hc_slot_buffer;
			hc_free |= 1u << i;
			nfree++;
		}
	}
	hc_nslots = nfree;
	if (nfree == 0) {
		hc_not_used("no slots");
		hc_mode = HC_NONE;
		return false;
	}
	FlushPoC_DcacheRegion(list, PAGE_SIZE + SLOTS * hc_ucd_size + PAGE_SIZE);

	/* UEFI's list out, this kernel's in (interrupts masked: completions are polled) */
	hc_is_in = hc_read(UFSHC_IS);
	hc_cnr_in = hc_read(UFSHC_UTRLCNR);
	hc_iacr_in = hc_read(UFSHC_UTRIACR);
	if (hc_own_list_in != NULL) {
		/* (ufs=3) the loader's page says so before the controller does: the loader asks UEFI for nothing now */
		*hc_own_list_in = 1;
		__asm__ volatile ("dsb sy" ::: "memory");
	}
	hc_write(UFSHC_IE, 0);
	if (rsr & 1) {
		hc_write(UFSHC_UTRLRSR, 0);
		if (!hc_poll(UFSHC_UTRLRSR, 1, 0, 100)) {
			hc_write(UFSHC_IE, hc_uefi_ie);
			hc_write(UFSHC_UTRLRSR, 1);
			strlcpy(hc_take_why, "UEFI's list did not stop", sizeof(hc_take_why));
			hc_say("ufs: own: not used: UEFI's list did not stop (run %08x, list %08x:%08x now)\n",
			    hc_read(UFSHC_UTRLRSR), hc_read(UFSHC_UTRLBAU), hc_read(UFSHC_UTRLBA));
			if (hc_own_list_in != NULL && hc_read(UFSHC_UTRLBA) == (uint32_t)uefi_pa &&
			    hc_read(UFSHC_UTRLBAU) == (uint32_t)(uefi_pa >> 32) && (hc_read(UFSHC_UTRLRSR) & 1)) {
				*hc_own_list_in = 0;    /* never left UEFI's: the loader may go on */
			}
			hc_mode = HC_NONE;
			return false;
		}
	}
	hc_write(UFSHC_UTRLBA, hc_list_lo);
	hc_write(UFSHC_UTRLBAU, hc_list_hi);
	if (hc_read(UFSHC_UTRLBA) != hc_list_lo || hc_read(UFSHC_UTRLBAU) != hc_list_hi) {
		no = "the controller did not take this list's address";
	} else {
		hc_write(UFSHC_IS, hc_read(UFSHC_IS) & ~IS_FATAL);      /* (fatal bits, were there any, would stay as evidence) */
		hc_write(UFSHC_UTRLRSR, 1);
		if (!hc_poll(UFSHC_UTRLRSR, 1, 1, 100) || !hc_poll(UFSHC_HCS, HCS_UTRLRDY, HCS_UTRLRDY, 100)) {
			no = "this list did not start";
		}
	}
	if (no != NULL) {
		struct hc_put_back_result r;

		hc_not_used(no);
		hc_put_back(&r);
		hc_put_back_print("undoing", &r, false);
		hc_mode = HC_NONE;
		return false;
	}
	hc_in = true;
	hc_usable = true;
	hc_switch_in_count++;
	hc_say("ufs: own: list %08x:%08x in (UEFI's %08x:%08x %s), IE %08x masked\n", hc_list_hi, hc_list_lo,
	    hc_loader.uefi_hi, hc_loader.uefi_lo, hc_enabled_here ? "none: enabled here" : "kept, to be put back", hc_uefi_ie);
	hc_say("ufs: own: %u slots of %u KB, command descriptors of %u bytes, PRDT entries of %u bytes and %u KB at most, "
	    "offsets in %s%s\n", nfree, hc_slot_buffer >> 10, hc_ucd_size, hc_soc->prd_entry, hc_soc->prd_max >> 10,
	    hc_soc->prdt_bytes ? "bytes" : "dwords", dma32 ? ", all below 4 GB" : "");

	if (hc_soc->dma_bits != 0) {
		uint64_t limit = 1ULL << hc_soc->dma_bits;

		for (uint32_t i = 0; i < SLOTS; i++) {
			struct hc_slot *s = &hc_slots[i];

			if (s->ucd_pa + hc_ucd_size > limit || (s->data != NULL && s->data_pa + s->data_size > limit)) {
				hc_not_used("memory above the controller's DMA range");
				hc_off();
				return false;
			}
		}
	}
	if (hc_soc->h8_exit && !hc_enabled_here) {
		uint32_t on = 0;

		/* ufs_native_h8exit=1: the Pixel 10's host: the link out of Hibern8 before NOP OUT (off by default; where ABL's shutdown left it) */
		PE_parse_boot_argn("ufs_native_h8exit", &on, sizeof(on));
		if (on) {
			int e = hc_h8_exit();

			hc_say("ufs: own: DME_HIBERNATE_EXIT: %s (%d)\n", e == 0 ? "the link is out of Hibern8" : "refused or failed: "
			    "not in Hibern8, or not to be got out of it this way", e);
		}
	}

	/* the device: NOP OUT first (ShengUfs), then, if the controller was enabled here, fDeviceInit */
	hc_pol.control = true;
	hc_pol.read_luns = 0;
	{
		int e = EIO;

		for (int tries = 0; tries < 20 && e != 0 && !hc_dead; tries++) {
			e = hc_nop();
			if (e != 0) {
				IOSleep(10);
			}
		}
		if (e != 0) {
			hc_not_used("the device does not answer NOP OUT");
			hc_off();
			return false;
		}
		hc_say("ufs: own: NOP IN: the device answers through this kernel's list\n");
	}
	if (hc_step == 3) {
		return hc_stop_here(3, "ufs_native_step=4 asks the device's units their capacity");
	}
	if (hc_enabled_here) {
		uint32_t flag = 1;

		hc_pol.device_init = true;
		(void)hc_query(QUERY_WRITE, QOP_SET_FLAG, QFLAG_DEVICE_INIT, 0, NULL, NULL, NULL);
		hc_pol.device_init = false;
		for (int tries = 0; tries < 1000 && (flag & 0xff) != 0; tries++) {
			if (hc_query(QUERY_READ, QOP_READ_FLAG, QFLAG_DEVICE_INIT, 0, &flag, NULL, NULL) != 0) {
				break;
			}
			if ((flag & 0xff) != 0) {
				IOSleep(1);
			}
		}
		hc_say("ufs: own: fDeviceInit set, %s\n", (flag & 0xff) == 0 ? "and the device has finished" : "NOT FINISHED");
	}
	{
		uint32_t power = 0;

		if (hc_query(QUERY_READ, QOP_READ_ATTR, QATTR_POWER_MODE, 0, &power, NULL, NULL) == 0) {
			hc_say("ufs: own: bCurrentPowerMode %02x%s\n", power & 0xff, (power & 0xff) == POWER_ACTIVE ? " (active)" :
			    ": waking it (START STOP UNIT, ACTIVE, to the device's unit)");
			if ((power & 0xff) != POWER_ACTIVE) {
				static const uint8_t ssu[6] = { 0x1b, 0, 0, 0, 0x10, 0 };

				(void)hc_scsi0(LUN_DEVICE, ssu, sizeof(ssu), 0, NULL, "START STOP UNIT", false);
				IOSleep(50);
			}
		}
	}
	if (hc_soc->prdt_bytes && !hc_enabled_here) {
		const char *why = hc_layout_read();

		if (why != NULL) {
			hc_not_used(why);
			hc_off();
			return false;           /* (hc_mode HC_OWN: the caller gives UEFI's list back, ufshc_release) */
		}
	}
	hc_find_units();
	{
		uint32_t mask = 0;

		for (uint8_t lun = 0; lun < UFSHC_LUNS; lun++) {
			if (hc_units[lun].present && hc_units[lun].block_size == BLOCK) {
				mask |= 1u << lun;
			}
		}
		hc_pol.read_luns = mask;
		if (mask == 0) {
			hc_say("ufs: own: no logical unit to read\n");
		}
	}
	if (hc_step == 4 && !hc_dead) {
		return hc_stop_here(4, "ufs_native_step=5 reads LBA 0 and each unit's GPT and makes the devices");
	}
	return !hc_dead;
}
