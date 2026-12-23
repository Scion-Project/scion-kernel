/* SPDX-License-Identifier: MIT-0 */
/* The functions native-metal has no Apple code for: what its blits and its conversions of held formats are drawn with. */
#ifndef PVR_BUILTIN_H
#define PVR_BUILTIN_H

#include "pvr_device.h"

#include "mm_pipeline.h"

struct nir_shader;
struct mesa_blake3;

/* one of them, with what it is made for. kind 0: none */
struct pvr_builtin {
	enum mm_builtin_shader kind;
	const struct mm_conv_key *conv; /* MM_FS_CONVERT */
	const float *solid;             /* MM_FS_SOLID: four */
};

const char *pvr_builtin_name(enum mm_builtin_shader kind);

/* NULL with the error set. ralloc_free() it */
struct nir_shader *pvr_builtin_nir(const struct pvr_builtin *builtin);
void pvr_builtin_hash(struct mesa_blake3 *b, const struct pvr_builtin *builtin);

#endif /* PVR_BUILTIN_H */
