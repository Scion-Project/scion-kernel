/* SPDX-License-Identifier: MIT-0 */
/*
 * The Pixel 10's always-on core: how the files of its driver see each other. hakios.lga_aoc.c is the order of things and
 * the policy, hakios.lga_aoc_hw.c the memory, the firmware file, the power and the two trusted sides that start it,
 * hakios.lga_aoc_bells.c the doorbells, hakios.lga_aoc_ports.c what other drivers use (hakios.lga_aoc.h).
 * Functions that can fail return NULL when it is done, else why not.
 */
#ifndef _HAKIOS_LGA_AOC_INTERNAL_H_
#define _HAKIOS_LGA_AOC_INTERNAL_H_

#include <stdbool.h>
#include <stdint.h>
#include "hakios.aoc_crash.h"
#include "hakios.aoc_hwmgr.h"
#include "hakios.aoc_image.h"
#include "hakios.aoc_ipc.h"
#include "hakios.aoc_params.h"

#define LGA_AOC_STEP_LOOK       1
#define LGA_AOC_STEP_ASK        2
#define LGA_AOC_STEP_IMAGE      3
#define LGA_AOC_STEP_START      4
#define LGA_AOC_STEP_USE        5

/* ---- hakios.lga_aoc_hw.c ---- */
const char *lga_aoc_hw_map(void);
/* what the registers say; nothing is written */
void lga_aoc_hw_say(void);
/* the AoC's part of the chip has power: nothing of it may be touched otherwise */
const char *lga_aoc_hw_powered(void);
/* the two supplies of the sensors, which the firmware takes for on: switched on only when `may`, else only looked at */
const char *lga_aoc_hw_supplies(bool may);
/* the trusted service that owns the AoC's reset */
const char *lga_aoc_hw_ask(enum aoc_ask what, uint32_t *state);
/* the image from the phone's own vendor partition, read and looked at. It is kept until lga_aoc_hw_image_free() */
const char *lga_aoc_hw_image(struct aoc_image *image);
void lga_aoc_hw_image_free(void);
/* image and header into the AoC's memory, all the rest of it zero */
const char *lga_aoc_hw_place(const struct aoc_image *image);
/* as Google's driver does it before the first start: the AoC's part of the chip let out of its reset */
void lga_aoc_hw_release(void);
/* the security processor checks the signature and takes the memory of the image */
const char *lga_aoc_hw_check(const struct aoc_image *image);
/* the shared memory, from the image's end to the end of the AoC's memory; NULL before lga_aoc_hw_place() */
const struct aoc_ipc *lga_aoc_hw_shared(void);
uint32_t lga_aoc_hw_seed(void);

/* ---- hakios.lga_aoc_bells.c ---- */
const char *lga_aoc_bells_map(void);
void lga_aoc_bells_say(void);
/* all of them listened to, before the firmware starts; an old ring is forgotten */
void lga_aoc_bells_open(void);
void lga_aoc_bells_close(void);
void lga_aoc_bell_ring(uint32_t bell);
/* the bells that rang since the last call, one bit each; waits at most ms, and not at all once somebody kicked */
uint32_t lga_aoc_bells_wait(uint32_t ms);
void lga_aoc_bells_kick(void);

/* ---- hakios.lga_aoc_ports.c ---- all called by the one thread of hakios.lga_aoc.c */
/* the services of the firmware that runs now: ports by their names come online */
void lga_aoc_ports_online(const struct aoc_ipc *shared, const struct aoc_service *services, uint32_t count);
/* bells that rang: their clients told, their sleepers woken; and ports opened meanwhile come online */
void lga_aoc_ports_serve(uint32_t bells);
void lga_aoc_ports_offline(void);

/* ---- hakios.lga_aoc.c ---- */
bool lga_aoc_may_be_used(void);
/* the firmware is given up for this reason, if none was named before */
void lga_aoc_give_up(const char *who, const char *why);

#endif /* _HAKIOS_LGA_AOC_INTERNAL_H_ */
