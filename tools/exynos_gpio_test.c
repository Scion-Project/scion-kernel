// SPDX-License-Identifier: MIT-0
/*
 * The rule every write of an Exynos GPIO bank's register goes through (drivers/soc/exynos/hakios.exynos_gpio_rmw.h, used
 * by hakios.exynos_gpio.c) on the build machine, against simulated banks and real threads.
 *
 *   1. Each operation's arithmetic: from random register contents, only the asked pin's field of the asked register
 *      changes, to the asked value; a register that already holds it is not written.
 *   2. Two writers of one register, interleaved on purpose. Writer A is stopped right after its read of the register;
 *      writer B, changing another pin of the same bank, is then let run until it has finished or is waiting for a lock.
 *      A goes on. Both changes must be in the register. The nine private helpers this replaces (read, change, write, no
 *      lock) lose B's change here every time: GPIO_BREAK=1 is that helper, word for word, and must fail. No clock is
 *      involved: A waits for B's state, not for a time.
 *   3. Two writers of different banks do not wait for each other (a lock a bank, not one for all).
 *   4. Eight threads, one a pin of one bank, changing level, function, pull and drive strength at random for a while:
 *      at the end every pin's fields are what its own thread wrote last.
 *
 * GPIO_BREAK=N builds a deliberately wrong rule (tools/exynos-gpio-test.sh runs each and wants it to fail):
 *   1 the old private helper (no lock)        4 the function written after the lock is given back (out)
 *   2 a lock a writer, not a bank             5 written even when nothing changes
 *   3 one lock for every bank                 6 value bits outside the mask written (field)
 *   7 the pull written to CON                 8 the drive field always 4 bits wide
 */
#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef GPIO_BREAK
#define GPIO_BREAK 0
#endif

#define WRITERS 8

struct sim_bank {
	_Atomic uint32_t reg[6];                /* CON, DAT, PUD, DRV, and the two power-down registers */
	_Atomic uint32_t writes[6];
	pthread_mutex_t lock;
	pthread_mutex_t writer_lock[WRITERS];   /* GPIO_BREAK=2 */
};

/* what a thread does right after a read: nothing, or scenario 2's and 3's stop */
struct stop {
	struct sim_bank *bank;
	uint32_t reg;
	bool armed;
	_Atomic int *other_go, *other_done;
};

static __thread struct stop *stop;
static __thread unsigned writer;                /* which writer this thread is (GPIO_BREAK=2) */
static __thread uint32_t yield_rng;             /* scenario 4: yield after some reads */
static _Atomic int lock_waiters;                /* threads waiting for any lock now */
static pthread_mutex_t one_lock __attribute__((unused)) = PTHREAD_MUTEX_INITIALIZER;     /* GPIO_BREAK=3 */
static int failures;

#define CHECK(cond, ...) do { \
	if (!(cond)) { \
		failures++; \
		fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
		fprintf(stderr, __VA_ARGS__); \
		fputc('\n', stderr); \
		if (failures > 40) { \
			exit(1); \
		} \
	} \
} while (0)

static pthread_mutex_t *
lock_of(struct sim_bank *bank)
{
#if GPIO_BREAK == 2
	return &bank->writer_lock[writer % WRITERS];
#elif GPIO_BREAK == 3
	(void)bank;
	return &one_lock;
#else
	return &bank->lock;
#endif
}

static void
__attribute__((unused)) sim_lock(struct sim_bank *bank)
{
	/* counted as waiting only when the lock is someone else's now: scenario 2's stopped writer goes on when it sees one */
	if (pthread_mutex_trylock(lock_of(bank)) != 0) {
		atomic_fetch_add(&lock_waiters, 1);
		pthread_mutex_lock(lock_of(bank));
		atomic_fetch_sub(&lock_waiters, 1);
	}
}

static void
__attribute__((unused)) sim_unlock(struct sim_bank *bank)
{
	pthread_mutex_unlock(lock_of(bank));
}

static uint32_t
sim_rd(struct sim_bank *bank, uint32_t reg)
{
	uint32_t value = atomic_load(&bank->reg[reg / 4]);

	if (stop != NULL && stop->armed && stop->bank == bank && stop->reg == reg) {
		/* the other writer runs until it is done or waits for a lock; this one has read and not yet written */
		stop->armed = false;
		atomic_store(stop->other_go, 1);
		while (atomic_load(stop->other_done) == 0 && atomic_load(&lock_waiters) == 0) {
			sched_yield();
		}
	} else if (yield_rng != 0) {
		yield_rng ^= yield_rng << 13, yield_rng ^= yield_rng >> 17, yield_rng ^= yield_rng << 5;
		if ((yield_rng & 3) == 0) {
			sched_yield();
		}
	}
	return value;
}

static void
sim_wr(struct sim_bank *bank, uint32_t reg, uint32_t value)
{
	atomic_store(&bank->reg[reg / 4], value);
	atomic_fetch_add(&bank->writes[reg / 4], 1);
}

#define EXYNOS_GPIO_BANK                struct sim_bank
#define EXYNOS_GPIO_RD(bank, reg)       sim_rd(bank, reg)
#define EXYNOS_GPIO_WR(bank, reg, v)    sim_wr(bank, reg, v)
#if GPIO_BREAK == 1
#define EXYNOS_GPIO_LOCK(bank)          ((void)sizeof(sim_lock))
#define EXYNOS_GPIO_UNLOCK(bank)        ((void)sizeof(sim_unlock))
#else
#define EXYNOS_GPIO_LOCK(bank)          sim_lock(bank)
#define EXYNOS_GPIO_UNLOCK(bank)        sim_unlock(bank)
#endif
#include RMW_HEADER

#if GPIO_BREAK == 1
/* the helper as the drivers had it (hakios.exynos_camera.c's pin_out() and pin_function(), hakios.ssp.c's pin_set()) */
static void
old_pin_out(struct sim_bank *bank, uint32_t number, bool high)
{
	uint32_t data = sim_rd(bank, 4);

	sim_wr(bank, 4, high ? data | (1u << number) : data & ~(1u << number));
	sim_wr(bank, 0, (sim_rd(bank, 0) & ~(0xfu << (4 * number))) | (1u << (4 * number)));
}

static void
old_pin_set(struct sim_bank *bank, uint32_t number, bool high)
{
	uint32_t data = sim_rd(bank, 4);

	sim_wr(bank, 4, high ? data | (1u << number) : data & ~(1u << number));
}

static void
old_pin_function(struct sim_bank *bank, uint32_t number, uint32_t function)
{
	sim_wr(bank, 0, (sim_rd(bank, 0) & ~(0xfu << (4 * number))) | (function << (4 * number)));
}
#define exynos_gpio_rmw_out             old_pin_out
#define exynos_gpio_rmw_set             old_pin_set
#define exynos_gpio_rmw_function        old_pin_function
#endif

static uint32_t rng_state = 0x9e3779b9u;

static uint32_t
rng(void)
{
	rng_state ^= rng_state << 13, rng_state ^= rng_state >> 17, rng_state ^= rng_state << 5;
	return rng_state;
}

static void
bank_init(struct sim_bank *bank, uint32_t con, uint32_t dat, uint32_t pud, uint32_t drv)
{
	uint32_t value[4] = { con, dat, pud, drv };

	for (int i = 0; i < 4; i++) {
		atomic_store(&bank->reg[i], value[i]);
		atomic_store(&bank->writes[i], 0);
	}
	for (int i = 4; i < 6; i++) {
		atomic_store(&bank->reg[i], 0xa5a5u);
		atomic_store(&bank->writes[i], 0);
	}
	pthread_mutex_init(&bank->lock, NULL);
	for (int i = 0; i < WRITERS; i++) {
		pthread_mutex_init(&bank->writer_lock[i], NULL);
	}
}

/* ---- 1: the arithmetic ---------------------------------------------------------------------------------------- */

enum op { OP_SET, OP_OUT, OP_FUNCTION, OP_PULL, OP_DRIVE2, OP_DRIVE4, OP_FIELD, OPS };
static const char *const op_name[OPS] = { "set", "out", "function", "pull", "drive(2)", "drive(4)", "field" };

static void
do_op(struct sim_bank *bank, enum op op, unsigned pin, uint32_t value)
{
	switch (op) {
	case OP_SET:
		exynos_gpio_rmw_set(bank, pin, value & 1);
		break;
	case OP_OUT:
		exynos_gpio_rmw_out(bank, pin, value & 1);
		break;
	case OP_FUNCTION:
		exynos_gpio_rmw_function(bank, pin, value & 0xf);
		break;
	case OP_PULL:
		exynos_gpio_rmw_pull(bank, pin, value & 0xf);
		break;
	case OP_DRIVE2:
		exynos_gpio_rmw_drive(bank, pin, 2, value & 3);
		break;
	case OP_DRIVE4:
		exynos_gpio_rmw_drive(bank, pin, 4, value & 0xf);
		break;
	case OP_FIELD:
		/* (a bus's two pins at once, as the camera's and the UART's pins are set: the PUD nibbles of pin and pin+1) */
		exynos_gpio_rmw_field(bank, 8, 0xffu << (4 * (pin & 6)), ((value & 0xff) | 0xf00u) << (4 * (pin & 6)));
		break;
	default:
		break;
	}
}

/* what the four registers must be after the operation, by this file's own arithmetic */
static void
expect_op(uint32_t r[4], enum op op, unsigned pin, uint32_t value)
{
	switch (op) {
	case OP_OUT:
		r[0] = (r[0] & ~(0xfu << (4 * pin))) | (1u << (4 * pin));
	/* FALLTHROUGH */
	case OP_SET:
		r[1] = (value & 1) ? r[1] | (1u << pin) : r[1] & ~(1u << pin);
		break;
	case OP_FUNCTION:
		r[0] = (r[0] & ~(0xfu << (4 * pin))) | ((value & 0xf) << (4 * pin));
		break;
	case OP_PULL:
		r[2] = (r[2] & ~(0xfu << (4 * pin))) | ((value & 0xf) << (4 * pin));
		break;
	case OP_DRIVE2:
		r[3] = (r[3] & ~(3u << (2 * pin))) | ((value & 3) << (2 * pin));
		break;
	case OP_DRIVE4:
		r[3] = (r[3] & ~(0xfu << (4 * pin))) | ((value & 0xf) << (4 * pin));
		break;
	case OP_FIELD:
		r[2] = (r[2] & ~(0xffu << (4 * (pin & 6)))) | ((value & 0xff) << (4 * (pin & 6)));
		break;
	default:
		break;
	}
}

static void
test_arithmetic(void)
{
	static struct sim_bank bank;

	for (int round = 0; round < 4000; round++) {
		enum op op = (enum op)(rng() % OPS);
		unsigned pin = rng() % 8;
		uint32_t value = rng(), before[4], want[4];

		bank_init(&bank, rng(), rng() & 0xff, rng(), rng());
		for (int i = 0; i < 4; i++) {
			before[i] = want[i] = atomic_load(&bank.reg[i]);
		}
		expect_op(want, op, pin, value);
		do_op(&bank, op, pin, value);
		for (int i = 0; i < 4; i++) {
			uint32_t got = atomic_load(&bank.reg[i]), writes = atomic_load(&bank.writes[i]);

			CHECK(got == want[i], "%s pin %u value %#x: register +%#x was %#x, is %#x, want %#x", op_name[op], pin,
			    value, 4 * i, before[i], got, want[i]);
			/* (the old helper wrote whether or not anything changed: not what is wrong with it, so not counted) */
			CHECK(GPIO_BREAK == 1 || writes == (want[i] != before[i] ? 1u : 0u), "%s pin %u: register +%#x written %u "
			    "times (was %#x, want %#x)", op_name[op], pin, 4 * i, writes, before[i], want[i]);
		}
		/* the same again: nothing to change, nothing written */
		do_op(&bank, op, pin, value);
		for (int i = 0; i < 4; i++) {
			CHECK(GPIO_BREAK == 1 || atomic_load(&bank.writes[i]) == (want[i] != before[i] ? 1u : 0u), "%s pin %u asked "
			    "twice: register +%#x written again", op_name[op], pin, 4 * i);
		}
		CHECK(exynos_gpio_rmw_get(&bank, pin) == (int)((want[1] >> pin) & 1), "get pin %u", pin);
	}
	CHECK(exynos_gpio_rmw_pin_ok(0) && exynos_gpio_rmw_pin_ok(7) && !exynos_gpio_rmw_pin_ok(8) &&
	    !exynos_gpio_rmw_pin_ok(~0u), "pin_ok");
	CHECK(exynos_gpio_rmw_reg_ok(0) && exynos_gpio_rmw_reg_ok(4) && exynos_gpio_rmw_reg_ok(8) && exynos_gpio_rmw_reg_ok(0xc) &&
	    exynos_gpio_rmw_reg_ok(0x10) && exynos_gpio_rmw_reg_ok(0x14) &&
	    !exynos_gpio_rmw_reg_ok(2) && !exynos_gpio_rmw_reg_ok(0x18) && !exynos_gpio_rmw_reg_ok(0x1c) &&
	    !exynos_gpio_rmw_reg_ok(0x24), "reg_ok");
	/* a field of a power-down register (the iris camera's clock pin has one): its own bits only, once */
	bank_init(&bank, 0, 0, 0, 0);
	exynos_gpio_rmw_field(&bank, 0x10, 3u << 12, 1u << 12);
	exynos_gpio_rmw_field(&bank, 0x10, 3u << 12, 1u << 12);
	CHECK(atomic_load(&bank.reg[4]) == ((0xa5a5u & ~(3u << 12)) | (1u << 12)) && (GPIO_BREAK == 1 || atomic_load(&bank.writes[4]) == 1u),
	    "a field of +0x10: %#x after %u writes", atomic_load(&bank.reg[4]), atomic_load(&bank.writes[4]));
	CHECK(atomic_load(&bank.reg[5]) == 0xa5a5u && atomic_load(&bank.writes[5]) == 0, "a field of +0x10 touched +0x14");
	CHECK(exynos_gpio_rmw_drive_ok(7, 2) && exynos_gpio_rmw_drive_ok(7, 4) && !exynos_gpio_rmw_drive_ok(8, 2) &&
	    !exynos_gpio_rmw_drive_ok(0, 3) && !exynos_gpio_rmw_drive_ok(0, 0) && !exynos_gpio_rmw_drive_ok(0, 8), "drive_ok");
}

/* ---- 2 and 3: two writers, one stopped between its read and its write ----------------------------------------- */

struct second {
	struct sim_bank *bank;
	enum op op;
	unsigned pin;
	uint32_t value;
	_Atomic int go, done;
};

static void *
second_thread(void *arg)
{
	struct second *s = arg;

	writer = 1;
	while (atomic_load(&s->go) == 0) {
		sched_yield();
	}
	do_op(s->bank, s->op, s->pin, s->value);
	atomic_store(&s->done, 1);
	return NULL;
}

/* A does (op_a, pin_a, value_a) on bank_a and is stopped after its read of stop_reg; B does its own on bank_b meanwhile.
 * Returns whether B had finished when A went on. */
static bool
interleave(struct sim_bank *bank_a, enum op op_a, unsigned pin_a, uint32_t value_a, uint32_t stop_reg,
    struct sim_bank *bank_b, enum op op_b, unsigned pin_b, uint32_t value_b)
{
	struct second s = { .bank = bank_b, .op = op_b, .pin = pin_b, .value = value_b };
	struct stop st = { .bank = bank_a, .reg = stop_reg, .armed = true, .other_go = &s.go, .other_done = &s.done };
	pthread_t thread;
	bool finished;

	if (pthread_create(&thread, NULL, second_thread, &s) != 0) {
		fprintf(stderr, "exynos_gpio_test: no thread\n");
		exit(2);
	}
	writer = 0;
	stop = &st;
	do_op(bank_a, op_a, pin_a, value_a);
	stop = NULL;
	finished = atomic_load(&s.done) != 0;
	atomic_store(&s.go, 1);                 /* (A never read stop_reg: B has not been started) */
	pthread_join(thread, NULL);
	CHECK(!st.armed, "%s never read register +%#x: the scenario did not run", op_name[op_a], stop_reg);
	return finished;
}

static void
test_same_bank(void)
{
	static struct sim_bank bank;
	/* the pairs that share a register: {A's operation, the register A is stopped at, B's operation} */
	static const struct { enum op a; uint32_t reg; enum op b; } pair[] = {
		{ OP_SET, 4, OP_SET }, { OP_OUT, 4, OP_SET }, { OP_SET, 4, OP_OUT }, { OP_OUT, 4, OP_OUT },
		{ OP_OUT, 0, OP_FUNCTION }, { OP_FUNCTION, 0, OP_OUT }, { OP_FUNCTION, 0, OP_FUNCTION }, { OP_OUT, 0, OP_OUT },
#if GPIO_BREAK != 1     /* (the old helpers had no pull, drive or field of their own: written out in each driver) */
		{ OP_PULL, 8, OP_PULL }, { OP_PULL, 8, OP_FIELD }, { OP_FIELD, 8, OP_PULL },
		{ OP_DRIVE2, 0xc, OP_DRIVE2 }, { OP_DRIVE4, 0xc, OP_DRIVE4 },
#endif
	};

	for (unsigned p = 0; p < sizeof(pair) / sizeof(pair[0]); p++) {
		for (int round = 0; round < 60; round++) {
			unsigned pin_a = rng() % 8, pin_b = (pin_a + 2 + rng() % 5) % 8;   /* another pin, and not its bus partner */
			uint32_t value_a = rng(), value_b = rng(), want[4];

			if (pair[p].a == OP_FIELD || pair[p].b == OP_FIELD) {
				pin_b = (pin_a & 6) ^ 4;                                    /* another pair of pins */
			}
			bank_init(&bank, rng(), rng() & 0xff, rng(), rng());
			for (int i = 0; i < 4; i++) {
				want[i] = atomic_load(&bank.reg[i]);
			}
			/* A must have something to write, or it never holds a stale word: make its field differ first */
			expect_op(want, pair[p].a, pin_a, ~value_a);
			expect_op(want, pair[p].b, pin_b, ~value_b);
			/* ... and an `out` finds its pin not yet an output */
			if (pair[p].a == OP_OUT) {
				want[0] &= ~(0xfu << (4 * pin_a));
			}
			if (pair[p].b == OP_OUT) {
				want[0] &= ~(0xfu << (4 * pin_b));
			}
			for (int i = 0; i < 4; i++) {
				atomic_store(&bank.reg[i], want[i]);
			}
			expect_op(want, pair[p].a, pin_a, value_a);
			expect_op(want, pair[p].b, pin_b, value_b);
			(void)interleave(&bank, pair[p].a, pin_a, value_a, pair[p].reg, &bank, pair[p].b, pin_b, value_b);
			for (int i = 0; i < 4; i++) {
				uint32_t got = atomic_load(&bank.reg[i]);

				CHECK(got == want[i], "%s of pin %u stopped after reading +%#x while %s of pin %u ran: register +%#x "
				    "is %#x, want %#x (a change was lost)", op_name[pair[p].a], pin_a, pair[p].reg, op_name[pair[p].b],
				    pin_b, 4 * i, got, want[i]);
			}
		}
	}

	/* the case this was written for: GPG2 of PERIC0, the flashlight's enable (pin 4) and a camera's reset (pin 5) */
	bank_init(&bank, 0x00110000, 0x10, 0, 0);       /* both outputs; the LED lit, the sensor in reset */
	(void)interleave(&bank, OP_OUT, 5, 1, 4, &bank, OP_OUT, 4, 0);
	CHECK((atomic_load(&bank.reg[1]) & 0x10) == 0, "the camera's reset write (stopped after its read) relit the flashlight "
	    "the torch had written dark: DAT %#x", atomic_load(&bank.reg[1]));
	CHECK((atomic_load(&bank.reg[1]) & 0x20) != 0, "the reset is not high: DAT %#x", atomic_load(&bank.reg[1]));
	bank_init(&bank, 0x00110000, 0x10, 0, 0);
	(void)interleave(&bank, OP_OUT, 4, 0, 4, &bank, OP_OUT, 5, 1);
	CHECK((atomic_load(&bank.reg[1]) & 0x20) != 0, "the torch's write (stopped after its read) put the sensor back into "
	    "reset: DAT %#x", atomic_load(&bank.reg[1]));
	CHECK((atomic_load(&bank.reg[1]) & 0x10) == 0, "the flashlight is not dark: DAT %#x", atomic_load(&bank.reg[1]));
}

static void
test_other_bank(void)
{
	static struct sim_bank bank_a, bank_b;

	for (int round = 0; round < 40; round++) {
		bool finished;

		bank_init(&bank_a, 0, 0, 0, 0);
		bank_init(&bank_b, 0, 0, 0, 0);
		finished = interleave(&bank_a, OP_OUT, rng() % 8, 1, 4, &bank_b, OP_OUT, rng() % 8, 1);
		CHECK(finished, "a writer of one bank waited for a writer of another (round %d)", round);
	}
}

/* ---- 4: eight threads, one a pin ------------------------------------------------------------------------------ */

#define STRESS_ROUNDS 20000

static _Atomic int stress_readback_failures;

struct owner {
	struct sim_bank *bank;
	unsigned pin;
	uint32_t seed;
	uint32_t level, function, pull, drive;          /* what this thread wrote last */
	bool wrote_level, wrote_function, wrote_pull, wrote_drive;
};

static void *
owner_thread(void *arg)
{
	struct owner *o = arg;
	uint32_t r = o->seed;

	writer = o->pin;
	yield_rng = o->seed | 1;
	for (int i = 0; i < STRESS_ROUNDS; i++) {
		enum op op;
		uint32_t value;

		r ^= r << 13, r ^= r >> 17, r ^= r << 5;
		op = (enum op)(r % OP_DRIVE4);          /* set, out, function, pull, drive(2) */
		value = r >> 8;
		do_op(o->bank, op, o->pin, value);
		if (op == OP_SET || op == OP_OUT) {
			o->level = value & 1, o->wrote_level = true;
		}
		if (op == OP_OUT || op == OP_FUNCTION) {
			o->function = op == OP_OUT ? 1 : value & 0xf, o->wrote_function = true;
		}
		if (op == OP_PULL) {
			o->pull = value & 0xf, o->wrote_pull = true;
		}
		if (op == OP_DRIVE2) {
			o->drive = value & 3, o->wrote_drive = true;
		}
		/* its own fields are nobody else's: what it wrote is there right after, too */
		if ((i & 63) == 0 && (op == OP_SET || op == OP_OUT)) {
			uint32_t dat = (atomic_load(&o->bank->reg[1]) >> o->pin) & 1;

			if (dat != (value & 1)) {
				atomic_fetch_add(&stress_readback_failures, 1);
			}
		}
	}
	return NULL;
}

static void
test_stress(void)
{
	static struct sim_bank bank;
	static struct owner owner[WRITERS];
	pthread_t thread[WRITERS];

	bank_init(&bank, rng(), rng() & 0xff, rng(), rng() & 0xffff);
	for (unsigned i = 0; i < WRITERS; i++) {
		owner[i] = (struct owner){ .bank = &bank, .pin = i, .seed = rng() | 1 };
		if (pthread_create(&thread[i], NULL, owner_thread, &owner[i]) != 0) {
			fprintf(stderr, "exynos_gpio_test: no thread\n");
			exit(2);
		}
	}
	for (unsigned i = 0; i < WRITERS; i++) {
		pthread_join(thread[i], NULL);
	}
	CHECK(atomic_load(&stress_readback_failures) == 0, "%d times a pin did not read back the level its own thread had just "
	    "written", atomic_load(&stress_readback_failures));
	for (unsigned i = 0; i < WRITERS; i++) {
		uint32_t dat = (atomic_load(&bank.reg[1]) >> i) & 1, con = (atomic_load(&bank.reg[0]) >> (4 * i)) & 0xf;
		uint32_t pud = (atomic_load(&bank.reg[2]) >> (4 * i)) & 0xf, drv = (atomic_load(&bank.reg[3]) >> (2 * i)) & 3;

		CHECK(!owner[i].wrote_level || dat == owner[i].level, "pin %u: level %u, its thread wrote %u last", i, dat,
		    owner[i].level);
		CHECK(!owner[i].wrote_function || con == owner[i].function, "pin %u: function %x, its thread wrote %x last", i,
		    con, owner[i].function);
		CHECK(!owner[i].wrote_pull || pud == owner[i].pull, "pin %u: pull %x, its thread wrote %x last", i, pud,
		    owner[i].pull);
		CHECK(!owner[i].wrote_drive || drv == owner[i].drive, "pin %u: drive %x, its thread wrote %x last", i, drv,
		    owner[i].drive);
	}
}

int
main(void)
{
	test_arithmetic();
	test_same_bank();
	test_other_bank();
	test_stress();
	if (failures != 0) {
		fprintf(stderr, "exynos_gpio_test: %d failures\n", failures);
		return 1;
	}
	printf("exynos_gpio_test: ok (arithmetic 4000 cases; 13 pairs of writers of one register x 60 interleavings; the "
	    "flashlight against the camera's reset both ways; 40 pairs across two banks; %d threads x %d changes)\n", WRITERS,
	    STRESS_ROUNDS);
	return 0;
}
