/* SPDX-License-Identifier: MIT-0 */
/*
 * The constant bank of a PowerVR 71.x core's shader processor (PVR_BANK_CONSTANT): 128 common numbers an instruction
 * can name instead of a register.
 *
 * Source: measured. The vendor's compiler was given `a ^ number` for five hundred numbers; for fifty-five it named one
 * of the table directly. Others it made with a mask whose width and place are bytes of a number in the table, which
 * gives five bits of each of those bytes. What was not seen is not known, and asking for it is refused.
 */
#ifndef PVR_CONSTANTS_H
#define PVR_CONSTANTS_H

#include <stdbool.h>
#include <stdint.h>

#define PVR_CONSTANTS   128u

/* false when a bit of `needed` is not known; `value` is then left alone */
bool pvr_constant(uint32_t index, uint32_t needed, uint32_t *value);

/* 65536. A logic instruction of four words that reads it stopped a core for good, FreeSilicon's Mesa driver found
 * (src/imagination/pco/pco_binary_volcanic.c), so it can be read here, but nobody is told of it */
#define PVR_CONSTANT_STOPS      0x73u

/* where a number is; false: it is not in the table, nobody saw it there, or it is the one above */
bool pvr_constant_find(uint32_t value, uint32_t *index);

#endif /* PVR_CONSTANTS_H */
