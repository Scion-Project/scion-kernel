/* SPDX-License-Identifier: MIT-0 */
/*
 * hakios.shannon_toc.h: the Galaxy S9's RADIO partition as its modem driver reads it. Plain C over bytes: no kernel, no
 * state; included by the driver's image loader and by its host tests (tools/modem/shannon-codec-test.sh).
 *   - the table of contents at the partition's start, at most 16 entries: TOC, BOOT, MAIN, VSS, NV, OFFSET. An entry, and the
 *     CRC-32 it has, are every Samsung modem's: hakios.sipc_toc.h;
 *   - which tables this driver loads from: TOC first, BOOT for the CP at 0x40000000, MAIN after it, both inside the
 *     partition and below the IPC memory, BOOT not running into MAIN;
 *   - the image's own memory table, 0xA0 into BOOT: "MEMn", the CP's size, the rest's size, a count (1-5), then entries
 *     of (tag, offset, size); an "IPC" entry must agree with the device tree's IPC memory.
 * The facts are the phone's (its RADIO read as data on 11-13 Nov 2026), as hakios.shannon.c's head comment gives them.
 * Owns nothing at run time. Must not: read the partition, log, allocate.
 */
#ifndef HAKIOS_SHANNON_TOC_H
#define HAKIOS_SHANNON_TOC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "hakios.shannon_hw.h"
#include "hakios.sipc_toc.h"

#define SHANNON_TOC_MAX         16u
#define SHANNON_TOC_CP_BOOT     0x40000000u     /* where the CP sees its memory, BOOT's address */

/* the table is one this driver loads from: TOC first, BOOT and MAIN where the CP's memory and the partition (size bytes)
 * have room for them */
static inline bool
shannon_toc_usable(const struct toc_entry *toc, uint32_t n, const struct toc_entry *boot, const struct toc_entry *main,
    uint64_t size)
{
	return !(n == 0 || strcmp(toc[0].name, "TOC") != 0 || boot == NULL || main == NULL ||
	       boot->address != SHANNON_TOC_CP_BOOT || main->address <= boot->address ||
	       (uint64_t)(main->address - boot->address) + main->size > CP_IPC_OFFSET ||
	       (uint64_t)boot->offset + boot->size > size || (uint64_t)main->offset + main->size > size ||
	       boot->size > main->address - boot->address);
}

/* the image's memory table in the partition's first head_bytes, BOOT at boot_offset: its entry count, 0 when there is
 * none (or it is not inside head) */
static inline uint32_t
shannon_toc_memtable(const uint8_t *head, size_t head_bytes, uint32_t boot_offset)
{
	uint32_t at = boot_offset + 0xa0;
	uint32_t tag = 0, count = 0;

	if (boot_offset < head_bytes - 0xa0 - 16 - 12 * 5) {
		memcpy(&tag, head + at, 4);
		memcpy(&count, head + at + 12, 4);
	}
	return (tag & 0xffffff00u) == 0x4d454d00u && count >= 1 && count <= 5 ? count : 0;
}

/* entry i of that table: its tag (three letters), offset and size */
static inline void
shannon_toc_memtable_entry(const uint8_t *head, uint32_t boot_offset, uint32_t i, uint32_t *t, uint32_t *a, uint32_t *s)
{
	uint32_t at = boot_offset + 0xa0;

	memcpy(t, head + at + 16 + 12 * i, 4);
	memcpy(a, head + at + 20 + 12 * i, 4);
	memcpy(s, head + at + 24 + 12 * i, 4);
}

/* an entry that puts the IPC memory where the device tree does not */
static inline bool
shannon_toc_memtable_ipc_moved(uint32_t t, uint32_t a, uint32_t s)
{
	return (t & 0xffffff) == 0x495043 /* "IPC" */ && (a != CP_IPC_OFFSET || s != CP_IPC_BYTES);
}

#endif /* HAKIOS_SHANNON_TOC_H */
