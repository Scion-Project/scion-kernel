/*
 * What the files of the S9's Wi-Fi, stage 2, share: hakios.brcmfmac.c (the start, what the driver's object asks of the
 * kernel), hakios.bcm4361.c (the module, its files, its address) and hakios.brcmfmac_intx.c (its interrupt by INTx).
 */
#ifndef HAKIOS_BRCMFMAC_INTERNAL_H
#define HAKIOS_BRCMFMAC_INTERNAL_H

#include <stdint.h>
#include <sys/hakios.input.h>      /* hakios_wifi_say() */

extern uint32_t brcmfmac_steps;         /* brcmfmac=N, 0 before the driver's start */

#define say hakios_wifi_say

#endif /* HAKIOS_BRCMFMAC_INTERNAL_H */
