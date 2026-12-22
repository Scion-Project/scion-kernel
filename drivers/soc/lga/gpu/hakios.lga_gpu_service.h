/*
 * The Pixel 10's GPU service inside Trusty, spoken to (hakios.lga_gpu_service.c). For hakios.lga_gpu.c.
 */
#ifndef _HAKIOS_LGA_GPU_SERVICE_H_
#define _HAKIOS_LGA_GPU_SERVICE_H_

#include <stdint.h>

/* mode: lga_gpu='s value. 3: the service asked whether it is there. 4: ... and the firmware handed to it. Returns at once. */
void hakios_lga_gpu_service(uint32_t mode);

#endif
