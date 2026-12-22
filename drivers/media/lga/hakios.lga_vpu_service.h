// SPDX-License-Identifier: MIT-0
/* The codec's firmware file, and the service on the secure side that takes it (hakios.lga_vpu_service.c). */
#ifndef HAKIOS_LGA_VPU_SERVICE_H
#define HAKIOS_LGA_VPU_SERVICE_H

#include <stdint.h>
#include "hakios.lga_vpu_seq.h"

/* mode, lga_vpu= as given: 3 the file read and judged, 4 ... and handed over and taken back. Once in a boot; sleeps */
void hakios_lga_vpu_service(uint32_t mode, const struct lga_vpu_hw *block);

#endif /* HAKIOS_LGA_VPU_SERVICE_H */
