/* SPDX-License-Identifier: MIT-0 */
/*
 * Jobs given to the GPU and waited for, the same for the phone's and the tests'. native-metal knows one line of jobs, and
 * takes a number for "everything up to here"; the core has a queue for pictures and one for compute. So its number is the
 * last place of both queues, and waiting for it is waiting for both.
 */
#ifndef PVR_SUBMIT_H
#define PVR_SUBMIT_H

#include "pvr_gpu.h"

/* mm_gpu_ops.submit: `work` is a struct pvr_work *, or 0 for a pass that has nothing to do: that is a number too */
bool pvr_submit(void *gpu, uint64_t work, uint64_t none, uint64_t *number);
/* mm_gpu_ops.wait: 0 all are over, 1 not in `ns` (for each queue), -1 the kernel did not say. Which one failed is
 * pvr_submit_failed()'s to say: the last job of a queue may well be another command buffer's */
int pvr_submit_wait(void *gpu, uint64_t number, uint64_t ns);
/* whether this one, which is over, did not come to its end */
bool pvr_submit_failed(struct pvr_gpu *gpu, const struct pvr_work *work);

#endif /* PVR_SUBMIT_H */
