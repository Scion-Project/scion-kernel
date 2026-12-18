/*
 * hakios.ufshc_own.c: own mode (ufs_native=4): UEFI's descriptors looked at, DMA memory, taking the controller for ufs=3 and giving it back, the end of a run.
 */
#include "hakios.ufshc_internal.h"

vm_offset_t hc_base;                          /* the registers */
vm_offset_t hc_vs_base;                       /* the vendor's */
const struct ufshc_soc *hc_soc = SOC_SHARED;
struct ufshc_soc hc_soc_own;             /* own mode: the SoC's, with what UEFI's own read showed */
bool hc_qemu_ufs;                        /* the controller is QEMU's -device ufs (1b36:0013): see hc_scsi_result */
int hc_mode;
struct ufshc_loader hc_loader;
uint32_t hc_list_lo, hc_list_hi;         /* this kernel's list's address */
struct hc_slot hc_slots[SLOTS];
uint32_t hc_ucd_size;                    /* own mode: bytes of a command descriptor */
uint32_t hc_nslots;                      /* the slots that carry reads (and writes) */
uint32_t hc_free;                        /* bit i: hc_slots[i] free */
uint32_t hc_slot_buffer = SLOT_BUFFER_DEFAULT;
struct hc_policy hc_pol = { .read_luns = 1 };    /* LUN 0, until hakios.ufs.c says */
bool hc_direct;                                  /* ufs=3: every line said into the loader's log as well */
volatile uint32_t *hc_own_list_in;               /* ufs=3: the loader's page's "the kernel's list is in" */
bool hc_usable;
uint32_t hc_leave;                       /* ufs_native_leave=1 (a test): the list left in at the end, for the loader */
volatile bool hc_in, hc_closed, hc_dead;
uint32_t hc_is_in, hc_cnr_in, hc_iacr_in; /* IS, UTRLCNR, UTRIACR when this kernel's list went in */
uint64_t hc_requests, hc_errors, hc_bytes, hc_wait_us, hc_refused, hc_most_in_flight, hc_proofs;
uint64_t hc_switch_in_count, hc_switch_out_count;
uint32_t hc_in_flight;
uint64_t hc_polls, hc_slot_waits, hc_slot_wait_ticks, hc_lock_ticks, hc_flight_hist[6];
uint32_t hc_nutrs, hc_ver;
bool hc_enabled_here, hc_dirty;
uint32_t hc_uefi_ie, hc_uefi_rsr;
struct ufshc_unit hc_units[UFSHC_LUNS];
uint32_t hc_step = 5, hc_stopped_at;     /* ufs_native_step=: how far own mode goes; where it stopped as asked */
uint64_t hc_writes, hc_write_bytes, hc_protocol_errors;
char hc_take_why[160];                   /* ufs=3: why own mode was not taken (ufshc_take_why) */
const uint8_t *hc_layout_ref;            /* ufs=3: the loader's blocks 0.. of its unit 0 (ufshc_take) */
uint32_t hc_layout_ref_blocks;
LCK_GRP_DECLARE(hc_lck_grp, "hakios-ufshc");
LCK_MTX_DECLARE(hc_lock, &hc_lck_grp);
SYSCTL_DECL(_kern_hakios);
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_native_requests, CTLFLAG_RD | CTLFLAG_LOCKED, &hc_requests,
    "reads and writes this kernel's own UFS driver has had answered");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_native_errors, CTLFLAG_RD | CTLFLAG_LOCKED, &hc_errors,
    "reads and writes of this kernel's own UFS driver that failed");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_native_bytes, CTLFLAG_RD | CTLFLAG_LOCKED, &hc_bytes,
    "bytes this kernel's own UFS driver has read and written");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_native_wait_us, CTLFLAG_RD | CTLFLAG_LOCKED, &hc_wait_us,
    "microseconds spent waiting for the controller, summed over the reads");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_native_refused, CTLFLAG_RD | CTLFLAG_LOCKED, &hc_refused,
    "commands the whitelist refused (there should never be one but the self test's)");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_native_most_in_flight, CTLFLAG_RD | CTLFLAG_LOCKED, &hc_most_in_flight,
    "the most reads this kernel's own UFS driver has had in flight at once");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_native_writes, CTLFLAG_RD | CTLFLAG_LOCKED, &hc_writes,
    "own mode: writes into the partition ufs_native_write= names");
SYSCTL_QUAD(_kern_hakios, OID_AUTO, ufs_native_write_bytes, CTLFLAG_RD | CTLFLAG_LOCKED, &hc_write_bytes,
    "own mode: bytes written into the partition ufs_native_write= names");
char hc_kept[KEPT_LINES][LINE];
uint32_t hc_kept_count;

/*
 * ufs=3: own mode on the SoC named, as far as step (5: all), with the loader's page told
 * (list_in) before this kernel's list goes into the controller and after UEFI's is back.
 */

bool
ufshc_take(const char *soc, uint32_t step, volatile uint32_t *list_in, const uint8_t *ref, uint32_t ref_blocks)
{
	hc_own_list_in = list_in;
	hc_layout_ref = ref;
	hc_layout_ref_blocks = ref_blocks;
	hc_take_why[0] = 0;
	return hc_own_probe(soc, 4, step);
}

/*
 * ufs=3, the way back to the loader within a run: nothing more sent, what is in flight waited
 * for (or cleared), UEFI's list, interrupt enable and nexus types put back and read back. true
 * only if UEFI's list is in again and running as it was: only then may the loader be asked.
 */
bool
ufshc_release(const char *why)
{
	struct hc_put_back_result r;

	if (hc_mode != HC_OWN) {
		return hc_own_list_in == NULL || *hc_own_list_in == 0;
	}
	lck_mtx_lock(&hc_lock);
	hc_closed = true;               /* nothing more taken from here on */
	wakeup(&hc_free);
	lck_mtx_unlock(&hc_lock);
	for (uint64_t t = mach_absolute_time(); hc_in_flight != 0 && hc_us_since(t) < 2000000;) {
		IOSleep(1);
	}
	hc_put_back(&r);
	hc_put_back_print(why, &r, false);
	hc_in = false;
	hc_usable = false;
	hc_mode = HC_NONE;
	hc_off();
	if (!r.ok || r.db != 0) {
		hc_say("ufs: nufs: %s: UEFI's list NOT back as it was: the loader must not be asked (it refuses anyway)\n", why);
		return false;
	}
	return true;
}

/*
 * UEFI's own descriptors, read: each slot of its list that holds one, its UPIU, and for a read
 * whether its PRD table is laid out the way the SoC's facts say this driver must lay out its own
 * (offsets in bytes or dwords; entries of prd_entry bytes whose lengths add up to the UPIU's).
 * 1: a read of UEFI's agrees; 0: none to tell by; -1: one disagrees.
 */
int
hc_look_uefi(uint64_t list_pa, uint32_t nutrs)
{
	const struct ufshc_soc *soc = hc_soc;
	vm_offset_t list;
	int verdict = 0, shown = 0;

	if (list_pa == 0 || (list_pa & 0x3ff) || pmap_valid_address(list_pa) ||
	    (soc->dma_hi != 0 && (list_pa < soc->dma_lo || list_pa + 32 * nutrs > soc->dma_hi))) {
		hc_say("ufs: own: UEFI's list %llx: none, or not where it can be read here\n", list_pa);
		return 0;
	}
	list = ml_io_map_unmappable((vm_offset_t)(list_pa & ~(uint64_t)PAGE_MASK), PAGE_SIZE, VM_WIMG_WCOMB) +
	    (vm_offset_t)(list_pa & PAGE_MASK);
	for (uint32_t i = 0; i < nutrs && shown < 6; i++) {
		volatile const uint32_t *d = (volatile const uint32_t *)(list + 32 * i);
		uint64_t ucd = (uint64_t)d[5] << 32 | d[4];
		uint32_t prd_off, prd_len, rsp_off, entries, stride, sum = 0, expected, used;
		volatile const uint8_t *u;
		vm_offset_t map;

		if (d[0] == 0 && ucd == 0) {
			continue;
		}
		shown++;
		hc_say("ufs: own: UEFI's slot %u: %08x %08x %08x %08x %08x %08x %08x %08x\n", i, d[0], d[1], d[2], d[3], d[4],
		    d[5], d[6], d[7]);
		/*
		 * Only a descriptor of UEFI's own is followed: a UFS storage command, its command descriptor
		 * where the SoC's DMA reaches (the S9's: DRAM below 4 GB). UEFI may use fewer slots than the
		 * controller has (Silicium's UfsDxe: two), and what lies in the rest of its page is not
		 * a descriptor: an address there must not be mapped and read.
		 */
		/*
		 * The command type: UFS storage (1) as UFSHCI 2.1 has it, or 0 -- Silicium's UfsDxe leaves the
		 * field 0 (its slot 0 on the S9: 05000000, interrupt and device-to-host only), and the Exynos
		 * controller runs it. The UPIU's own transaction type is checked below either way.
		 */
		if (ucd == 0 || (d[0] & UTRD_CT_MASK) == UTRD_CT_MASK) {
			continue;
		}
		if ((ucd & 0x7f) || pmap_valid_address(ucd) || ((d[0] & UTRD_CT_MASK) != UTRD_CT_UFS &&
		    (d[0] & UTRD_CT_MASK) != 0) || (soc->dma_hi != 0 && (ucd < soc->dma_lo || ucd + 2 * PAGE_SIZE > soc->dma_hi))) {
			hc_say("ufs: own: UEFI's slot %u: not followed (%s)\n", i, (ucd & 0x7f) ? "its command descriptor is "
			    "not aligned" : pmap_valid_address(ucd) ? "its command descriptor is memory this kernel manages" :
			    ((d[0] & UTRD_CT_MASK) != UTRD_CT_UFS && (d[0] & UTRD_CT_MASK) != 0) ? "not a UFS storage command" :
			    "its command descriptor is not where the SoC's DMA reaches");
			continue;
		}
		map = ml_io_map_unmappable((vm_offset_t)(ucd & ~(uint64_t)PAGE_MASK), 2 * PAGE_SIZE, VM_WIMG_WCOMB);
		u = (volatile const uint8_t *)(map + (ucd & PAGE_MASK));
		expected = be32(u + 12);
		hc_say("ufs: own: UEFI's slot %u: UPIU %02x %02x %02x %02x, expects %u bytes, CDB %02x %02x %02x %02x %02x %02x "
		    "%02x %02x %02x %02x\n", i, u[0], u[1], u[2], u[3], expected, u[16], u[17], u[18], u[19], u[20], u[21],
		    u[22], u[23], u[24], u[25]);
		if ((d[2] & 0xff) != OCS_SUCCESS || (d[0] & UTRD_DD_MASK) != UTRD_DD_IN || (u[0] & 0x3f) != UPIU_COMMAND ||
		    expected == 0) {
			hc_say("ufs: own: UEFI's slot %u: not a completed read (OCS %x, direction %u, UPIU %02x, %u bytes)\n", i,
			    d[2] & 0xff, (d[0] & UTRD_DD_MASK) >> 25, u[0], expected);
			continue;
		}
		rsp_off = d[6] >> 16;
		prd_off = d[7] >> 16;
		prd_len = d[7] & 0xffff;
		/*
		 * In bytes (Exynos), the entry's size is the protector's descriptor type, which an SMC sets and
		 * this kernel never does: 128 bytes on type 3 (as S-Boot leaves it and the S9's kernel sets it),
		 * 16 on type 0. Whichever makes UEFI's own entries add up to its UPIU's length is the one.
		 */
		/*
		 * 16-byte entries first (what UEFI's reads on the S9 have shown), then the protector's 128. An entry
		 * all zero is one UEFI left unused (a table of 256 bytes can have one entry used, fifteen zero) and is
		 * not counted. A single-entry read cannot tell 16 from 128 apart; the layout read (two entries) does.
		 */
		for (unsigned c = 0; c < (soc->prdt_bytes ? 2u : 1u); c++) {
			stride = soc->prdt_bytes ? (c == 0 ? 16 : soc->prd_entry) : 16;
			entries = soc->prdt_bytes ? (prd_len % stride == 0 ? prd_len / stride : 0) : prd_len;
			sum = 0;
			used = 0;
			for (uint32_t k = 0; k < entries; k++) {
				uint32_t at = (soc->prdt_bytes ? prd_off : prd_off * 4) + k * stride, w[4];

				if (at + 16 > PAGE_SIZE + PAGE_SIZE - (ucd & PAGE_MASK)) {
					break;
				}
				for (int b = 0; b < 4; b++) {
					w[b] = (uint32_t)u[at + 4 * b] | (uint32_t)u[at + 4 * b + 1] << 8 |
					    (uint32_t)u[at + 4 * b + 2] << 16 | (uint32_t)u[at + 4 * b + 3] << 24;
				}
				if (w[0] == 0 && w[1] == 0 && w[2] == 0 && w[3] == 0) {
					continue;               /* (unused) */
				}
				used++;
				sum += (w[3] & (soc->prdt_bytes ? 0x3ffffff : 0x3ffff)) + 1;
			}
			entries = used;
			if (entries != 0 && sum == expected) {
				break;
			}
		}
		hc_say("ufs: own: UEFI's slot %u: response at %u, PRDT at %u, %u (%s): %u entries of %u bytes describe %u bytes "
		    "of the %u expected: %s\n", i, rsp_off, prd_off, prd_len, soc->prdt_bytes ? "bytes" : "entries", entries,
		    stride, sum, expected, entries != 0 && sum == expected ? "a layout this driver can make" : "NOT a layout "
		    "this driver knows");
		if (entries != 0 && sum == expected && soc->prdt_bytes) {
			if (verdict == 1 && hc_soc_own.prd_entry != stride) {
				verdict = -1;           /* (two reads of UEFI's that disagree) */
				continue;
			}
			hc_soc_own.prd_entry = stride;
		}
		verdict = entries != 0 && sum == expected ? (verdict < 0 ? -1 : 1) : -1;
	}
	return verdict;
}

/* this kernel's memory the controller reaches: physically contiguous, below 4 GB if it must be */
vm_offset_t
hc_dma_alloc(vm_size_t size, uint64_t *pa, bool dma32, bool data)
{
	vm_offset_t va = 0;
	ppnum_t max = dma32 ? (ppnum_t)((4ULL << 30) >> PAGE_SHIFT) - 1 : 0;

	size = round_page(size);
	if (hc_soc->carve_size != 0) {
		/*
		 * The SoC's memory outside XNU's RAM (the S9's: see UFSHC_S9_MEM_PA), handed out in order, never given back.
		 * Two parts, each mapped one way only: the list's and the descriptors' write-combined, the slots' buffers
		 * cached when carve_wc says so (see hc_carve_cached).
		 */
		static vm_offset_t carve_va, carve_data_va;
		static uint64_t carve_used, carve_data_used;
		uint64_t lo = hc_soc->carve_pa, n = hc_soc->carve_size, wc = hc_carve_cached ? hc_soc->carve_wc : n;

		if (carve_va == 0) {
			if (pmap_valid_address(lo) || pmap_valid_address(lo + n - 1) || (dma32 && lo + n > (4ULL << 30))) {
				hc_say("ufs: own: memory %llx-%llx: XNU's RAM, or not below 4 GB: not used\n", lo, lo + n - 1);
				return 0;
			}
			carve_va = hakios_physmap_wc(lo, wc);
			if (carve_va != 0 && wc < n) {
				carve_data_va = hakios_physmap_cached(lo + wc, n - wc);
			}
			if (carve_va == 0 || (wc < n && carve_data_va == 0)) {
				hc_say("ufs: own: memory %llx-%llx: could not be mapped\n", lo, lo + n - 1);
				return 0;
			}
			hc_say("ufs: own: memory: %llu KB at %llx, physical memory outside XNU's RAM: %llu KB mapped write-combined, "
			    "%llu KB cached\n", n >> 10, lo, wc >> 10, (n - wc) >> 10);
		}
		if (data && wc < n) {
			if (carve_data_used + size > n - wc) {
				return 0;
			}
			va = carve_data_va + (vm_offset_t)carve_data_used;
			*pa = lo + wc + carve_data_used;
			carve_data_used += size;
			bzero((void *)va, size);
			FlushPoC_DcacheRegion(va, size);
			return va;
		}
		if (carve_used + size > wc) {
			return 0;
		}
		va = carve_va + (vm_offset_t)carve_used;
		*pa = lo + carve_used;
		carve_used += size;
		bzero((void *)va, size);
		__asm__ volatile ("dsb sy" ::: "memory");
		return va;
	}
	if (kmem_alloc_contig(kernel_map, &va, size, PAGE_MASK, max, 0, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		return 0;
	}
	*pa = kvtophys(va);
	if (dma32 && *pa + size > (4ULL << 30)) {
		kmem_free(kernel_map, va, size);
		return 0;
	}
	FlushPoC_DcacheRegion(va, size);
	return va;
}

/*
 * Steps 3 and 4: as far as was asked, and no further. Nothing more is sent, and the controller is
 * given back as it was found (UEFI's list, its interrupt enable, the vendor's nexus types; on
 * QEMU, disabled again if it was found so), as at the end of a run.
 */
bool
hc_stop_here(uint32_t step, const char *next)
{
	struct hc_put_back_result r;

	for (uint64_t t = mach_absolute_time(); hc_read(UFSHC_UTRLDBR) != 0 && hc_us_since(t) < 1000000;) {
		__builtin_arm_yield();
	}
	if (hc_enabled_here) {
		hc_write(UFSHC_UTRLRSR, 0);
		hc_write(UFSHC_IE, hc_uefi_ie);
		hc_write(UFSHC_HCE, 0);
		hc_say("ufs: own: the controller disabled again, as it was found (HCE %08x)\n", hc_read(UFSHC_HCE));
	} else {
		hc_put_back(&r);
		hc_put_back_print("stopping", &r, false);
	}
	hc_in = false;
	hc_usable = false;
	hc_mode = HC_NONE;
	hc_stopped_at = step;
	hc_report("stopped", false);
	hc_off();
	hc_say("ufs: own: step %u done, as asked: this kernel's own driver is not used further in this run; %s\n", step, next);
	return false;
}

bool
ufshc_own_stopped(void)
{
	return hc_stopped_at != 0;
}

/*
 * Own mode: find the controller, take it (from UEFI, or on QEMU from reset), put this kernel's
 * list in, wake the device and find its units. ufs_native=5: look, say, change nothing.
 */
bool
ufshc_own_probe(void)
{
	uint32_t mode = 4;
	char name[32] = "pci";

	PE_parse_boot_argn("ufs_native", &mode, sizeof(mode));
	/* ufs_native_soc=NAME: the controller own mode takes: pci (QEMU's, the default), sm7325, exynos9810, lga (the Pixel 10; read only except validated filevol extents), lga-qemu */
	(void)PE_parse_boot_arg_str("ufs_native_soc", name, sizeof(name));
	return hc_own_probe(name, mode, 0);
}

/* own mode not taken: said, and kept for ufs=3's summary (the first reason) */
void
hc_not_used(const char *why)
{
	hc_say("ufs: own: not used: %s\n", why);
	if (hc_take_why[0] == 0) {
		strlcpy(hc_take_why, why, sizeof(hc_take_why));
	}
}

const char *
ufshc_take_why(void)
{
	return hc_take_why[0] != 0 ? hc_take_why : NULL;
}

/* own mode, at the end: in flight waited for, the cache synchronized if written, UEFI's list back */
static void
hc_own_give_back(void)
{
	struct hc_put_back_result r;
	uint64_t t;

	for (t = mach_absolute_time(); hc_read(UFSHC_UTRLDBR) != 0 && hc_us_since(t) < 1000000;) {
		__builtin_arm_yield();
	}
	if (hc_dirty && (hc_pol.window || hc_pol.filevol_window) && hc_read(UFSHC_UTRLDBR) == 0 && !hc_dead) {
		/* SYNCHRONIZE CACHE in slot 0, no locks (the other processors are stopped) */
		static const uint8_t sync10[10] = { 0x35 };
		struct hc_slot *s = &hc_slots[SLOT_CONTROL];
		struct hc_cmd c;

		hc_make_scsi(&c, hc_pol.window ? hc_pol.w_lun : hc_pol.filevol_lun, SLOT_CONTROL, sync10, sizeof(sync10), 0);
		if (hc_refusal(c.upiu, c.dw0, &hc_pol, false) == NULL) {
			hc_put(s->ucd, c.upiu, sizeof(c.upiu));
			s->utrd[0] = c.dw0;
			s->utrd[2] = OCS_INVALID;
			s->utrd[7] = 0;
			FlushPoC_DcacheRegion((vm_offset_t)s->utrd, 32);
			FlushPoC_DcacheRegion((vm_offset_t)s->ucd, hc_ucd_size);
			if (hc_soc->nexus != NULL) {
				hc_soc->nexus(SLOT_CONTROL, true);
			}
			if (hc_cnr_on()) {
				hc_write(UFSHC_UTRLCNR, 1u << SLOT_CONTROL);
			}
			hc_write(UFSHC_UTRLDBR, 1u << SLOT_CONTROL);
			for (t = mach_absolute_time(); (hc_read(UFSHC_UTRLDBR) & 1) && hc_us_since(t) < 2000000;) {
				if (hc_cnr_on() && (hc_read(UFSHC_UTRLCNR) & (1u << SLOT_CONTROL))) {
					hc_write(UFSHC_IS, IS_UTRCS);   /* done: acknowledged and cleared, as hc_finish */
					hc_write(UFSHC_UTRLCNR, 1u << SLOT_CONTROL);
				}
				__builtin_arm_yield();
			}
			FlushPoC_DcacheRegion((vm_offset_t)s->utrd, 32);
			hc_say_late("ufs: own: at the end: SYNCHRONIZE CACHE: doorbell %08x, OCS %x\n", hc_read(UFSHC_UTRLDBR),
			    s->utrd[2] & 0xff);
		}
	}
	if (hc_enabled_here) {
		hc_write(UFSHC_UTRLRSR, 0);
		hc_write(UFSHC_IE, hc_uefi_ie);
		hc_write(UFSHC_HCE, 0);
		hc_say_late("ufs: own: at the end: the controller disabled again, as it was found (HCE %08x)\n", hc_read(UFSHC_HCE));
		return;
	}
	hc_put_back(&r);
	hc_put_back_print("at the end", &r, true);
}

/*
 * Before the kernel gives the phone back to the loader (loader_return, the other processors
 * already stopped): nothing more is sent, what is in flight is waited for, UEFI's list put back.
 * No locks (a stopped processor may hold one).
 */
static void hc_quiesce(void);

void
hakios_ufs_quiesce(void)
{
	hc_quiesce();
	/* ufs=3: what the run did, once more, after the controller's own last lines (no printf here: no locks) */
	ufs_summary("the drivers given back", HAKIOS_UFS_SAY_LOG | HAKIOS_UFS_SAY_NUFS_ONLY);
}

static void
hc_quiesce(void)
{
	struct hc_put_back_result r;

	if (hc_kept_count != 0) {
		hc_say_late("ufs: native: what happened in this run, again:\n");
		for (uint32_t i = hc_kept_count > KEPT_LINES ? hc_kept_count - KEPT_LINES : 0; i < hc_kept_count; i++) {
			const char *line = hc_kept[i % KEPT_LINES];

			hc_say_late("> %s%s", line, line[0] != 0 && line[strlen(line) - 1] == '\n' ? "" : "...\n");
		}
	}
	if (!hc_usable) {
		return;
	}
	hc_closed = true;
	__asm__ volatile ("dsb sy" ::: "memory");
	hc_say_late("ufs: native: at the end: entered with doorbell %08x, %u requests of this kernel's in flight, its list %s\n",
	    hc_read(UFSHC_UTRLDBR), hc_in_flight, hc_in ? "in" : "out");
	if (hc_mode == HC_OWN) {
		hc_own_give_back();
		hc_report("at the end", true);
		return;
	}
	if (!hc_in && hc_read(UFSHC_UTRLBA) == hc_loader.uefi_lo && hc_read(UFSHC_UTRLBAU) == hc_loader.uefi_hi &&
	    (hc_read(UFSHC_UTRLRSR) & 1)) {
		hc_say_late("ufs: native: at the end: UEFI's list is in (doorbell %08x)\n", hc_read(UFSHC_UTRLDBR));
		hc_report("at the end", true);
		return;
	}
	hc_in = false;
	if (hc_leave) {
		hc_say_late("ufs: native: at the end: this kernel's list LEFT IN for the loader to take back "
		    "(ufs_native_leave=1; doorbell %08x)\n", hc_read(UFSHC_UTRLDBR));
		hc_report("at the end", true);
		return;
	}
	hc_put_back(&r);
	hc_put_back_print("at the end", &r, true);
	hc_report("at the end", true);
}
