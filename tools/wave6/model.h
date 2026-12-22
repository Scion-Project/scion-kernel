// SPDX-License-Identifier: MIT-0
/*
 * tools/wave6/model.h: a model of a Wave6 video codec's registers and firmware, for the tests of drivers/media/wave6/
 * (tools/wave6_cmd_test.c, tools/wave6_dec_test.c, tools/wave6_enc_test.c).
 *
 * WHAT IT IS, AND IS NOT. It is the protocol as the two public drivers named in hakios.wave6_regs.h speak it, held to
 * strictly: every rule the headers claim to keep is a violation here when it is broken. It knows no video: an access
 * unit is a small made-up record, a "decoded" picture is that record's number written into the corners of the client's
 * frame, an "encoded" one a record in the stream buffer. There is no recording of a real one to replay: nothing here
 * says that the firmware on a Pixel 10 agrees.
 */
#ifndef WAVE6_MODEL_H
#define WAVE6_MODEL_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hakios.wave6_dec.h"
#include "hakios.wave6_enc.h"

extern unsigned long checks, failed;
extern const char *current;
#define CHECK(cond) do { checks++; if (!(cond)) { failed++; if (failed < 30) { printf("FAIL %s:%d [%s]: %s\n", __FILE__, __LINE__, current, #cond); } } } while (0)

/* the block's memory: above 4 GB, so that a forgotten top half shows */
#define MEM_BASE        0x180000000ull
#define MEM_BYTES       0x4000000u
#define SESSION_BASE    MEM_BASE
#define SESSION_BYTES   0x1800000u
#define TEMP_BASE       (MEM_BASE + 0x1800000u)
#define FRAMES_BASE     (MEM_BASE + 0x2000000u)
#define FRAME_STEP      0x100000u
#define NFRAMES         32

struct hdr {
	uint32_t magic, width, height, crop_l, crop_r, crop_t, crop_b, refs, reorder, motion, depth, chroma, refuse;
};
#define HDR_MAGIC       0x31524448u

struct au {
	uint32_t magic, poc, sync, flags;
};
#define AU_MAGIC        0x31305541u
#define AU_REFUSED      1u      /* the command itself is refused */
#define AU_FAILED       2u      /* taken, and the result says it failed */
#define AU_CONCEALED    4u      /* decoded with blocks in error */
#define AU_HANG         8u      /* taken, and no interrupt */
#define AU_RESIZE       16u
#define AU_ODD_DECODED  32u     /* decoded into a frame nobody gave */
#define AU_ODD_SHOWN    64u     /* shown from a frame nobody gave */
#define AU_RELEASE      128u    /* its frame let go of, never to be shown */
#define AU_RELEASE_MANY 256u    /* a count of released frames that cannot be */
#define AU_NO_FRAME     512u    /* the note that it had no frame of its own to decode into */
#define AU_ODD_EMPTY    1024u   /* shown from a frame that has no picture yet */

struct picture {
	uint32_t y, uv, poc;
	bool lent, decoded;
};

struct range {
	uint32_t at, bytes;
};

struct coded {
	uint32_t magic, tag, index;
};
#define CODED_MAGIC     0x31444f43u

struct model {
	uint32_t reg[0x1000 / 4];
	uint8_t *mem;
	/* the block */
	bool running, asleep;
	uint32_t version, std1, feature;
	uint32_t reasons, instances;            /* latched by the test's interrupt handler */
	/* one instance */
	bool open, header, result, flushed, decode_order;
	uint32_t std, id;
	struct hdr hdr;
	uint32_t registered;
	struct picture pic[40];
	struct range used[256];                 /* everything the host gave the block */
	uint32_t nused;
	uint32_t shown_y, decoded_y, released[4], nreleased, odd_released, note, success, damage, end;
	/* the encoder */
	uint32_t e_index, e_bytes, e_at, e_type, e_source, e_skipped, e_success, e_count, e_param[0x200 / 4];
	uint32_t e_force_index, e_force_bytes, e_force_at, e_force_source;
	bool e_params_set, e_fb_set, e_ended;
	uint32_t e_refs, e_motion, e_sources, e_delay;
	/* what the test asks for */
	bool hang_cmd, boot_fails, no_interrupt, forget_product;
	uint32_t refuse_cmd, refuse_why, refuse_times, id_next;
	/* what the host did wrong */
	uint32_t violations;
	char why[200];
	uint32_t n_cmds, n_naps;
};

extern struct model M;
extern struct wave6_io io;
extern const struct wave6_chip chip;
extern char said[200];

void model_reset(void);
void violation(const char *what);
uint8_t *mem_at(uint64_t at, uint64_t bytes);
uint64_t frame_y(int f);
uint64_t frame_uv(int f, const struct vcodec_layout *l);

/* the parts of the firmware that are a codec's: model_dec.c, model_enc.c. True: taken. */
bool model_dec_command(uint32_t cmd);
bool model_enc_command(uint32_t cmd);
void model_dec_result(void);
void model_enc_result(void);
void interrupt_raise(uint32_t reason);
/* a range the host gave the block: inside its memory, and apart from every other */
void claim(uint32_t at, uint32_t bytes, const char *what);

int finish(const char *name);

#endif
