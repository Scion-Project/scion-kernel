/* SPDX-License-Identifier: MIT-0 */
/* The memory of the tests' GPU (driver/gpu/pvr_fake.h) for the reader of command lists: memory_at() and memory_in() of
 * pvr_stream_test.h, which only a test of the streams alone has another way. */
#ifndef PVR_FAKE_MEMORY_H
#define PVR_FAKE_MEMORY_H

struct pvr_fake;

/* whose memory is read from now on; NULL: nobody's */
void pvr_fake_memory(struct pvr_fake *fake);

#endif /* PVR_FAKE_MEMORY_H */
