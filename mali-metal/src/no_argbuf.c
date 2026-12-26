/* SPDX-License-Identifier: MIT */
/*
 * What a function takes out of argument buffers (native-metal/include/mm_argbuf.h): nothing yet, on the Mali. Its shader
 * cache has no room for the list, so what such a function looks for is the null it has always been here: a texture or
 * a buffer of zeros.
 */
#include "mm_argbuf.h"

bool
mm_argument_buffers(void)
{
   return false;
}

const struct mm_argbuf *
mm_pipeline_argbuf(const struct mm_pipeline *p, unsigned stage)
{
   (void)p, (void)stage;
   return NULL;
}

const struct mm_argbuf *
mm_kernel_argbuf(const struct mm_kernel *k)
{
   (void)k;
   return NULL;
}
