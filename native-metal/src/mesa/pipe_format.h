/* SPDX-License-Identifier: MIT */
/* Metal's pixel formats as Mesa's code names them: a back end's (its formats are its own). */
#ifndef NM_PIPE_FORMAT_H
#define NM_PIPE_FORMAT_H

#include <stdint.h>

#include "util/format/u_formats.h"

/* An uncompressed colour format of one plane, as the back end keeps it; PIPE_FORMAT_NONE for any other */
enum pipe_format mm_pipe_format(uint64_t mtl_format);

#endif /* NM_PIPE_FORMAT_H */
