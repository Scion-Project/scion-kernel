/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's keep-outs (xnuloader/platforms/frankel.c) against the reserved-memory nodes of the phone's stock device
 * tree (Android 17, the same in both trees of its dtb partition): every one with an address in DRAM has to be covered, no two
 * entries may overlap, and none may take the place the loader's payload lands in or the high bank XNU runs from.
 */
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include "platform.h"
#include "frankel.c"

#define DRAM            0x80000000ULL
#define PAYLOAD_LO      0xF0000000ULL            /* xnuloader/loader.c: PAYLOAD_BASE, PAYLOAD_MAX_SIZE */
#define PAYLOAD_HI      0xF4000000ULL
#define HIGH_BANK       0x880000000ULL

static const struct { const char *node; uint64_t base, size; } stock[] = {
	{ "xhci_dma_dram", 0x97000000, 0x400000 }, { "cpu_stats_carveout", 0x8b20f000, 0x1000 },
	{ "coresight_trace", 0x8b300000, 0x100000 }, { "gdmc_tracepoint_dma_buff", 0x8b400000, 0x20000 },
	{ "goog_mba_gdmc_iface_dma_region", 0x8b420000, 0x4000 }, { "gvdu_dma_region", 0x8b430000, 0x4000 },
	{ "goog_bl31_mem_log_buff", 0x8b600000, 0x200000 }, { "cpm_tracepoint_ipc_dma_buff", 0x8cdf4000, 0x4000 },
	{ "cpm_tracepoint_buff", 0x8ce00000, 0x200000 }, { "cap_tracepoint_buff", 0x8d000000, 0x200000 },
	{ "aoc", 0x8d200000, 0x3000000 }, { "log_kevents", 0x90200000, 0x500000 }, { "cdd_log_reserved", 0x90700000, 0x10000 },
	{ "debug_kinfo_reserved", 0x90714000, 0x4000 }, { "cdd", 0x91200000, 0x400000 }, { "cdd_header", 0x951f8000, 0x8000 },
	{ "ramoops", 0x95200000, 0x400000 }, { "bldr_log_reserved", 0x95600000, 0x100000 }, { "tpu_fw", 0x9fc00000, 0x1400000 },
	{ "vpu_fw", 0xa1000000, 0x200000 }, { "iif_wait_table", 0xa1360000, 0x20000 }, { "iif_signal_table", 0xa1380000, 0x20000 },
	{ "gxp_secure_data", 0xa1400000, 0x900000 }, { "gxp_fw", 0xa1d00000, 0x300000 }, { "gxp_mcu_fw", 0xa2000000, 0x400000 },
	{ "gsa-gme", 0xa2400000, 0x3db0000 }, { "gsa_reserved_log", 0xa61b0000, 0x4000 }, { "gpu_fw", 0xb9f00000, 0x2100000 },
	{ "abl", 0xbe000000, 0x1000000 }, { "famodel", 0xc0000000, 0x4b00000 }, { "farawimg", 0xc4b00000, 0x5000000 },
	{ "cp_rmem_1", 0xe8000000, 0x2000000 }, { "cp_rmem", 0xea400000, 0xc00000 }, { "cp_msi_rmem", 0xf6200000, 0x1000 },
	{ "gc_rmem", 0xf6fce000, 0x32000 },
	/* in the chip's own memory, not in DRAM: nobody could be given them */
	{ "nvmem", 0x53d1000, 0x480 }, { "boot_metadata", 0x543e000, 0x2000 }, { "xhci_dma", 0x9010000, 0x40000 },
	{ "xhci_dma_buffer", 0x9050000, 0xc000 }, { "cp_aoc_rmem", 0x900c000, 0x3000 },
};

int
main(void)
{
	const struct platform *p = &platform_frankel;
	int bad = 0, n = 0;

	for (int k = 0; k < KEEP_OUT_MAX; k++) {
		uint64_t lo = p->keep_out[k].base, hi = lo + p->keep_out[k].size;

		if (p->keep_out[k].size == 0) {
			continue;
		}
		n++;
		if (p->keep_out[k].what == NULL || (lo & 4095) || (hi & 4095) || lo < DRAM) {
			printf("entry %d: no name, not whole pages, or not DRAM\n", k);
			bad++;
		}
		if ((lo < PAYLOAD_HI && hi > PAYLOAD_LO) || hi > HIGH_BANK) {
			printf("entry %d (%s) takes the payload's place or XNU's\n", k, p->keep_out[k].what);
			bad++;
		}
		for (int j = 0; j < k; j++) {
			if (p->keep_out[j].size != 0 && lo < p->keep_out[j].base + p->keep_out[j].size && hi > p->keep_out[j].base) {
				printf("entries %d and %d overlap\n", j, k);
				bad++;
			}
		}
	}
	for (size_t i = 0; i < sizeof(stock) / sizeof(stock[0]); i++) {
		int covered = stock[i].base < DRAM;

		for (int k = 0; k < KEEP_OUT_MAX && !covered; k++) {
			covered = stock[i].base >= p->keep_out[k].base &&
			    stock[i].base + stock[i].size <= p->keep_out[k].base + p->keep_out[k].size;
		}
		if (!covered) {
			printf("%s %#llx + %#llx is not kept out\n", stock[i].node, (unsigned long long)stock[i].base,
			    (unsigned long long)stock[i].size);
			bad++;
		}
	}
	printf("lga-keep-out: %d entries, %zu nodes, %d wrong\n", n, sizeof(stock) / sizeof(stock[0]), bad);
	return bad != 0;
}
