/*
 * A PCI function's configuration space, read and set up in plain C with no kernel headers, so that
 * tools/pci_dwc_test.c checks it on a computer (tools/pci-dwc-test.sh). Nothing in here touches hardware, keeps state
 * or says anything: a root complex's driver gives it two functions that read and write a 32-bit word of one function's
 * configuration space, and it does the rest the same way for every root complex.
 *
 *   identity      pci_cfg_ident(): vendor, device, revision, class, header type; false when nothing answers
 *   capabilities  pci_cfg_find_cap(): the offset of a capability, 0 if there is none. What the endpoint says is not
 *                 trusted: a pointer into the header, an unaligned one or a list that never ends is the end of the list
 *   BARs          pci_cfg_probe_bars(): the kind and size of each, read the standard way (all ones written, read back,
 *                 put back). Refused while the function decodes addresses, since a BAR of all ones would then answer
 *   placing       pci_cfg_place_bars(): every memory BAR given an address in one window, largest first, each on its
 *                 own size; false and nothing written if they do not all fit. I/O BARs are left unplaced
 *   switching on  pci_cfg_command(): memory decoding and bus mastering, each asked for by name
 *
 * Sources: the PCI Local Bus Specification 3.0 (6.1 the header, 6.2.5.1 sizing a BAR, 6.7 the capability list) and the
 * PCI Express Base Specification (7.5.1). No driver was read for it.
 */
#ifndef _HAKIOS_PCI_CFG_H_
#define _HAKIOS_PCI_CFG_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define PCI_CFG_ID              0x00        /* vendor (15:0), device (31:16) */
#define PCI_CFG_COMMAND         0x04        /* command (15:0), status (31:16) */
#define PCI_CFG_CLASS           0x08        /* revision (7:0), class code (31:8) */
#define PCI_CFG_HEADER          0x0c        /* header type in 23:16 */
#define PCI_CFG_BAR0            0x10
#define PCI_CFG_CAP_PTR         0x34

#define PCI_COMMAND_IO          (1u << 0)
#define PCI_COMMAND_MEMORY      (1u << 1)
#define PCI_COMMAND_MASTER      (1u << 2)
#define PCI_STATUS_CAP_LIST     (1u << (16 + 4))

#define PCI_CAP_MSI             0x05
#define PCI_CAP_EXPRESS         0x10

#define PCI_CFG_BARS            6           /* of a type 0 header */
#define PCI_CFG_CAP_FIRST       0x40        /* no capability lies in the header */
#define PCI_CFG_CAP_HOPS        48          /* more than fit in 256 bytes */

/* one function's configuration space, as the root complex's driver reaches it */
struct pci_cfg {
	uint32_t (*rd32)(void *ctx, uint16_t off);
	void (*wr32)(void *ctx, uint16_t off, uint32_t v);
	void *ctx;
};

struct pci_ident {
	uint16_t vendor, device;
	uint8_t revision, header;
	uint32_t class_code;                    /* 24 bits: base class, subclass, interface */
};

struct pci_bar {
	uint8_t index;                          /* 0-5; a 64-bit BAR also takes index + 1 */
	bool present, io, is64, prefetch;
	uint64_t size;                          /* a power of two */
	uint64_t addr;                          /* where pci_cfg_place_bars() put it; 0 before */
};

static inline bool
pci_cfg_ident(const struct pci_cfg *c, struct pci_ident *id)
{
	uint32_t w = c->rd32(c->ctx, PCI_CFG_ID);
	if ((w & 0xffff) == 0xffff || w == 0) {
		return false;                   /* nothing there, or a link that reads as zeroes */
	}
	id->vendor = (uint16_t)w;
	id->device = (uint16_t)(w >> 16);
	w = c->rd32(c->ctx, PCI_CFG_CLASS);
	id->revision = (uint8_t)w;
	id->class_code = w >> 8;
	id->header = (uint8_t)(c->rd32(c->ctx, PCI_CFG_HEADER) >> 16) & 0x7f;
	return true;
}

static inline uint8_t
pci_cfg_find_cap(const struct pci_cfg *c, uint8_t cap)
{
	if (!(c->rd32(c->ctx, PCI_CFG_COMMAND) & PCI_STATUS_CAP_LIST)) {
		return 0;
	}
	uint8_t at = (uint8_t)c->rd32(c->ctx, PCI_CFG_CAP_PTR);
	for (int hop = 0; hop < PCI_CFG_CAP_HOPS; hop++) {
		if (at < PCI_CFG_CAP_FIRST || (at & 3)) {
			return 0;
		}
		uint32_t w = c->rd32(c->ctx, at);
		if ((uint8_t)w == cap) {
			return at;
		}
		at = (uint8_t)(w >> 8);
	}
	return 0;
}

/* The six BARs of a type 0 header into bars[PCI_CFG_BARS]. False (and nothing written) while the function decodes. */
static inline bool
pci_cfg_probe_bars(const struct pci_cfg *c, struct pci_bar *bars)
{
	if (c->rd32(c->ctx, PCI_CFG_COMMAND) & (PCI_COMMAND_IO | PCI_COMMAND_MEMORY)) {
		return false;
	}
	for (unsigned i = 0; i < PCI_CFG_BARS; i++) {
		bars[i] = (struct pci_bar){ .index = (uint8_t)i };
	}
	for (unsigned i = 0; i < PCI_CFG_BARS; i++) {
		struct pci_bar *b = &bars[i];
		uint16_t off = (uint16_t)(PCI_CFG_BAR0 + 4 * i);
		uint32_t was = c->rd32(c->ctx, off);
		c->wr32(c->ctx, off, 0xffffffffu);
		uint32_t ones = c->rd32(c->ctx, off);
		c->wr32(c->ctx, off, was);
		if (was & 1) {
			uint32_t mask = ones & ~3u;
			b->io = true;
			b->size = mask ? (uint64_t)(~mask + 1) & 0xffff : 0;
			b->present = b->size != 0;
			continue;
		}
		uint64_t mask = ones & ~0xfu;
		b->prefetch = (was & 8) != 0;
		b->is64 = (was & 6) == 4;
		if (b->is64) {
			if (i + 1 >= PCI_CFG_BARS) {
				b->is64 = false;        /* no word left for its upper half: not a BAR */
				continue;
			}
			uint32_t was_hi = c->rd32(c->ctx, (uint16_t)(off + 4));
			c->wr32(c->ctx, (uint16_t)(off + 4), 0xffffffffu);
			mask |= (uint64_t)c->rd32(c->ctx, (uint16_t)(off + 4)) << 32;
			c->wr32(c->ctx, (uint16_t)(off + 4), was_hi);
			i++;                            /* the upper half is not a BAR of its own */
		} else if (mask) {
			mask |= 0xffffffff00000000ull;  /* a 32-bit BAR: the upper half counts as all ones */
		}
		b->size = mask ? ~mask + 1 : 0;         /* nothing sticks: no BAR here */
		b->present = b->size != 0 && (b->size & (b->size - 1)) == 0;
	}
	return true;
}

/*
 * Every memory BAR an address in [base, base + size), the largest first so that none is wasted on alignment. A 32-bit
 * BAR is not put above 4 GB. False, with nothing written, if they do not all fit.
 */
static inline bool
pci_cfg_place_bars(const struct pci_cfg *c, struct pci_bar *bars, uint64_t base, uint64_t size)
{
	uint64_t addr[PCI_CFG_BARS] = { 0 }, at = base, end = base + size;
	bool placed[PCI_CFG_BARS] = { false };
	if (end < base) {
		return false;
	}
	for (;;) {
		int pick = -1;
		for (int i = 0; i < PCI_CFG_BARS; i++) {
			if (bars[i].present && !bars[i].io && !placed[i] &&
			    (pick < 0 || bars[i].size > bars[pick].size)) {
				pick = i;
			}
		}
		if (pick < 0) {
			break;
		}
		uint64_t a = (at + bars[pick].size - 1) & ~(bars[pick].size - 1);
		if (a < at || a > end || bars[pick].size > end - a) {
			return false;
		}
		if (!bars[pick].is64 && a + bars[pick].size > 0x100000000ull) {
			return false;
		}
		addr[pick] = a;
		placed[pick] = true;
		at = a + bars[pick].size;
	}
	for (int i = 0; i < PCI_CFG_BARS; i++) {
		if (!placed[i]) {
			continue;
		}
		uint16_t off = (uint16_t)(PCI_CFG_BAR0 + 4 * i);
		c->wr32(c->ctx, off, (uint32_t)addr[i]);
		if (bars[i].is64) {
			c->wr32(c->ctx, (uint16_t)(off + 4), (uint32_t)(addr[i] >> 32));
		}
		bars[i].addr = addr[i];
	}
	return true;
}

/* memory decoding and bus mastering on or off; the status half of the word is written as zeroes (its bits clear on 1) */
static inline void
pci_cfg_command(const struct pci_cfg *c, bool memory, bool master)
{
	uint32_t w = c->rd32(c->ctx, PCI_CFG_COMMAND) & 0xffff;
	w &= ~(PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER);
	w |= (memory ? PCI_COMMAND_MEMORY : 0) | (master ? PCI_COMMAND_MASTER : 0);
	c->wr32(c->ctx, PCI_CFG_COMMAND, w);
}

#endif /* _HAKIOS_PCI_CFG_H_ */
