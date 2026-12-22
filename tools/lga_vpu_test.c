// SPDX-License-Identifier: MIT-0
/* The Tensor G5's video codec powered, looked at and powered off (drivers/media/lga) against a model of its subsystem. */
#include <stdio.h>
#include <string.h>
#include "hakios.lga_vpu_seq.h"

static struct {
	bool on, refuse_on, refuse_off;
	unsigned busy, cmd_busy;        /* polls until each reads 0; ~0: never */
	uint32_t pc, fill;
	unsigned reads, reads_off, on_calls, off_calls, off_busy;
	uint64_t waited;
	uint32_t seen;                  /* bit i: lga_vpu_regs[i] was read */
} m;

static unsigned checks, failed;
#define OK(c) do { checks++; if (!(c)) { failed++; printf("lga-vpu: line %d: %s\n", __LINE__, #c); } } while (0)

static uint32_t
down(unsigned *n)
{
	if (*n == 0) {
		return 0;
	}
	if (*n != ~0u) {
		(*n)--;
	}
	return 1;
}

static uint32_t
rd(void *ctx, uint32_t off)
{
	OK(ctx == &m);
	OK((off & 3) == 0 && off < LGA_VPU_SIZE);
	m.reads++;
	m.reads_off += !m.on;
	for (size_t i = 0; i < LGA_VPU_REGS; i++) {
		m.seen |= lga_vpu_regs[i].off == off ? 1u << i : 0;
	}
	if (m.fill != 0) {
		return m.fill;
	}
	switch (off) {
	case 0x04: return m.pc;
	case 0x70: return down(&m.cmd_busy);
	case 0x7c: return down(&m.busy);
	case 0x9c: return 0x20;
	default: return 0;
	}
}

static const char *
power(void *ctx, bool on)
{
	OK(ctx == &m);
	if (on) {
		m.on_calls++;
		if (m.refuse_on) {
			return "refused on";
		}
	} else {
		m.off_calls++;
		m.off_busy += m.busy != 0 || m.cmd_busy != 0;
		if (m.refuse_off) {
			return "refused off";
		}
	}
	m.on = on;
	return NULL;
}

static void
wait(void *ctx, uint32_t us)
{
	OK(ctx == &m);
	m.waited += us;
}

static const struct lga_vpu_hw hw = { rd, power, wait, &m };
static struct lga_vpu_state s;

static const char *
look(void)
{
	memset(&s, 0xa5, sizeof(s));    /* what was there before is not to be taken for an answer */
	return lga_vpu_look(&hw, &s);
}

static void
fresh(void)
{
	memset(&m, 0, sizeof(m));
}

static bool
says(const char *text, const char *part)
{
	return text != NULL && strstr(text, part) != NULL;
}

static void
numbers(void)
{
	const char *why = NULL;

	/* the phone's device tree: codec3p's registers, interrupt 0x232, its reserved memory */
	OK(LGA_VPU_PA == 0x3f140000ULL && LGA_VPU_SIZE == 0x8000 && LGA_VPU_IRQ == 0x232);
	OK(LGA_VPU_FW_PA == 0xa1000000ULL && LGA_VPU_FW_RESERVED == 2u << 20 && LGA_VPU_FW_MAX == 1u << 20);
	OK(sizeof(lga_vpu_streams) / sizeof(lga_vpu_streams[0]) == 14);
	for (size_t i = 0; i < 14; i++) {
		OK((lga_vpu_streams[i] & 0xffb0) == 0x8900 || (lga_vpu_streams[i] & 0xfff7) == 0x8940);
		for (size_t j = 0; j < i; j++) {
			OK(lga_vpu_streams[i] != lga_vpu_streams[j]);
		}
	}
	OK(!lga_vpu_chip.sized);        /* until a phone has said which Wave6 it has */
	OK(lga_vpu_chip.caps == &lga_vpu_caps && lga_vpu_chip.instances == 32);
	OK(lga_vpu_chip.temp == 3u << 20 && lga_vpu_chip.work_dec == 3u << 19 && lga_vpu_chip.work_enc == 3u << 19);
	for (uint32_t codec = 0; codec < VCODEC_CODECS; codec++) {
		for (int encode = 0; encode < 2; encode++) {
			bool have = codec == VCODEC_H264 || codec == VCODEC_HEVC;

			for (uint32_t format = 0; format < VCODEC_FORMATS; format++) {
				OK((vcodec_cap_find(&lga_vpu_caps, codec, encode, format, 1920, 1080, &why) != NULL) == have);
				OK((vcodec_cap_find(&lga_vpu_caps, codec, encode, format, 4096, 4096, &why) != NULL) == have);
				OK(vcodec_cap_find(&lga_vpu_caps, codec, encode, format, 4098, 1080, &why) == NULL);
				OK((vcodec_cap_find(&lga_vpu_caps, codec, encode, format, 64, 64, &why) != NULL) == (have && !encode));
				OK((vcodec_cap_find(&lga_vpu_caps, codec, encode, format, 256, 128, &why) != NULL) == have);
				OK(vcodec_cap_find(&lga_vpu_caps, codec, encode, format, 62, 64, &why) == NULL);
			}
		}
	}
}

static void
good(void)
{
	fresh();
	OK(look() == NULL);
	OK(!m.on && m.on_calls == 1 && m.off_calls == 1 && m.reads_off == 0);
	OK(s.read && !s.left_on);
	OK(m.seen == (1u << LGA_VPU_REGS) - 1);
	OK(m.reads == LGA_VPU_REGS + 2 && m.waited == 0);
	OK(says(lga_vpu_verdict(&s), "has not run"));
	for (size_t i = 0; i < LGA_VPU_REGS; i++) {
		OK(s.value[i] == (lga_vpu_regs[i].off == 0x9c ? 0x20 : 0));
	}

	/* busy for a while, one register after the other */
	fresh();
	m.busy = 5;
	m.cmd_busy = 9;
	OK(look() == NULL && !m.on && m.off_busy == 0 && !s.left_on);
	OK(m.waited >= 8 * 1000 && m.waited <= 14 * 1000);
	/* the last try counts */
	fresh();
	m.busy = LGA_VPU_IDLE_POLLS;    /* one read of it is the look's */
	OK(look() == NULL && m.waited == (LGA_VPU_IDLE_POLLS - 1) * 1000);
}

static void
bad(void)
{
	fresh();
	m.refuse_on = true;
	OK(says(look(), "refused on"));
	OK(m.reads == 0 && m.off_calls == 0 && !s.read && !s.left_on);

	fresh();
	m.refuse_off = true;
	OK(says(look(), "refused off"));
	OK(s.read && s.left_on);

	for (int which = 0; which < 2; which++) {
		fresh();
		*(which ? &m.busy : &m.cmd_busy) = ~0u;
		OK(says(look(), "left on"));
		OK(m.on && m.off_calls == 0 && s.read && s.left_on);
		OK(m.waited == 500 * 1000);     /* half a second and no more */
	}

	/* what the registers say */
	fresh();
	m.pc = 0x1234;
	OK(look() == NULL && says(lga_vpu_verdict(&s), "something before this kernel") && !lga_vpu_untouched(&s));
	fresh();
	OK(look() == NULL && lga_vpu_untouched(&s));
	s.value[1] = 1;                 /* a start asked for */
	OK(says(lga_vpu_verdict(&s), "something before this kernel") && !lga_vpu_untouched(&s));
	s.value[1] = 0;
	s.read = false;
	OK(!lga_vpu_untouched(&s));
	fresh();
	m.fill = 0xffffffffu;
	OK(look() != NULL && says(lga_vpu_verdict(&s), "ones"));
	memset(s.value, 0, sizeof(s.value));
	OK(says(lga_vpu_verdict(&s), "reads 0"));
	memset(s.value, 0xff, sizeof(s.value));
	s.value[LGA_VPU_REGS - 1] = 0;
	OK(!says(lga_vpu_verdict(&s), "as ones"));
}

int
main(void)
{
	numbers();
	good();
	bad();
	printf("lga-vpu: %u checks, %u failed\n", checks, failed);
	return failed != 0;
}
