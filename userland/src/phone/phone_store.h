/* SPDX-License-Identifier: MIT-0 */
/*
 * phone_store.h: texts on the phone's storage until a program has taken them: a file each, as it came from the network, its number
 * for a name. A text is there whole or not at all, also if the battery is pulled: written beside, forced out, then given its name.
 * No number is given twice, not after everything was taken and the daemon started anew either: Messages knows by the number what it
 * was given already. POSIX only. Host test: tools/phone-test.sh.
 */
#ifndef SCION_PHONE_STORE_H
#define SCION_PHONE_STORE_H

#include <stdbool.h>
#include <stdint.h>

struct phone_store {
	char dir[200];
	uint32_t last;                          /* the highest number given, ever: it is on the storage too */
	bool ready;                             /* the folder can be used: without it nothing is kept */
};

bool phone_store_open(struct phone_store *s, const char *dir);          /* made if it is not there, for its owner alone */
uint32_t phone_store_put(struct phone_store *s, const uint8_t *pdu, uint32_t n);        /* its number; 0: it is NOT kept */
/* the one with the lowest number over `after`: its number and what is in it (n: room, then length); 0: no more */
uint32_t phone_store_next(const struct phone_store *s, uint32_t after, uint8_t *pdu, uint32_t *n, int64_t *arrived);
bool phone_store_drop(struct phone_store *s, uint32_t id);

#endif /* SCION_PHONE_STORE_H */
