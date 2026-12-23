/*
 * What the parts of the Pixel 10's GPU driver ask of each other. The core's registers and power are hakios.lga_gpu.c's
 * alone: the others ask it. Nothing here is for the rest of the kernel.
 */
#ifndef _HAKIOS_LGA_GPU_H_
#define _HAKIOS_LGA_GPU_H_

#include <stdbool.h>
#include <stdint.h>

/* hakios.lga_gpu.c: the core powered, clocked and known, or off again. NULL when done, else why not */
const char *hakios_lga_gpu_power(bool on);
/* ... the firmware told to look at its command ring. Only with the core powered */
void hakios_lga_gpu_ring(void);
/* ... one of its registers read, below PVR_SURVEY_BYTES */
uint64_t hakios_lga_gpu_reg64(uint32_t off);
uint32_t hakios_lga_gpu_reg32(uint32_t off);
/* ... and the only one that is written for others: the interrupt's reasons taken back */
void hakios_lga_gpu_irq_clear(uint32_t off, uint32_t bits);
/* ... the core's status registers said in the log. Only with the core powered */
void hakios_lga_gpu_survey(void);

/* hakios.lga_gpu_irq.c: the GPU's interrupt taken, once the core is on, or given back, before it goes off */
void hakios_lga_gpu_irq(bool on);
/* ... a sleep until the firmware may have something to say or hakios_lga_gpu_wake(), `ms` at most. For one thread */
void hakios_lga_gpu_sleep(uint32_t ms);
void hakios_lga_gpu_wake(void);
/* ... how many have come */
uint32_t hakios_lga_gpu_irqs(void);

/* hakios.lga_gpu_service.c, mode: lga_gpu='s value. 3: the service in Trusty asked whether it is there. 4: ... and
 * the firmware handed to it; more: ... and hakios_lga_gpu_boot(). Returns at once */
void hakios_lga_gpu_service(uint32_t mode);

/* hakios.lga_gpu_boot.c, once the service has the firmware. 5: it is started. 6: ... and asked how it is. More: ... and
 * hakios_lga_gpu_work(). Waits */
void hakios_lga_gpu_boot(uint32_t mode);

/* hakios.lga_gpu_work.c, with the firmware running and answering. 7: page tables made, used and taken back.
 * 8: ... and jobs sent through two queues. 9: ... and the firmware restarted, and jobs sent again. 10 to 12: ... and a
 * shader, a picture, one on the display. Waits. 13: behind 8's, programs may come, and this does not return */
struct lga_gpu_boot_hw;
struct lga_gpu_boot_state;
void hakios_lga_gpu_work(uint32_t mode, const struct lga_gpu_boot_hw *hw, struct lga_gpu_boot_state *boot);

#endif
