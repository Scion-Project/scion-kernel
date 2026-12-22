/* SPDX-License-Identifier: MIT-0 */
/*
 * Between the Pixel 10 panel driver's two halves: what is said to the panel (hakios.lga_panel.c: brightness, refresh
 * rate, sleep) and how it gets there (hakios.lga_panel_dsi.c: the DSI host's command interface). The caller holds the
 * panel's lock across each call; each answers 0 or an errno.
 */
#ifndef HAKIOS_LGA_PANEL_INTERNAL_H
#define HAKIOS_LGA_PANEL_INTERNAL_H

#include <stdint.h>
#include "hakios.lga_panel.h"

/* map the DSI host at `base` (once, at startup); 0, or ENXIO */
int lga_dsi_map(uint64_t base);
/* one of the host's registers, for the log */
uint32_t lga_dsi_reg(uint32_t offset);
/* a DCS read of up to `want` bytes (1 or 2) of the few commands this driver reads; *n bytes in out */
int lga_dsi_read(uint8_t dcs, uint8_t *out, uint32_t want, uint32_t *n);
/* one DCS command; EPERM for one that is not on the list (lga_panel_may_send) */
int lga_dsi_send(const uint8_t *bytes, uint32_t len);
/* a sequence, each command's wait after it; stops at the first that is not sent. EPERM for a sequence that is not whole
 * or has a command off the list: nothing of it is sent then */
int lga_dsi_send_seq(const struct gs_panel_seq *seq);

#endif /* HAKIOS_LGA_PANEL_INTERNAL_H */
