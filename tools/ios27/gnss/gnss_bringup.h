/*
 * SPDX-License-Identifier: MIT-0
 * gnss_bringup: the receiver's bring-up on iOS 27, shared by gnssrun and scion-gnssd. The ESW pieces are found by name
 * (DIR/gnss-esw-N-ADDR.bin, no gaps); the power-on is the AR table cut, the external LNA's pin mux, the hub's log to the
 * host with its facilities, GnssPvtDataStart, the ESW and gc_engine_on(); a search is disable_indoor + gnss_start and,
 * when asked for, the on-chip engine's constellation set (MEIF 0x8183, the MicroNav configuration: gnss_start alone leaves
 * it GPS only). The hub takes the set only once the engine runs, so it follows gnss_start, every time. Not yet shown to
 * work on a phone, so it is asked for (gnssrun -m, scion-gnssd -m) rather than sent by default.
 */
#ifndef GNSS_BRINGUP_H
#define GNSS_BRINGUP_H

#include "gnss_chip.h"

#include <stdbool.h>

#define GB_MAX_PIECES 8
#define GB_DEFAULT_DIR "/private/var/hakios/gnss"

struct gb_esw {
	struct gc_segment seg[GB_MAX_PIECES];
	char paths[GB_MAX_PIECES][512];
	int n;
};

/* the pieces in dir, in N order: their count, or -1 (no directory, a gap, none) */
int gb_find_esw(const char *dir, struct gb_esw *e);
/* the device must be open; NULL when the engine is ON, else the name of the step that failed */
const char *gb_power_on(const struct gb_esw *e);
/* multi: GLONASS and Galileo besides GPS (the hub's patch knows no BeiDou); otherwise the engine's own GPS-only start */
enum { GB_MULTI_CONSTELLATION = 0x00380013 };
int gb_search_start(bool multi);        /* 0 when every request was acknowledged */
int gb_search_stop(void);

#endif
