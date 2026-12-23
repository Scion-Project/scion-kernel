/* SPDX-License-Identifier: MIT-0 */
/* drivers/soc/i2c/hakios.soft_i2c.h against chips that see nothing but the two wires (tools/sensors/wire.h). tools/soft-i2c-test.sh */
#include <stdlib.h>
#include "hakios.soft_i2c.h"
#include "sensors/wire.h"

#define CHECK(ok) do { \
	if (!(ok)) { \
		fprintf(stderr, "soft_i2c_test: line %d: %s\n", __LINE__, #ok); \
		exit(1); \
	} \
} while (0)

static struct wire w;
static uint8_t regs[256], other_regs[256];
static unsigned writes;

static uint8_t
reg_read(struct wire_chip *c, uint8_t reg, unsigned index)
{
	return ((uint8_t *)c->ctx)[(uint8_t)(reg + index)];
}

static void
reg_write(struct wire_chip *c, uint8_t reg, unsigned index, uint8_t value)
{
	writes++;
	((uint8_t *)c->ctx)[(uint8_t)(reg + index)] = value;
}

static void set(void *ctx, enum soft_i2c_wire wire, bool high) { wire_set(ctx, wire == SOFT_I2C_CLOCK, high); }
static bool get(void *ctx, enum soft_i2c_wire wire) { return wire_get(ctx, wire == SOFT_I2C_CLOCK); }
static void wait_us(void *ctx, uint32_t us) { wire_wait(ctx, us); }
static const struct soft_i2c bus = { set, get, wait_us, &w };
static struct wire_chip chip, other;

static void
fresh(void)
{
	chip = (struct wire_chip){ .address = 0x39, .read = reg_read, .write = reg_write, .ctx = regs };
	other = (struct wire_chip){ .address = 0x77, .read = reg_read, .write = reg_write, .ctx = other_regs };
	wire_init(&w);
	wire_add(&w, &chip);
	wire_add(&w, &other);
	for (int i = 0; i < 256; i++) {
		regs[i] = (uint8_t)(i * 7 + 3);
		other_regs[i] = (uint8_t)~i;
	}
	writes = 0;
}

/* after every message: both wires let go, a stop for the start, no rule broken */
static void
left_well(void)
{
	if (w.broken != NULL) {
		fprintf(stderr, "soft_i2c_test: the master broke a rule: %s\n", w.broken);
		exit(1);
	}
	CHECK(w.clock && w.data && !w.busy);
}

int
main(void)
{
	uint8_t in[32], reg = 0x90;

	/* a read of registers: the address written, a start again, the bytes in order */
	fresh();
	CHECK(soft_i2c_transfer(&bus, 0x39, &reg, 1, in, 5) == NULL);
	CHECK(memcmp(in, regs + 0x90, 5) == 0);
	CHECK(w.starts == 2 && w.repeated == 1 && w.stops == 1);
	CHECK(other.messages == 0);
	left_well();
	/* fast mode allows 400000 bits a second: 9 bits a byte, 8 bytes on the wire */
	CHECK(w.now_us - 100 >= 8 * 9 * 5 / 2);

	/* the other chip on the same wires */
	reg = 0x0d;
	CHECK(soft_i2c_transfer(&bus, 0x77, &reg, 1, in, 32) == NULL);
	CHECK(memcmp(in, other_regs + 0x0d, 32) == 0);
	CHECK(chip.messages == 2);
	left_well();

	/* a write */
	CHECK(soft_i2c_transfer(&bus, 0x39, (const uint8_t[]){ 0x10, 0xa5, 0x00, 0xff }, 4, NULL, 0) == NULL);
	CHECK(writes == 3 && regs[0x10] == 0xa5 && regs[0x11] == 0 && regs[0x12] == 0xff);
	left_well();
	/* a read with nothing written before it, and only a knock */
	CHECK(soft_i2c_transfer(&bus, 0x39, NULL, 0, in, 1) == NULL && in[0] == regs[chip.reg]);
	CHECK(soft_i2c_transfer(&bus, 0x39, NULL, 0, NULL, 0) == NULL);
	CHECK(writes == 3);
	left_well();

	/* nobody there; the reserved addresses are not even tried */
	fresh();
	CHECK(soft_i2c_transfer(&bus, 0x20, &reg, 1, in, 1) != NULL);
	CHECK(w.starts == 1 && w.stops == 1);
	left_well();
	const unsigned starts = w.starts;
	CHECK(soft_i2c_transfer(&bus, 0x7e, &reg, 1, NULL, 0) != NULL);
	CHECK(soft_i2c_transfer(&bus, 0x00, &reg, 1, NULL, 0) != NULL);
	CHECK(w.starts == starts);

	/* a byte not taken: the rest is not sent */
	fresh();
	chip.refuse_byte = 2;
	CHECK(soft_i2c_transfer(&bus, 0x39, (const uint8_t[]){ 0x10, 1, 2, 3 }, 4, NULL, 0) != NULL);
	CHECK(writes == 1 && regs[0x12] != 2 && regs[0x13] != 3);
	left_well();

	/* a chip that thinks: waited for. One that never ends: given up, in bounded time, and the wires let go */
	fresh();
	chip.stretch_us = 300;
	reg = 0x20;
	CHECK(soft_i2c_transfer(&bus, 0x39, &reg, 1, in, 3) == NULL && memcmp(in, regs + 0x20, 3) == 0);
	left_well();
	fresh();
	chip.stretch_us = 1000000;
	CHECK(soft_i2c_transfer(&bus, 0x39, &reg, 1, in, 3) != NULL);
	CHECK(w.now_us < 5000 && w.clock && w.data);

	/* a kernel that was restarted in the middle of a read: the chip holds the data wire, for a byte of zeros */
	for (unsigned at = 0; at < 9; at++) {
		fresh();
		regs[0x30] = 0;
		reg = 0x30;
		CHECK(soft_i2c_transfer(&bus, 0x39, &reg, 1, NULL, 0) == NULL);
		wire_set(&w, false, false);
		wire_wait(&w, 2);
		wire_set(&w, true, false);
		wire_wait(&w, 2);
		for (int i = 7; i >= 0; i--) {
			wire_set(&w, false, 0x73 >> i & 1);
			wire_wait(&w, 2);
			wire_set(&w, true, true);
			wire_wait(&w, 2);
			wire_set(&w, true, false);
			wire_wait(&w, 2);
		}
		wire_set(&w, false, true);
		for (unsigned i = 0; i < at + 1; i++) {
			wire_wait(&w, 2);
			wire_set(&w, true, true);
			wire_wait(&w, 2);
			wire_set(&w, true, false);
			wire_wait(&w, 2);
		}
		wire_set(&w, true, true);
		wire_wait(&w, 2);
		CHECK(soft_i2c_transfer(&bus, 0x77, &reg, 1, in, 2) == NULL);
		CHECK(in[0] == other_regs[0x30] && in[1] == other_regs[0x31]);
		CHECK(soft_i2c_transfer(&bus, 0x39, &reg, 1, in, 2) == NULL);
		CHECK(in[0] == 0 && in[1] == regs[0x31]);
		CHECK(w.clock && w.data && !w.busy);
	}

	/* wires with no pull or no power: said, and nothing sent */
	fresh();
	w.no_pull_clock = true;
	CHECK(soft_i2c_transfer(&bus, 0x39, &reg, 1, in, 1) != NULL && chip.messages == 0 && w.now_us < 3000);
	fresh();
	w.no_pull_data = true;
	wire_look(&w);
	CHECK(soft_i2c_transfer(&bus, 0x39, &reg, 1, in, 1) != NULL && chip.messages == 0 && w.now_us < 3000);

	puts("soft_i2c_test: all good");
	return 0;
}
