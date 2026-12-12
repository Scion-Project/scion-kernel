/* SPDX-License-Identifier: MIT-0 */
/*
 * tools/s2mpb02_flash_test.c: drivers/camera/exynos/hakios.s2mpb02_flash.h on a computer, under the address and
 * undefined-behaviour sanitizers (tools/s2mpb02-flash-test.sh). The rules of the Galaxy S9's flashlight on iOS 27 (the
 * fork's bsd/dev/starlte_torch.c, torch=1).
 *
 * What is checked:
 *   - the allow-list, exhaustively over every address, register, mask and value: only the flash block's torch bits of
 *     the S2MPB02 (0x59), each only to the value the torch uses; never the cameras' supplies (the LDO and buck registers),
 *     never the flash current or the flash timer (the high nibbles of FLED_CUR1 and FLED_TIME1), never a torch current
 *     above 60 mA (code 3) or of 0;
 *   - the write helper on a pretend bus that records every access: a change off the list refused with no access at all;
 *     on the list read, other bits kept, written, read back; bus errors and read-back failures reported;
 *   - the set-up: exactly Android's sequence on a pretend chip, the flash nibbles left as they were, and nothing else
 *     of the chip changed; a current above the cap refused at its step with nothing after it written;
 *   - torch_ma= kept within 20-60 mA, torch_max_s= within 5-120 s;
 *   - when it is lit: dark at level 0; any level above 0 lit; dark after torch_max_s and staying dark until asked anew;
 *     dark at 45 C and above until asked anew; with no temperature known at most 30 s; a time going backwards is dark.
 */
#include <stdio.h>
#include <string.h>

#include "../drivers/camera/exynos/hakios.s2mpb02_flash.h"

static unsigned long checks, failures;

#define CHECK(cond, ...) do { checks++; if (!(cond)) { if (failures++ < 60) { printf("FAIL %s:%d: ", __FILE__, __LINE__); \
	printf(__VA_ARGS__); printf("\n"); } } } while (0)

struct fake {
	uint8_t regs[128][256];
	unsigned reads, writes;
	int fail_read_at, fail_write, stuck;
};

static int
fake_read(void *ctx, uint8_t addr, uint8_t reg, uint8_t *v)
{
	struct fake *f = ctx;

	f->reads++;
	if (f->fail_read_at != 0 && (int)f->reads == f->fail_read_at) {
		return -1;
	}
	*v = f->regs[addr & 0x7f][reg];
	return 0;
}

static int
fake_write(void *ctx, uint8_t addr, uint8_t reg, uint8_t v)
{
	struct fake *f = ctx;

	f->writes++;
	if (f->fail_write) {
		return -1;
	}
	if (!f->stuck) {
		f->regs[addr & 0x7f][reg] = v;
	}
	return 0;
}

static void
fake_init(struct fake *f, struct s2mpb02_flash_bus *bus)
{
	memset(f, 0, sizeof(*f));
	for (int a = 0; a < 128; a++) {
		for (int r = 0; r < 256; r++) {
			f->regs[a][r] = (uint8_t)(a * 7 + r * 13 + 1);
		}
	}
	bus->ctx = f;
	bus->read = fake_read;
	bus->write = fake_write;
}

static bool
by_hand(unsigned addr, unsigned reg, unsigned mask, unsigned value)
{
	if (addr != 0x59 || mask == 0) {
		return false;
	}
	switch (reg) {
	case 0x12: return (mask & ~0xC8u) == 0 && (value & mask) == 0;
	case 0x13: return mask == 0xFF && value == 0x38;
	case 0x14: return mask == 0x0F && (value & 0xF) >= 1 && (value & 0xF) <= 3;
	case 0x15: return mask == 0x0F && (value & 0xF) == 0xF;
	}
	return false;
}

static void
test_allow_list(void)
{
	/* every register and mask of every address with a spread of values; the chip's every value */
	static const uint8_t values[] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x0F, 0x38, 0x80, 0xC0, 0xF3, 0xFF };

	for (unsigned addr = 0; addr < 128; addr++) {
		for (unsigned reg = 0; reg < 256; reg++) {
			for (unsigned mask = 0; mask < 256; mask++) {
				unsigned nv = addr == 0x59 ? 256 : sizeof(values);

				for (unsigned i = 0; i < nv; i++) {
					unsigned value = addr == 0x59 ? i : values[i];
					bool may = s2mpb02_flash_may_write((uint8_t)addr, (uint8_t)reg, (uint8_t)mask, (uint8_t)value);

					CHECK(may == by_hand(addr, reg, mask, value), "addr %#x reg %#x mask %#x value %#x: %d", addr, reg,
					    mask, value, may);
				}
			}
		}
	}
	for (unsigned v = 0; v < 256; v++) {
		CHECK(!s2mpb02_flash_may_write(0x59, 0x14, 0xF0, (uint8_t)v), "the flash current, %#x", v);
		CHECK(!s2mpb02_flash_may_write(0x59, 0x14, 0xFF, (uint8_t)v), "the whole FLED_CUR1, %#x", v);
		CHECK(!s2mpb02_flash_may_write(0x59, 0x15, 0xF0, (uint8_t)v), "the flash timer, %#x", v);
	}
	for (unsigned code = 4; code < 16; code++) {
		CHECK(!s2mpb02_flash_may_write(0x59, 0x14, 0x0F, (uint8_t)code), "a torch of %u mA", code * 20);
	}
	CHECK(!s2mpb02_flash_may_write(0x59, 0x14, 0x0F, 0), "a torch of 0 mA");
}

static void
test_write_helper(void)
{
	struct s2mpb02_flash_bus bus;
	struct fake f;
	uint8_t was, now;
	int r;

	fake_init(&f, &bus);
	for (unsigned addr = 0; addr < 128; addr++) {
		for (unsigned reg = 0; reg < 256; reg++) {
			static const uint8_t masks[] = { 0x01, 0x0F, 0xF0, 0xC8, 0xFF };

			for (unsigned m = 0; m < sizeof(masks); m++) {
				uint8_t value = reg == 0x13 ? 0x38 : reg == 0x14 ? 0x02 : reg == 0x15 ? 0x0F : 0x00;

				if (by_hand(addr, reg, masks[m], value)) {
					continue;
				}
				f.reads = f.writes = 0;
				r = s2mpb02_flash_set_bits(&bus, (uint8_t)addr, (uint8_t)reg, masks[m], value, NULL, NULL);
				CHECK(r == S2MPB02_FLASH_REFUSED && f.reads == 0 && f.writes == 0,
				    "addr %#x reg %#x mask %#x: result %d, %u reads, %u writes", addr, reg, masks[m], r, f.reads, f.writes);
			}
		}
	}
	/* the cameras' supplies (LDO and buck registers of the S2MPB02) in particular */
	for (unsigned reg = 0x01; reg < 0x12; reg++) {
		fake_init(&f, &bus);
		r = s2mpb02_flash_set_bits(&bus, 0x59, (uint8_t)reg, 0xFF, 0x00, NULL, NULL);
		CHECK(r == S2MPB02_FLASH_REFUSED && f.reads == 0 && f.writes == 0, "supply reg %#x: %d", reg, r);
	}
	for (unsigned reg = 0x16; reg < 0x40; reg++) {
		fake_init(&f, &bus);
		r = s2mpb02_flash_set_bits(&bus, 0x59, (uint8_t)reg, 0x80, 0x80, NULL, NULL);
		CHECK(r == S2MPB02_FLASH_REFUSED && f.reads == 0 && f.writes == 0, "supply reg %#x: %d", reg, r);
	}

	fake_init(&f, &bus);
	f.regs[0x59][0x14] = 0xC7;
	r = s2mpb02_flash_set_bits(&bus, 0x59, 0x14, 0x0F, 0x02, &was, &now);
	CHECK(r == S2MPB02_FLASH_OK && was == 0xC7 && now == 0xC2 && f.reads == 2 && f.writes == 1,
	    "FLED_CUR1: %d %#x -> %#x (%u reads %u writes)", r, was, now, f.reads, f.writes);
	fake_init(&f, &bus);
	f.regs[0x59][0x13] = 0x38;
	CHECK(s2mpb02_flash_set_bits(&bus, 0x59, 0x13, 0xFF, 0x38, NULL, NULL) == S2MPB02_FLASH_OK && f.writes == 0,
	    "FLED_CTRL2 already Android's: written");
	fake_init(&f, &bus);
	f.stuck = 1;
	f.regs[0x59][0x15] = 0x00;
	CHECK(s2mpb02_flash_set_bits(&bus, 0x59, 0x15, 0x0F, 0x0F, NULL, NULL) == S2MPB02_FLASH_READBACK, "read-back");
	fake_init(&f, &bus);
	f.fail_read_at = 1;
	CHECK(s2mpb02_flash_set_bits(&bus, 0x59, 0x15, 0x0F, 0x0F, NULL, NULL) == S2MPB02_FLASH_BUS && f.writes == 0,
	    "the first read failing");
	fake_init(&f, &bus);
	f.fail_write = 1;
	f.regs[0x59][0x15] = 0;
	CHECK(s2mpb02_flash_set_bits(&bus, 0x59, 0x15, 0x0F, 0x0F, NULL, NULL) == S2MPB02_FLASH_BUS, "the write failing");
}

static void
test_setup(void)
{
	struct s2mpb02_flash_bus bus;
	static struct fake f, before;
	unsigned step = 99;

	for (uint32_t code = 1; code <= 3; code++) {
		fake_init(&f, &bus);
		f.regs[0x59][0x12] = 0xFF;
		f.regs[0x59][0x14] = 0xA0;
		f.regs[0x59][0x15] = 0x70;
		before = f;
		CHECK(s2mpb02_flash_setup(&bus, code, &step) == S2MPB02_FLASH_OK, "code %u: set-up failed at %u", code, step);
		CHECK(f.regs[0x59][0x12] == 0x37, "code %u: FLED_CTRL1 %#x", code, f.regs[0x59][0x12]);
		CHECK(f.regs[0x59][0x13] == 0x38, "code %u: FLED_CTRL2 %#x", code, f.regs[0x59][0x13]);
		CHECK(f.regs[0x59][0x14] == (0xA0 | code), "code %u: FLED_CUR1 %#x (the flash nibble kept)", code, f.regs[0x59][0x14]);
		CHECK(f.regs[0x59][0x15] == 0x7F, "code %u: FLED_TIME1 %#x (the flash timer kept)", code, f.regs[0x59][0x15]);
		for (int a = 0; a < 128; a++) {
			for (int r = 0; r < 256; r++) {
				if (a == 0x59 && r >= 0x12 && r <= 0x15) {
					continue;
				}
				CHECK(f.regs[a][r] == before.regs[a][r], "code %u: %#x reg %#x changed", code, a, r);
			}
		}
	}
	fake_init(&f, &bus);
	before = f;
	CHECK(s2mpb02_flash_setup(&bus, 4, &step) == S2MPB02_FLASH_REFUSED && step == 1, "80 mA: not refused at step 1 (%u)",
	    step);
	CHECK(f.regs[0x59][0x14] == before.regs[0x59][0x14] && f.regs[0x59][0x15] == before.regs[0x59][0x15] &&
	    f.regs[0x59][0x13] == before.regs[0x59][0x13], "80 mA: written after the refusal");
	CHECK(s2mpb02_flash_setup(&bus, 0, &step) == S2MPB02_FLASH_REFUSED, "0 mA taken");

	CHECK(s2mpb02_torch_code(0) == 2, "the default current");
	for (uint32_t ma = 1; ma < 100000; ma += 7) {
		uint32_t c = s2mpb02_torch_code(ma);

		CHECK(c >= 1 && c <= S2MPB02_TORCH_CODE_CAP, "torch_ma=%u: code %u", ma, c);
		CHECK(c == 1 || c * 20 <= ma, "torch_ma=%u: code %u is more", ma, c);
	}
	CHECK(s2mpb02_torch_code(0xffffffffu) == 3, "the largest torch_ma=");
	CHECK(s2mpb02_torch_secs(0) == 30 && s2mpb02_torch_secs(1) == 5 && s2mpb02_torch_secs(9999) == 120 &&
	    s2mpb02_torch_secs(60) == 60, "torch_max_s=");
}

static void
test_when(void)
{
	struct s2mpb02_torch_state st;
	int why;

	/* dark at 0, lit above */
	memset(&st, 0, sizeof(st));
	CHECK(s2mpb02_torch_step(&st, 1000, 0, 1, 250, &why) == S2MPB02_TORCH_DARK, "level 0 lit");
	CHECK(s2mpb02_torch_step(&st, 1000, 1, 2, 250, &why) == S2MPB02_TORCH_LIT, "level 1 dark");
	CHECK(s2mpb02_torch_step(&st, 1000, 1000, 3, 250, &why) == S2MPB02_TORCH_LIT, "level 1000 dark");

	/* every torch_max_s, a known cool battery: lit until the limit, then dark until asked anew */
	for (uint32_t asked = 0; asked <= 200; asked += 5) {
		uint32_t limit = s2mpb02_torch_secs(asked);
		uint64_t last_lit = 0;

		memset(&st, 0, sizeof(st));
		st.max_s = asked;
		for (uint64_t t = 0; t <= 300; t++) {
			if (s2mpb02_torch_step(&st, 5000000 + t * 1000000, 1000, 7, 300, &why) == S2MPB02_TORCH_LIT) {
				last_lit = t;
			}
		}
		CHECK(last_lit + 1 == limit, "torch_max_s=%u: lit for %llu s", asked, (unsigned long long)last_lit + 1);
		CHECK(st.timeouts == 1, "torch_max_s=%u: %u timeouts", asked, st.timeouts);
		CHECK(s2mpb02_torch_step(&st, 400000000, 1000, 8, 300, &why) == S2MPB02_TORCH_LIT, "asked anew: dark");
	}
	/* no temperature: at most 30 s whatever torch_max_s */
	memset(&st, 0, sizeof(st));
	st.max_s = 120;
	{
		uint64_t lit = 0;

		for (uint64_t t = 0; t <= 200; t++) {
			lit += s2mpb02_torch_step(&st, t * 1000000, 500, 1, S2MPB02_TORCH_NO_TEMP_DC, &why) == S2MPB02_TORCH_LIT;
		}
		CHECK(lit == 30, "no temperature: lit %llu s", (unsigned long long)lit);
	}
	/* hot: dark, and stays dark for that request even when it cools */
	memset(&st, 0, sizeof(st));
	CHECK(s2mpb02_torch_step(&st, 0, 1000, 1, 449, &why) == S2MPB02_TORCH_LIT, "44.9 C dark");
	CHECK(s2mpb02_torch_step(&st, 1000000, 1000, 1, 450, &why) == S2MPB02_TORCH_DARK && why == S2MPB02_WHY_HOT, "45 C lit");
	CHECK(s2mpb02_torch_step(&st, 2000000, 1000, 1, 300, &why) == S2MPB02_TORCH_DARK, "cooled: lit without a new request");
	CHECK(s2mpb02_torch_step(&st, 3000000, 1000, 2, 300, &why) == S2MPB02_TORCH_LIT, "cooled and asked anew: dark");
	CHECK(s2mpb02_torch_step(&st, 4000000, 1000, 3, 600, &why) == S2MPB02_TORCH_DARK, "60 C lit");
	/* a time going backwards */
	memset(&st, 0, sizeof(st));
	CHECK(s2mpb02_torch_step(&st, 9000000, 1000, 1, 300, &why) == S2MPB02_TORCH_LIT, "lit");
	CHECK(s2mpb02_torch_step(&st, 1000000, 1000, 1, 300, &why) == S2MPB02_TORCH_DARK, "a time going backwards lit");
}

int
main(void)
{
	test_allow_list();
	test_write_helper();
	test_setup();
	test_when();
	printf("s2mpb02_flash_test: %lu checks, %lu failed\n", checks, failures);
	return failures != 0;
}
