/* SPDX-License-Identifier: MIT-0 */
/*
 * Video mode's stamp (hakios.exynos_acpm.c): the MFC calls hakios_exynos_video_decoded() at every frame it decodes;
 * hakios_exynos_video_last() is the time of the last one (mach_absolute_time(), 0 never), which the MIF governor and the
 * CPU governor read to hold MIF at its video rate and cap the M3s while video plays and no finger moves.
 */
#ifndef HAKIOS_EXYNOS_VIDEO_H
#define HAKIOS_EXYNOS_VIDEO_H

#include <stdint.h>

void hakios_exynos_video_decoded(void);
uint64_t hakios_exynos_video_last(void);

#endif
