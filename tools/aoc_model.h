// SPDX-License-Identifier: MIT-0
/*
 * A made-up Pixel 10 around the always-on core's driver, for tools/lga_aoc_test.c and tools/lga_sound_test.c: the AoC's
 * 48 MB, seen twice (as the CPU maps it and as the AoC has it), its doorbells with their interrupts, the security processor
 * and the trusted service that start it, the phone's supplies and vendor partition, and a firmware that is a thread here:
 * it reads what it is told, writes its tables and answers its services. Everything in the image and the tables is made up;
 * the layouts are those of Google's published sources (drivers/soc/lga/aoc's headers name them).
 *
 * It forgives nothing: writing where the CPU has no business ends the test, and anything out of order is counted in M.bad.
 * It cannot show that the real firmware is like this one.
 */
#ifndef AOC_MODEL_H
#define AOC_MODEL_H

#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>
#include "lga_aoc_kernel.h"
#include "hakios.aoc_crash.h"
#include "hakios.aoc_image.h"
#include "hakios.aoc_params.h"
#include "hakios.cpm_msg.h"
#include "hakios.lga_abl.h"
#include "hakios.lga_cpm.h"
#include "hakios.lga_gsa.h"
#include "hakios.trusty.h"
#include "hakios.vendor_file.h"

#ifdef __APPLE__
static int
memfd_create(const char *name, unsigned flags)  /* macOS has none: a file without a name */
{
	FILE *f = tmpfile();

	(void)name;
	(void)flags;
	return f != NULL ? fileno(f) : -1;
}
#else
int memfd_create(const char *name, unsigned flags);
#endif

#define SHARED          0x1c00000u              /* where the shared memory starts, as in the phone's own image */
#define BODY            0x9345u                 /* a small image: the sizes are not the test's subject */
#define SERVICE_MOST    40

/* ---- the kernel's own ---- */
pthread_mutex_t test_sleepers = PTHREAD_MUTEX_INITIALIZER;
pthread_cond_t test_wakes = PTHREAD_COND_INITIALIZER;
uint64_t test_wake_count;
__thread uint64_t test_asserted, test_until;
static uint64_t kernels_page = 0x880000000ull;   /* a page the kernel counts as its own */
boolean_t pmap_valid_address(uint64_t pa) { return (pa & -(uint64_t)PAGE_SIZE) == kernels_page; }

static pthread_mutex_t said_lock = PTHREAD_MUTEX_INITIALIZER;
static char said[1 << 18];
static size_t said_n;
static bool aloud;

int
say(const char *fmt, ...)
{
	va_list ap;
	int n;

	va_start(ap, fmt);
	pthread_mutex_lock(&said_lock);
	n = vsnprintf(said + said_n, sizeof(said) - said_n, fmt, ap);
	if (aloud) {
		fputs(said + said_n, stdout);
		fflush(stdout);
	}
	said_n += n > 0 && said_n + (size_t)n < sizeof(said) ? (size_t)n : 0;
	pthread_mutex_unlock(&said_lock);
	va_end(ap);
	return n;
}
static bool
told(const char *text)
{
	bool yes;

	pthread_mutex_lock(&said_lock);
	yes = strstr(said, text) != NULL;
	pthread_mutex_unlock(&said_lock);
	return yes;
}

static struct { const char *name; uint32_t value; } args[16];
static unsigned nargs;
static void arg(const char *name, uint32_t value) { args[nargs].name = name; args[nargs++].value = value; }
bool
PE_parse_boot_argn(const char *name, void *value, __unused int size)
{
	for (unsigned i = 0; i < nargs; i++) {
		if (strcmp(args[i].name, name) == 0) {
			*(uint32_t *)value = args[i].value;
			return true;
		}
	}
	return false;
}
static void (*at_boot[8])(void);
static unsigned at_boot_n;
void test_at_boot(void (*f)(void)) { at_boot[at_boot_n++] = f; }

/* waits for something of the test's to become true, in the kernel's milliseconds */
#define UNTIL(c, ms)    ({ uint64_t end_ = mach_absolute_time() + (ms) * NSEC_PER_MSEC; \
	while (!(c) && mach_absolute_time() < end_) { usleep(100); } (bool)(c); })

/* ---- the phone ---- */
struct made_service {
	const char *name;
	uint32_t flags;
	uint32_t from_slots, from_size, to_slots, to_size;
	/* the firmware's side: a message came (queue), or bytes are waiting (ring; n is how many) */
	void (*hears)(struct made_service *s, const uint8_t *m, uint32_t n);
	uint32_t from_at, to_at, at;            /* where they are, once the tables are written */
	uint32_t taken;                         /* the firmware's own count of what it took: not the one in memory */
};

static struct {
	pthread_mutex_t lock;
	uint8_t *cpu, *aoc;                     /* the 48 MB as each side has it */
	/* how it behaves */
	bool is_phone, image_bad, silent, start_refused, no_storage, no_interrupts, bell_stuck, keeps_running;
	uint32_t power, state;
	bool rail[2];
	/* what it saw */
	unsigned bad, starts, unloads, shutdowns, opens;
	const char *bad_what;
	bool reset_written, bells_open, mapped_image;
	uint32_t reset;
	struct { uint32_t config, status; void (*handler)(void *, uint32_t); void *context; bool masked; } bell[AOC_BELLS];
	uint32_t from_cpu;                      /* bells the CPU rang: a bit each */
	unsigned rings[AOC_BELLS];              /* ... and how often */
	uint8_t *file;
	uint32_t file_size;
	/* the firmware */
	bool runs, stop;
	pthread_t firmware;
	struct made_service *services;
	uint32_t service_n;
	void (*between)(void);                  /* called again and again while it runs */
} M = { .lock = PTHREAD_MUTEX_INITIALIZER, .is_phone = true, .power = 3, .rail = { true, true }, .reset = 0x15 };

static void
bad(const char *what)
{
	if (M.bad++ == 0) {
		M.bad_what = what;
		say("model: BAD: %s\n", what);
	}
}
bool lga_board_is_phone(void) { return M.is_phone; }
char hakios_lga_abl_slot(void) { return 'a'; }

/* ---- memory and registers ---- */
#define LCPM_VA         0x1000u
#define BELLS_VA        0x100000u

vm_offset_t
ml_io_map(vm_offset_t pa, vm_size_t size)
{
	if (pa == 0x0b4c0000 && size == 0x1000) {
		return LCPM_VA;
	}
	if (pa == 0x0b4a0000 && size == 0x14000) {
		return BELLS_VA;
	}
	bad("registers mapped it has no business with");
	return 0;
}
vm_offset_t
ml_io_map_unmappable(vm_offset_t pa, vm_size_t size, unsigned flags)
{
	if (flags != VM_WIMG_WCOMB || pa < AOC_MEMORY_PA || pa + size > (uint64_t)AOC_MEMORY_PA + AOC_MEMORY_SIZE) {
		bad("memory mapped it has no business with");
		return 0;
	}
	M.mapped_image |= pa == AOC_MEMORY_PA;
	return (vm_offset_t)M.cpu + (pa - AOC_MEMORY_PA);
}
void
ml_io_unmap(vm_offset_t va, vm_size_t size)
{
	if (va != (vm_offset_t)M.cpu || size != SHARED) {
		bad("something else unmapped");
		return;
	}
	mprotect(M.cpu, SHARED, PROT_NONE);
	M.mapped_image = false;
}
static void
bell_up(uint32_t n)                             /* with the lock held: it is let go around the handler */
{
	while ((M.bell[n].status & 1) != 0 && (M.bell[n].config & (1u << 16)) != 0 && M.bell[n].handler != NULL && !M.bell[n].masked) {
		void (*handler)(void *, uint32_t) = M.bell[n].handler;
		void *context = M.bell[n].context;

		pthread_mutex_unlock(&M.lock);
		handler(context, 32 + n);
		pthread_mutex_lock(&M.lock);
	}
}
/* the firmware rings the CPU */
static void
model_rings(uint32_t n)
{
	pthread_mutex_lock(&M.lock);
	M.bell[n].status |= 1;
	bell_up(n);
	pthread_mutex_unlock(&M.lock);
}
uint32_t
ml_io_read32(vm_offset_t va)
{
	uint32_t v = 0, n = (uint32_t)(va - BELLS_VA) / 0x1000, off = (uint32_t)va & 0xfff;

	pthread_mutex_lock(&M.lock);
	if (M.power != 2 && M.power != 3) {
		bad("a register read without power");
	} else if (va == LCPM_VA + 0x400) {
		v = 0x10;
	} else if (va == LCPM_VA + 0x480) {
		v = M.reset;
	} else if (va >= BELLS_VA && n < AOC_BELLS) {
		v = off == 0x04 ? M.bell[n].config : off == 0x08 ? M.bell[n].status : 0;
	} else {
		bad("a register read that is not there");
	}
	pthread_mutex_unlock(&M.lock);
	return v;
}
void
ml_io_write32(vm_offset_t va, uint32_t v)
{
	uint32_t n = (uint32_t)(va - BELLS_VA) / 0x1000, off = (uint32_t)va & 0xfff;

	pthread_mutex_lock(&M.lock);
	if (va == LCPM_VA + 0x480 && v == 0) {
		M.reset = v;
		M.reset_written = true;
	} else if (va >= BELLS_VA && n < AOC_BELLS && off == 0x00 && v == 1) {
		M.from_cpu |= 1u << n;
		M.rings[n]++;
		if (!M.runs) {
			bad("a bell rung while nobody is there");
		}
	} else if (va >= BELLS_VA && n < AOC_BELLS && off == 0x04) {
		M.bell[n].config = v;
	} else if (va >= BELLS_VA && n < AOC_BELLS && off == 0x08) {
		if (!M.bell_stuck) {
			M.bell[n].status &= ~v;
		}
	} else {
		bad("a register written it has no business with");
	}
	pthread_mutex_unlock(&M.lock);
}
kern_return_t
gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *, uint32_t), void *context)
{
	uint32_t n = intid - 32;

	if (n >= AOC_BELLS || edge) {
		bad("another interrupt taken");
		return KERN_FAILURE;
	}
	if (M.no_interrupts) {
		return KERN_FAILURE;
	}
	pthread_mutex_lock(&M.lock);
	M.bell[n].handler = handler;
	M.bell[n].context = context;
	M.bell[n].masked = false;
	pthread_mutex_unlock(&M.lock);
	return KERN_SUCCESS;
}
void
gic_v3_spi_detach(uint32_t intid)
{
	pthread_mutex_lock(&M.lock);
	M.bell[intid - 32].handler = NULL;
	pthread_mutex_unlock(&M.lock);
}
void gic_v3_spi_mask(uint32_t intid) { M.bell[intid - 32].masked = true; }
void gic_v3_spi_unmask(uint32_t intid) { M.bell[intid - 32].masked = false; }

/* ---- the power processor ---- */
const char *
hakios_lga_cpm_power_get(uint8_t subsystem, uint32_t *state)
{
	*state = M.power;
	return subsystem == CPM_SS_AOC ? NULL : "another subsystem";
}
const char *
hakios_lga_cpm_sensor_rails(bool *on_1v8, bool *on_3v3)
{
	*on_1v8 = M.rail[0];
	*on_3v3 = M.rail[1];
	return NULL;
}
const char *
hakios_lga_cpm_sensor_rails_on(void)
{
	uint32_t v = 0;

	if (!PE_parse_boot_argn("lga_aoc_power", &v, sizeof(v)) || v != 1) {
		bad("supplies switched on without leave");
	}
	M.rail[0] = M.rail[1] = true;
	return NULL;
}

/* ---- the vendor partition ---- */
struct hakios_vendor { int unused; };
static struct hakios_vendor the_vendor;
int
hakios_vendor_open(__unused char slot, struct hakios_vendor **vendor)
{
	M.opens++;
	if (M.no_storage || M.opens < 3) {
		return ENXIO;                   /* it takes its time after a start */
	}
	*vendor = &the_vendor;
	return 0;
}
int
hakios_vendor_file(__unused struct hakios_vendor *vendor, const char *path, uint64_t most, const uint8_t **data, uint64_t *size)
{
	uint8_t *copy;

	if (strcmp(path, "/firmware/aoc.bin") != 0 || M.file_size > most) {
		return ENOENT;
	}
	copy = malloc(M.file_size);
	memcpy(copy, M.file, M.file_size);
	*data = copy;
	*size = M.file_size;
	return 0;
}
void hakios_vendor_close(__unused struct hakios_vendor *vendor) {}

static void put32(uint8_t *p, uint32_t v) { memcpy(p, &v, 4); }
static uint32_t get32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }

/* an image of our own making: the layout of the real one, none of its bytes */
static void
make_file(uint32_t kind)
{
	uint32_t header = kind == 2 ? 0x5000 : 0x1000, settings = kind == 2 ? 18376 : 2544;
	uint8_t *b;

	free(M.file);
	M.file_size = header + BODY;
	M.file = malloc(M.file_size);
	for (uint32_t i = 0; i < M.file_size; i++) {
		M.file[i] = (uint8_t)(i * 31 + (i >> 8) + 7);
	}
	put32(M.file, kind);
	put32(M.file + settings, 1);
	put32(M.file + settings + 4, AOC_MEMORY_PA);
	put32(M.file + settings + 8, SHARED);
	b = M.file + header;
	memset(b, 0, 160);
	put32(b, 0xaabbccdd);
	put32(b + 4, 1);
	put32(b + 12, SHARED);
	put32(b + 24, 0x1000);
	put32(b + 28, 0x7000);
	put32(b + 32, 0x8000);
	put32(b + 36, 0x1310);
	strcpy((char *)b + 40, "version");
	strcpy((char *)b + 48, "made-up-1");
}

/* ---- the security processor ---- */
static bool
all_zero(uint32_t from, uint32_t to)
{
	return M.aoc[from] == 0 && memcmp(M.aoc + from, M.aoc + from + 1, to - from - 1) == 0;
}
const char *
hakios_lga_gsa_load_aoc(uint32_t header_at, uint32_t header_size, uint32_t body_size, uint32_t room)
{
	uint32_t i;

	if (M.state != 0) {
		bad("an image checked while another is in it");
	}
	if (M.mapped_image) {
		bad("the image still mapped when it is checked");
	}
	if (!M.reset_written) {
		bad("the reset not let go before the check");
	}
	if (!M.rail[0] || !M.rail[1]) {
		bad("started without the sensors' supplies");
	}
	for (i = 0; i < AOC_BELLS; i++) {
		if ((M.bell[i].config & (1u << 8 | 1u << 16 | 1u << 24)) != (1u << 8 | 1u << 16)) {
			bad("a doorbell nobody listens to when it is checked");
		}
	}
	if (room != SHARED || header_at + header_size != SHARED || header_size + body_size != M.file_size ||
	    memcmp(M.aoc, M.file + header_size, body_size) != 0 || memcmp(M.aoc + header_at, M.file, header_size) != 0) {
		bad("not the file's bytes in the AoC's memory");
		return "the security processor: authentication failed";
	}
	if (!all_zero(body_size, header_at) || !all_zero(SHARED, AOC_MEMORY_SIZE)) {
		bad("something left in the AoC's memory");
	}
	if (M.image_bad) {
		return "the security processor: authentication failed";
	}
	M.state = 1;
	return NULL;
}

/* ---- the firmware ---- */
static void
model_table(void)
{
	uint8_t *s = M.aoc + SHARED;
	uint32_t at = 0x4000, table = 0x100;

	for (uint32_t i = 0; i < M.service_n; i++) {
		struct made_service *v = &M.services[i];
		uint8_t *h = s + table + 96 * i;

		memset(h, 0, 96);
		snprintf((char *)h, 32, "%s", v->name);
		put32(h + 32, v->flags);
		v->from_at = at;
		at += (v->from_slots * v->from_size + 63) & ~63u;
		v->to_at = at;
		at += (v->to_slots * v->to_size + 63) & ~63u;
		v->at = table + 96 * i;
		v->taken = 0;
		put32(h + 36, v->from_at);
		put32(h + 40, v->from_size);
		put32(h + 44, v->from_slots);
		put32(h + 64, v->to_at);
		put32(h + 68, v->to_size);
		put32(h + 72, v->to_slots);
		/* counters that run over their end soon, as they do after some hours: a ring's place stays right with them */
		if (((v->flags >> 16) & 7) == 0) {
			put32(h + 48, 0u - 3 * v->from_slots);
			put32(h + 52, 0u - 3 * v->from_slots);
			put32(h + 76, 0u - 3 * v->to_slots);
			put32(h + 80, 0u - 3 * v->to_slots);
			v->taken = 0u - 3 * v->to_slots;
		}
	}
	put32(s + 4, 0x1234);
	put32(s + 8, 0x50);
	put32(s + 24, M.service_n);
	put32(s + 28, 96);
	put32(s + 32, table);
	snprintf((char *)s + 36, 48, "made-up-firmware");
	put32(s + 132, 0x89abcdef);
	put32(s + 136, 0x4567);
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	put32(s, 0xa0c00a0c);
}
static uint32_t
param(uint32_t key)
{
	const uint8_t *s = M.aoc + SHARED;

	for (uint32_t i = 0; i < get32(s + 4); i++) {
		if (get32(s + 12 + 12 * i) == key) {
			return get32(s + 20 + 12 * i);
		}
	}
	return 0xdeadbeef;
}
static volatile uint32_t *model_word(uint32_t at) { return (volatile uint32_t *)(M.aoc + SHARED + at); }

/* the firmware says n bytes: a message, or a piece of a stream. false: no room */
static bool
model_says(struct made_service *v, const void *bytes, uint32_t n)
{
	bool ring = ((v->flags >> 16) & 7) == 1;
	volatile uint32_t *sent = model_word(v->at + 48), *took = model_word(v->at + 52), *place = model_word(v->at + 56);
	uint8_t *to;

	if (ring ? *sent - *took + n > v->from_size : *sent - *took == v->from_slots) {
		return false;
	}
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	if (ring) {
		for (uint32_t i = 0; i < n; i++) {
			M.aoc[SHARED + v->from_at + (*place + i) % v->from_size] = ((const uint8_t *)bytes)[i];
		}
		*place = (*place + n) % v->from_size;
	} else {
		to = M.aoc + SHARED + v->from_at + *sent % v->from_slots * v->from_size;
		put32(to, n);
		put32(to + 4, 0);
		memcpy(to + 8, bytes, n);
		*place = (*place + 1) % v->from_size;
	}
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	*sent = *sent + (ring ? n : 1);
	return true;
}
static uint32_t model_bell(const struct made_service *v) { return v->flags & 0xff; }

/* a stream's bytes taken by the firmware: up to n, how many came */
static uint32_t
model_takes(struct made_service *v, uint8_t *to, uint32_t n)
{
	volatile uint32_t *sent = model_word(v->at + 76), *took = model_word(v->at + 80), *place = model_word(v->at + 88);
	uint32_t there = *sent - *took;

	if (there > v->to_size) {
		bad("more in a stream than it holds");
		return 0;
	}
	n = n < there ? n : there;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	for (uint32_t i = 0; i < n; i++) {
		to[i] = M.aoc[SHARED + v->to_at + (*place + i) % v->to_size];
	}
	*place = (*place + n) % v->to_size;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	*took = *took + n;
	return n;
}

static void
model_hears(struct made_service *v)
{
	volatile uint32_t *sent = model_word(v->at + 76), *took = model_word(v->at + 80);
	uint8_t *m;
	uint8_t copy[4096];
	uint32_t n;

	while (((v->flags >> 16) & 7) == 0 && v->to_slots != 0 && *sent != v->taken) {
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		if (*took != v->taken || *sent - v->taken > v->to_slots) {
			bad("a queue's counters out of step");
			return;
		}
		m = M.aoc + SHARED + v->to_at + v->taken % v->to_slots * v->to_size;
		n = get32(m);
		if (n > v->to_size - 8 || get32(m + 4) != 0) {
			bad("a message with a wrong header");
			return;
		}
		memcpy(copy, m + 8, n);
		/* a slot read is a slot whose old header nobody may count on */
		put32(m, 0xa5a5a5a5);
		put32(m + 4, 0xa5a5a5a5);
		v->taken++;
		*took = v->taken;
		if (v->hears != NULL) {
			v->hears(v, copy, n);
		}
	}
}

static void *
firmware(__unused void *unused)
{
	const uint8_t *s = M.aoc + SHARED;
	const struct { uint32_t key, value; } want[] = {
		{ 0x1001, 0x70303 }, { 0x1002, 0x10000 }, { 0x1005, 0x8d200000 }, { 0x1006, 0x3000000 }, { 0x1007, 0x9abe0000 },
		{ 0x1008, 0x400000 }, { 0x100c, 0 }, { 0x100d, 0x4000 }, { 0x100e, 0 }, { 0x100f, 0x10000 }, { 0x101b, 0x9afe0000 },
		{ 0x101c, 0x20000 }, { 0x1009, 1 }, { 0x1011, 0x5a5a5a5a }, { 0x1012, 0x10 }, { 0x1014, 2 }, { 0x1015, 1 }, { 0x1016, 5 },
		{ 0x101d, 1 },
	};

	if (get32(s) != 0x0a0cda7a || get32(s + 4) != 28 || get32(s + 8) != 0x15c) {
		bad("told nothing when it starts");
	}
	for (uint32_t i = 0; i < 28; i++) {
		if (get32(s + 16 + 12 * i) != 4) {
			bad("a value without its length");
		}
	}
	for (size_t i = 0; i < sizeof(want) / sizeof(want[0]); i++) {
		if (param(want[i].key) != want[i].value) {
			say("model: key %x is %x\n", want[i].key, param(want[i].key));
			bad("told something else than Android tells it");
		}
	}
	IOSleep(300);
	if (M.silent) {
		return NULL;
	}
	model_table();
	model_rings(0);
	while (!__atomic_load_n(&M.stop, __ATOMIC_SEQ_CST)) {
		pthread_mutex_lock(&M.lock);
		uint32_t bells = M.from_cpu;
		M.from_cpu = 0;
		pthread_mutex_unlock(&M.lock);
		for (uint32_t i = 0; i < M.service_n; i++) {
			if ((bells & (1u << model_bell(&M.services[i]))) != 0) {
				model_hears(&M.services[i]);
			}
		}
		if (M.between != NULL) {
			M.between();
		}
		usleep(100);
	}
	return NULL;
}

/* the firmware crashes: its dump, then the last bell */
static void
model_crashes(const char *words, bool new_layout)
{
	uint8_t *h = M.aoc + 0x2000000, *part = h + (new_layout ? 112 : 36) + 16 * 44;

	put32(part + 16, 8);
	put32(part + 24, 1);
	put32(part + 28, 0x1000);
	put32(part + 32, 256);
	memset(h + 0x1000, 0, 256);
	strcpy((char *)h + 0x1000, words);
	memcpy(h, "AOCDUMP", 8);
	put32(h + (new_layout ? 40 : 788), new_layout ? 5 : 4);
	__atomic_store_n(&M.stop, true, __ATOMIC_SEQ_CST);
	pthread_join(M.firmware, NULL);
	model_rings(19);
	IOSleep(500);
	put32(h + 8, 1);
}

/* ---- the trusted service ---- */
struct trusty_chan { uint32_t answer[3], n; };
static struct trusty_chan the_chan;
const char *
hakios_trusty_open(const char *port, struct trusty_chan **chan)
{
	*chan = &the_chan;
	return strcmp(port, "com.android.trusty.gsa.hwmgr.aoc") == 0 ? NULL : "no such port";
}
const char *
hakios_trusty_send(struct trusty_chan *chan, const void *data, uint32_t len)
{
	uint32_t m[2] = { 0, 0 };

	memcpy(m, data, len < 8 ? len : 8);
	chan->answer[0] = m[0] | 0x80000000u;
	chan->answer[1] = 0;
	chan->n = 12;
	if (m[0] == 1 && len == 8 && m[1] == 0) {
		;
	} else if (m[0] == 1 && len == 8 && m[1] == 1) {
		if (M.state != 1 || M.start_refused) {
			chan->answer[1] = 5;
			chan->n = 8;
			return NULL;
		}
		M.state = 2;
		M.starts++;
		M.stop = false;
		pthread_mutex_lock(&M.lock);
		M.runs = true;
		pthread_mutex_unlock(&M.lock);
		pthread_create(&M.firmware, NULL, firmware, NULL);
	} else if (m[0] == 1 && len == 8 && m[1] == 4) {
		M.shutdowns++;
		pthread_mutex_lock(&M.lock);
		M.runs = false;
		pthread_mutex_unlock(&M.lock);
		if (!__atomic_exchange_n(&M.stop, true, __ATOMIC_SEQ_CST)) {
			pthread_join(M.firmware, NULL);
		}
		M.state = M.keeps_running ? 2 : 1;
	} else if (m[0] == 2 && len == 4) {
		if (M.state != 1) {
			bad("let go in the wrong state");
		}
		M.unloads++;
		M.state = 0;
		M.reset_written = false;
		mprotect(M.cpu, SHARED, PROT_READ | PROT_WRITE);
		chan->n = 8;
	} else {
		bad("something else asked of the trusted service");
	}
	chan->answer[2] = M.state;
	return NULL;
}
const char *
hakios_trusty_recv(struct trusty_chan *chan, void *out, uint32_t cap, uint32_t *len, __unused uint32_t ms)
{
	if (cap < chan->n) {
		return "no room for the answer";
	}
	memcpy(out, chan->answer, chan->n);
	*len = chan->n;
	return NULL;
}

/* ---- the test's frame ---- */
static void
model_begin(struct made_service *services, uint32_t n)
{
	int fd = memfd_create("aoc", 0);

	if (fd < 0 || ftruncate(fd, AOC_MEMORY_SIZE) != 0) {
		perror("memfd");
		exit(2);
	}
	M.cpu = mmap(NULL, AOC_MEMORY_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	M.aoc = mmap(NULL, AOC_MEMORY_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	memset(M.aoc + 0x20000, 0xa5, 0x1000);          /* something from before */
	memset(M.aoc + SHARED, 0xa5, 0x1000);
	make_file(1);
	M.services = services;
	M.service_n = n;
}
static void
model_boots(void)
{
	for (unsigned i = 0; i < at_boot_n; i++) {
		at_boot[i]();
	}
}

/* ---- scenarios: each in a process of its own, all at once; with a name given, that one alone and aloud ---- */
static int checks, failed;
static bool quick;      /* AOC_FIRST=1, for the mistakes: one thing wrong is enough, and everything ends */
#define CHECK(c, what) do { checks++; if (!(c)) { failed++; printf("FAIL %s (line %d)\n", what, __LINE__); if (quick) { fflush(stdout); _exit(1); } } } while (0)

struct scenario { const char *name; void (*run)(void); };

static int
model_scenarios(int argc, char **argv, const char *test, const struct scenario *list, size_t n, struct made_service *services, uint32_t made_n)
{
	pid_t pid[64];
	int wrong = 0;

	quick = getenv("AOC_FIRST") != NULL;
	if (argc > 1) {
		aloud = argc == 2;
		alarm(300);
		for (size_t i = 0; i < n; i++) {
			if (strcmp(argv[1], list[i].name) == 0) {
				model_begin(services, made_n);
				list[i].run();
				CHECK(M.bad == 0, M.bad != 0 ? M.bad_what : "nothing a phone would not forgive");
				printf("%s: %s: %d checks, %d failed\n", test, list[i].name, checks, failed);
				fflush(stdout);
				_exit(failed != 0);
			}
		}
		return 2;
	}
	for (size_t i = 0; i < n && i < 64; i++) {
		pid[i] = fork();
		if (pid[i] == 0) {
			execl(argv[0], argv[0], list[i].name, "quiet", (char *)NULL);
			_exit(127);
		}
	}
	for (size_t left = n; left != 0; left--) {
		int status = 0;
		pid_t who = wait(&status);

		if (who > 0 && status == 0) {
			continue;
		}
		wrong++;
		for (size_t i = 0; i < n; i++) {
			if (pid[i] == who) {
				printf("%s: %s FAILED (%x)\n", test, list[i].name, status);
			} else if (quick) {
				kill(pid[i], SIGKILL);
			}
		}
		if (quick) {
			break;
		}
	}
	return wrong != 0;
}

#endif /* AOC_MODEL_H */
