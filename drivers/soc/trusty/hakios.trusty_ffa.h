/*
 * Memory shared with Trusty through Arm's FF-A, in plain C with no kernel headers (tools/trusty_test.c runs it
 * against a model). Trusty takes no physical addresses in its own calls: every buffer it is to see is first shared
 * through FF-A, which answers with a handle, and the handle is what Trusty is given.
 *
 *   trusty_ffa_identify()   FF-A's version settled (1.0 or 1.1, the layouts differ), sharing asked for, and this
 *                           side's id
 *   trusty_ffa_mailboxes()  this side's two message pages given to the secure side; a boot loader's left-over
 *                           pair is unmapped first if there is one
 *   trusty_ffa_describe()   the description of some pages to share, written into the message page: who shares,
 *                           with whom, how, and the pages as runs of neighbours. 0 if it does not fit
 *   trusty_ffa_share()      ... described and shared: the handle
 *
 * FF-A counts in pages of 4096 bytes whatever the kernel's page is. Nothing shared is ever taken back: this client
 * shares a fixed, small set once in a boot.
 *
 * Sources: Arm's Firmware Framework for A-profile 1.0 and 1.1 (the layouts of a memory transaction), Trusty's
 * arm_ffa.h (MIT), and the Pixel 10 Pro port's client (blazer_aoc.c, MIT; see NOTICE). Not yet run on a phone.
 */
#ifndef _HAKIOS_TRUSTY_FFA_H_
#define _HAKIOS_TRUSTY_FFA_H_

#include <string.h>
#include "hakios.trusty_le.h"
#include "hakios.trusty_smc.h"

#define TRUSTY_FFA_PAGE         4096u
#define TRUSTY_FFA_V1_0         0x10000u
#define TRUSTY_FFA_V1_1         0x10001u
#define TRUSTY_FFA_DENIED       (-6)
#define TRUSTY_FFA_NORMAL_WB_IS ((2u << 4) | (3u << 2) | 3u)    /* normal memory, write-back, inner shareable */
#define TRUSTY_FFA_RO           1u
#define TRUSTY_FFA_RW           2u
#define TRUSTY_FFA_SECURE_OS    0x8000u         /* the receiver: Trusty */

/* a memory transaction's description: the header, one receiver, the pages */
#define TRUSTY_FFA_HDR_1_0      32u
#define TRUSTY_FFA_HDR_1_1      48u
#define TRUSTY_FFA_RECEIVER     16u
#define TRUSTY_FFA_COMPOSITE    16u
#define TRUSTY_FFA_RANGE        16u

struct trusty_ffa {
	uint32_t version;                               /* TRUSTY_FFA_V1_0 or _V1_1 */
	uint16_t id;                                    /* this side's */
};

static inline bool
trusty_ffa_identify(struct trusty_cpu *c, struct trusty_ffa *f)
{
	uint64_t v[8] = { TRUSTY_FFA_VERSION, TRUSTY_FFA_V1_1, 0, 0, 0, 0, 0, 0 };
	uint64_t s[8] = { TRUSTY_FFA_FEATURES, TRUSTY_FFA_MEM_SHARE, 0, 0, 0, 0, 0, 0 };
	uint64_t i[8] = { TRUSTY_FFA_ID_GET, 0, 0, 0, 0, 0, 0, 0 };

	if (!trusty_smc(c, v) || !trusty_smc(c, s) || !trusty_smc(c, i)) {
		return false;
	}
	if ((uint32_t)v[0] >> 16 != 1) {
		return trusty_stop(c, "FF-A is not version 1");
	}
	if ((uint32_t)s[0] != TRUSTY_FFA_SUCCESS) {
		return trusty_stop(c, "FF-A does not share memory");
	}
	if ((uint32_t)i[0] != TRUSTY_FFA_SUCCESS) {
		return trusty_stop(c, "FF-A gives this side no id");
	}
	f->version = (uint32_t)v[0] > TRUSTY_FFA_V1_1 ? TRUSTY_FFA_V1_1 : (uint32_t)v[0];
	f->id = (uint16_t)i[2];
	return true;
}

static inline bool
trusty_ffa_mailboxes(struct trusty_cpu *c, const struct trusty_ffa *f, uint64_t tx_pa, uint64_t rx_pa)
{
	for (unsigned turn = 0; turn < 2; turn++) {
		uint64_t r[8] = { TRUSTY_FFA_RXTX_MAP64, tx_pa, rx_pa, 1, 0, 0, 0, 0 };

		if (!trusty_smc(c, r)) {
			return false;
		}
		if ((uint32_t)r[0] == TRUSTY_FFA_SUCCESS) {
			return true;
		}
		if (turn == 0 && (uint32_t)r[0] == TRUSTY_FFA_ERROR && (int32_t)(uint32_t)r[2] == TRUSTY_FFA_DENIED) {
			uint64_t u[8] = { TRUSTY_FFA_RXTX_UNMAP, (uint64_t)f->id << 16, 0, 0, 0, 0, 0, 0 };

			if (!trusty_smc(c, u)) {
				return false;
			}
			continue;
		}
		break;
	}
	return trusty_stop(c, "FF-A refused this side's message pages");
}

/* m: TRUSTY_FFA_PAGE bytes. pa: each page's address, pages of them. The description's length, 0 if too many runs. */
static inline uint32_t
trusty_ffa_describe(uint8_t *m, const struct trusty_ffa *f, const uint64_t *pa, uint32_t pages, uint8_t perm)
{
	const bool v11 = f->version >= TRUSTY_FFA_V1_1;
	const uint32_t receiver = v11 ? TRUSTY_FFA_HDR_1_1 : TRUSTY_FFA_HDR_1_0;
	const uint32_t composite = receiver + TRUSTY_FFA_RECEIVER, range0 = composite + TRUSTY_FFA_COMPOSITE;
	uint32_t ranges = 0, run = 0;

	if (pages == 0) {
		return 0;
	}
	memset(m, 0, TRUSTY_FFA_PAGE);
	for (uint32_t i = 0; i < pages; i++) {
		uint8_t *r;

		if (run && pa[i] == pa[i - 1] + TRUSTY_FFA_PAGE) {
			run++;
		} else {
			if (range0 + (ranges + 1) * TRUSTY_FFA_RANGE > TRUSTY_FFA_PAGE) {
				return 0;
			}
			ranges++;
			run = 1;
			trusty_p64(m + range0 + (ranges - 1) * TRUSTY_FFA_RANGE, pa[i]);
		}
		r = m + range0 + (ranges - 1) * TRUSTY_FFA_RANGE;
		trusty_p32(r + 8, run);
	}
	trusty_p16(m + 0, f->id);
	if (v11) {
		trusty_p16(m + 2, TRUSTY_FFA_NORMAL_WB_IS);
		trusty_p32(m + 24, TRUSTY_FFA_RECEIVER);
		trusty_p32(m + 28, 1);
		trusty_p32(m + 32, receiver);
	} else {
		m[2] = TRUSTY_FFA_NORMAL_WB_IS;
		trusty_p32(m + 28, 1);
	}
	trusty_p16(m + receiver, TRUSTY_FFA_SECURE_OS);
	m[receiver + 2] = perm;
	trusty_p32(m + receiver + 4, composite);
	trusty_p32(m + composite, pages);
	trusty_p32(m + composite + 4, ranges);
	return range0 + ranges * TRUSTY_FFA_RANGE;
}

static inline bool
trusty_ffa_share(struct trusty_cpu *c, const struct trusty_ffa *f, uint8_t *m, const uint64_t *pa, uint32_t pages,
    uint8_t perm, uint64_t *handle)
{
	const uint32_t total = trusty_ffa_describe(m, f, pa, pages, perm);
	uint64_t r[8] = { TRUSTY_FFA_MEM_SHARE, total, total, 0, 0, 0, 0, 0 };

	if (total == 0) {
		return trusty_stop(c, "pages to share that do not fit one description");
	}
	__sync_synchronize();
	if (!trusty_smc(c, r)) {
		return false;
	}
	if ((uint32_t)r[0] != TRUSTY_FFA_SUCCESS) {
		return trusty_stop(c, "FF-A refused to share memory");
	}
	*handle = (r[2] & 0xffffffffULL) | r[3] << 32;
	return true;
}

#endif
