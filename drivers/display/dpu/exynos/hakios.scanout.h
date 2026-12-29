/* SPDX-License-Identifier: MIT-0 */
/*
 * The Exynos DECON driver's calls (hakios.exynos_dpu.c): what the display service asks of the display's own scan-out
 * (MiniIOMobileFramebuffer.cpp, SweetFramebuffer.cpp: fb_flip, fb_dpp, fb_zc, fps_log), and, of those, the three per-frame
 * ones the display core's Exynos table is made of (hakios.exynos_disp.c). A kernel built without the driver has stand-ins
 * for all of them (drivers/core/hakios.stubs.c): every one says no.
 */
#ifndef HAKIOS_SCANOUT_H
#define HAKIOS_SCANOUT_H

#include <stdbool.h>
#include <stdint.h>

int hakios_scanout_probe(uint64_t fb_phys, uint32_t width, uint32_t height, uint32_t rowbytes);
int hakios_scanout_memory(uint64_t bytes, unsigned count, uint64_t *phys);
int hakios_scanout_attach(int mode, const uint64_t *phys, unsigned count, uint32_t width, uint32_t height,
    uint32_t rowbytes, unsigned shown);
int hakios_scanout_flip(unsigned index);
int hakios_scanout_latched(void);                               /* 1: the DECON reads what was last asked for */
void hakios_scanout_detach(const char *why);
uint32_t hakios_scanout_refreshes(void);                        /* the DECON's frame count; 0 until it has been probed */
/* the picture sent to the panel again, whole, though no new frame came: true once it has been, false after `ms` without */
bool hakios_scanout_repaint(unsigned ms);
int hakios_scanout_carve(uint64_t bytes, uint64_t *phys);
void hakios_scanout_uncarve(uint64_t phys);
int hakios_scanout_carved(uint64_t phys);
int hakios_scanout_show(uint64_t phys, uint32_t rowbytes);     /* 0, or -1 and the picture as it was */
int hakios_scanout_planes(uint64_t upper, uint32_t upper_rowbytes, uint64_t lower, uint32_t lower_rowbytes, uint32_t x,
    uint32_t y, uint32_t w, uint32_t h);

/* hakios.exynos_disp.c: the probe found the DECON as this driver expects it, and it becomes the display core's controller */
void hakios_exynos_disp_found(void);

#endif /* HAKIOS_SCANOUT_H */
