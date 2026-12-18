// SPDX-License-Identifier: MIT-0
/*
 * tools/camera-seq: the Galaxy S9 camera driver run on an arm64 build machine (macOS or Linux), with every access it makes
 * to the hardware written to a trace: register reads and writes (the blocks ml_io_map() gives are mapped with no access, and
 * each load or store that faults is decoded, done against a small model of the hardware, logged and stepped over), I2C
 * transactions, pin changes, SMCs, sleeps and the driver's own log lines. Nothing here is the driver's: the driver's files are
 * compiled unchanged against stub/ (just enough of XNU's interface) and linked with this.
 *
 * Its use: the same scenario run on the driver before and after a change that should not change behaviour; the two traces
 * must be the same, line for line (tools/camera-seq/seq.sh). The model is not the hardware: it answers so that the driver's
 * paths run (the power domain comes up, the sensors answer with their IDs, frames end); it proves "the same as before", never
 * "right on the phone".
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <setjmp.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#if defined(__APPLE__)
#include <sys/ucontext.h>
#else
#include <ucontext.h>
#endif
#include <unistd.h>

#include "xnu_stub.h"
#include "sys/hakios.exynos_hsi2c.h"
#include "seq.h"

#if !defined(__aarch64__) && !defined(__arm64__)
#error "tools/camera-seq runs the driver as it is, smc and all: build it on an arm64 machine"
#endif

/* ---- the trace ---- */

static FILE *trace;
static uint64_t now_ns = 1000000000ULL; /* the virtual clock (1 tick = 1 ns); starts at 1 s */
static uint64_t limit_ns;               /* the scenario's end: the run is cut there */
static uint64_t ops;
jmp_buf seq_cut;
int seq_cut_armed;

void
seq_trace(const char *fmt, ...)
{
	va_list ap;

	if (!trace) {
		trace = stdout;
	}
	fprintf(trace, "%10llu.%06llu ", (unsigned long long)(now_ns / 1000000000ULL),
	    (unsigned long long)(now_ns % 1000000000ULL / 1000ULL));
	va_start(ap, fmt);
	vfprintf(trace, fmt, ap);
	va_end(ap);
	fputc('\n', trace);
	ops++;
}

/* the USB console's "camshot N [tp]" asked at a time of the scenario's (seq_shot=SECONDS:N[:tp] among its boot-args) */
const char *hakios_exynos_camera_shot(uint32_t n, int pattern);
static uint64_t shot_at_ns;
static uint32_t shot_n, shot_tp;

void
seq_set_shot(uint64_t s, uint32_t n, uint32_t tp)
{
	shot_at_ns = s * 1000000000ULL;
	shot_n = n;
	shot_tp = tp;
}

static void
advance(uint64_t ns)
{
	now_ns += ns;
	if (shot_at_ns && now_ns >= shot_at_ns) {
		const char *no;

		shot_at_ns = 0;
		no = hakios_exynos_camera_shot(shot_n, (int)shot_tp);
		seq_trace("camshot %u%s asked: %s", shot_n, shot_tp ? " tp" : "", no ? no : "taken");
	}
	if (limit_ns && now_ns > limit_ns && seq_cut_armed) {
		seq_cut_armed = 0;
		seq_trace("cut: the scenario's time is up");
		longjmp(seq_cut, 1);
	}
}

void
seq_set_limit(uint64_t s)
{
	limit_ns = now_ns + s * 1000000000ULL;
}

/* ---- time ---- */

uint64_t
mach_absolute_time(void)
{
	advance(1000);
	return now_ns;
}
void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns) { *ns = t; }
void nanoseconds_to_absolutetime(uint64_t ns, uint64_t *t) { *t = ns; }
void clock_get_uptime(uint64_t *t) { *t = mach_absolute_time(); }
void
clock_interval_to_deadline(uint32_t interval, uint32_t scale, uint64_t *deadline)
{
	*deadline = now_ns + (uint64_t)interval * scale;
}
void IOSleep(unsigned ms) { seq_trace("sleep %u ms", ms); advance((uint64_t)ms * 1000000ULL); }
void IODelay(unsigned us) { seq_trace("delay %u us", us); advance((uint64_t)us * 1000ULL); }
void delay(int us) { seq_trace("delay %d us", us); advance((uint64_t)us * 1000ULL); }
void
delay_for_interval(uint32_t interval, uint32_t scale)
{
	seq_trace("delay_for_interval %u x %u ns", interval, scale);
	advance((uint64_t)interval * scale);
}

/* ---- the log ---- */

static void normalise(char *out, size_t n, const char *in);

void
loader_log_line(const char *line)
{
	char norm[2048];
	size_t n;

	normalise(norm, sizeof(norm), line);
	n = strlen(norm);
	seq_trace("log %.*s", (int)(n && norm[n - 1] == '\n' ? n - 1 : n), norm);
}

/* ---- boot-args ---- */

static char bootargs[1024];

void
seq_set_bootargs(const char *s)
{
	snprintf(bootargs, sizeof(bootargs), " %s ", s);
}

boolean_t
PE_parse_boot_argn(const char *name, void *ptr, int size)
{
	char key[80];
	const char *p;
	unsigned long long v;

	snprintf(key, sizeof(key), " %s=", name);
	p = strstr(bootargs, key);
	if (!p) {
		return FALSE;
	}
	v = strtoull(p + strlen(key), NULL, 0);
	memset(ptr, 0, (size_t)size);
	memcpy(ptr, &v, (size_t)size < sizeof(v) ? (size_t)size : sizeof(v));
	return TRUE;
}

/* ---- the register blocks: mapped with no access, every load and store decoded, modelled, logged ---- */

/*
 * Everything the driver maps comes out of one arena, in the order it asks: the same offsets from run to run. The arena's own
 * address is the system's choice, so log lines are written with any address inside it as "@+offset" (seq_trace's "log").
 */
#define ARENA_SIZE      (1ULL << 30)
#define RING_AT         (ARENA_SIZE / 2)
static uintptr_t arena, next_off;

static void
arena_init(void)
{
	void *va;

	if (arena) {
		return;
	}
	va = mmap(NULL, ARENA_SIZE, PROT_NONE, MAP_PRIVATE | MAP_ANON, -1, 0);
	if (va == MAP_FAILED) {
		perror("camera-seq: the arena");
		abort();
	}
	arena = (uintptr_t)va;
}

static void *
fixed_map(uint64_t size, int prot)
{
	long page = sysconf(_SC_PAGESIZE);
	uintptr_t va;

	arena_init();
	va = arena + next_off;
	next_off += (size + (uint64_t)page - 1) / (uint64_t)page * (uint64_t)page + (uint64_t)page;
	if (next_off >= RING_AT || mprotect((void *)va, size, prot) != 0) {
		abort();
	}
	return (void *)va;
}

/* a log line with the arena's addresses as offsets */
static void
normalise(char *out, size_t n, const char *in)
{
	size_t o = 0;

	while (*in && o + 32 < n) {
		if (in[0] == '0' && in[1] == 'x') {
			char *end;
			unsigned long long v = strtoull(in, &end, 16);

			if (end > in + 2 && arena && v >= arena && v < arena + ARENA_SIZE) {
				o += (size_t)snprintf(out + o, n - o, "@+%#llx", (unsigned long long)(v - arena));
				in = end;
				continue;
			}
		}
		out[o++] = *in++;
	}
	out[o] = 0;
}

struct region {
	uintptr_t va;
	uint64_t pa, size, mapsize;
	uint32_t *shadow;       /* what the model holds: the last value written, or the model's own */
};
static struct region regions[64];
static unsigned nregions;

vm_offset_t
ml_io_map(uint64_t pa, vm_size_t size)
{
	long page = sysconf(_SC_PAGESIZE);
	uint64_t mapsize = ((uint64_t)size + (uint64_t)page - 1) & ~((uint64_t)page - 1);
	void *va = fixed_map(mapsize, PROT_NONE);
	struct region *r;

	if (va == MAP_FAILED || nregions == sizeof(regions) / sizeof(regions[0])) {
		abort();
	}
	r = &regions[nregions++];
	r->va = (uintptr_t)va;
	r->pa = pa;
	r->size = size;
	r->mapsize = mapsize;
	r->shadow = calloc(mapsize / 4, 4);
	for (uint64_t off = 0; off < size; off += 4) {
		r->shadow[off / 4] = seq_model_reset(pa + off);
	}
	seq_trace("map %#llx +%#llx", (unsigned long long)pa, (unsigned long long)size);
	return (vm_offset_t)va;
}
vm_offset_t ml_io_map_wcomb(uint64_t pa, vm_size_t size) { return ml_io_map(pa, size); }

static struct region *
region_of(uintptr_t a)
{
	for (unsigned i = 0; i < nregions; i++) {
		if (a >= regions[i].va && a < regions[i].va + regions[i].mapsize) {
			return &regions[i];
		}
	}
	return NULL;
}

/* the model's view of a register: the shadow (the last value written there, through any mapping of that address) */
uint32_t
seq_shadow(uint64_t pa)
{
	for (unsigned i = 0; i < nregions; i++) {
		if (pa >= regions[i].pa && pa < regions[i].pa + regions[i].size) {
			return regions[i].shadow[(pa - regions[i].pa) / 4];
		}
	}
	return seq_model_reset(pa);
}

static void
shadow_put(uint64_t pa, uint32_t v)
{
	bool any = false;

	for (unsigned i = 0; i < nregions; i++) {
		if (pa >= regions[i].pa && pa < regions[i].pa + regions[i].size) {
			regions[i].shadow[(pa - regions[i].pa) / 4] = v;
			any = true;
		}
	}
	(void)any;
}

void
seq_shadow_put(uint64_t pa, uint32_t v)
{
	shadow_put(pa, v);
}

#if defined(__APPLE__)
#define REG(uc, n)      ((uc)->uc_mcontext->__ss.__x[(n)])
#define PC(uc)          ((uc)->uc_mcontext->__ss.__pc)
#define SP(uc)          ((uc)->uc_mcontext->__ss.__sp)
#else
#define REG(uc, n)      ((uc)->uc_mcontext.regs[(n)])
#define PC(uc)          ((uc)->uc_mcontext.pc)
#define SP(uc)          ((uc)->uc_mcontext.sp)
#endif

static uint64_t
xreg(ucontext_t *uc, unsigned n)
{
	return n == 31 ? 0 : (uint64_t)REG(uc, n);
}

static void
xset(ucontext_t *uc, unsigned n, uint64_t v)
{
	if (n != 31) {
		REG(uc, n) = v;
	}
}

static void
fault(int sig, siginfo_t *si, void *ctx)
{
	ucontext_t *uc = ctx;
	uintptr_t a = (uintptr_t)si->si_addr;
	struct region *r = region_of(a);
	uint32_t insn = *(uint32_t *)(uintptr_t)PC(uc);
	unsigned size, rt, rn, opc;
	bool load, sext, wb = false;
	int64_t wbimm = 0;
	uint64_t pa, v;

	if (!r) {
		Dl_info di = { 0 };

		(void)dladdr((void *)(uintptr_t)PC(uc), &di);
		fprintf(stderr, "camera-seq: a fault outside the mapped blocks at %p (signal %d, pc %#llx: %s+%#llx)\n", (void *)a,
		    sig, (unsigned long long)PC(uc), di.dli_sname ? di.dli_sname : "?",
		    (unsigned long long)(PC(uc) - (uintptr_t)di.dli_saddr));
		abort();
	}
	pa = r->pa + (a - r->va);
	/* the load/store register forms a compiler makes of volatile accesses (no SIMD, no pairs, no atomics) */
	if ((insn & 0x3b000000) != 0x39000000 && (insn & 0x3b200000) != 0x38000000 && (insn & 0x3b200c00) != 0x38200800) {
		fprintf(stderr, "camera-seq: an access to %#llx by an instruction not modelled: %#010x\n", (unsigned long long)pa,
		    insn);
		abort();
	}
	if (insn & 0x04000000) {
		fprintf(stderr, "camera-seq: a SIMD access to %#llx: %#010x\n", (unsigned long long)pa, insn);
		abort();
	}
	size = 1u << (insn >> 30);
	opc = (insn >> 22) & 3;
	rt = insn & 31;
	rn = (insn >> 5) & 31;
	load = opc != 0;
	sext = opc >= 2;
	if ((insn & 0x3b000000) == 0x38000000 && !(insn & 0x00200000)) {
		unsigned mode = (insn >> 10) & 3;
		int64_t imm9 = (int64_t)((insn >> 12) & 0x1ff);

		if (imm9 & 0x100) {
			imm9 -= 0x200;
		}
		if (mode == 1 || mode == 3) {
			wb = true;
			wbimm = imm9;
		}
	}
	if (load) {
		uint64_t full = 0;

		for (unsigned i = 0; i < size; i += 4) {
			uint64_t word = seq_model_read(pa + i, seq_shadow(pa + i));
			full |= word << (8 * i);
		}
		if (size < 4) {
			full = (seq_model_read(pa & ~3ULL, seq_shadow(pa & ~3ULL)) >> (8 * (pa & 3))) & ((1ULL << (8 * size)) - 1);
		}
		v = full;
		if (sext) {
			unsigned bits = 8 * size;
			int64_t s = (int64_t)(v << (64 - bits)) >> (64 - bits);
			v = opc == 3 ? (uint64_t)(uint32_t)s : (uint64_t)s;
		}
		seq_trace("R%u %#llx = %#llx", size * 8, (unsigned long long)pa, (unsigned long long)v);
		xset(uc, rt, v);
	} else {
		v = xreg(uc, rt);
		if (size < 8) {
			v &= (1ULL << (8 * size)) - 1;
		}
		seq_trace("W%u %#llx = %#llx", size * 8, (unsigned long long)pa, (unsigned long long)v);
		if (size >= 4) {
			for (unsigned i = 0; i < size; i += 4) {
				seq_model_write(pa + i, (uint32_t)(v >> (8 * i)));
			}
		} else {
			uint64_t w = pa & ~3ULL;
			uint32_t old = seq_shadow(w), mask = (uint32_t)(((1ULL << (8 * size)) - 1) << (8 * (pa & 3)));
			seq_model_write(w, (old & ~mask) | ((uint32_t)v << (8 * (pa & 3)) & mask));
		}
	}
	if (wb) {
		if (rn == 31) {
			SP(uc) += (uint64_t)wbimm;
		} else {
			REG(uc, rn) += (uint64_t)wbimm;
		}
	}
	PC(uc) += 4;
}

/* the model's default write: the shadow takes it */
void
seq_store(uint64_t pa, uint32_t v)
{
	shadow_put(pa, v);
}

static void
illegal(int sig, siginfo_t *si, void *ctx)
{
	ucontext_t *uc = ctx;
	uint32_t insn = *(uint32_t *)(uintptr_t)PC(uc);

	(void)sig;
	(void)si;
	if (insn == 0xd4000003) {      /* smc #0 */
		uint64_t x0 = xreg(uc, 0);

		seq_trace("smc %#llx %#llx %#llx %#llx", (unsigned long long)x0, (unsigned long long)xreg(uc, 1),
		    (unsigned long long)xreg(uc, 2), (unsigned long long)xreg(uc, 3));
		xset(uc, 0, 0);
	} else if ((insn & 0xffffffe0) == 0xd5087620) {     /* dc ivac, xN: the kernel's; nothing to do on the build machine */
	} else {
		fprintf(stderr, "camera-seq: an instruction the build machine refuses: %#010x\n", insn);
		abort();
	}
	PC(uc) += 4;
}

void
seq_traps(void)
{
	struct sigaction sa;

	memset(&sa, 0, sizeof(sa));
	sa.sa_sigaction = fault;
	sa.sa_flags = SA_SIGINFO | SA_NODEFER;
	sigaction(SIGSEGV, &sa, NULL);
	sigaction(SIGBUS, &sa, NULL);
	sa.sa_sigaction = illegal;
	sigaction(SIGILL, &sa, NULL);
}

/* ---- memory the driver owns (the frames' ring): plain memory ---- */

static void *ring_mem;
static uint64_t ring_pa, ring_size;

static vm_offset_t
plain(uint64_t pa, uint64_t size, const char *how)
{
	if (!ring_mem || size > ring_size) {
		arena_init();
		if (size > ARENA_SIZE - RING_AT) {
			abort();
		}
		ring_mem = (void *)(arena + RING_AT);
		if (mprotect(ring_mem, size, PROT_READ | PROT_WRITE) != 0) {
			abort();
		}
		ring_size = size;
	}
	ring_pa = pa;
	seq_trace("physmap %s %#llx +%#llx", how, (unsigned long long)pa, (unsigned long long)size);
	return (vm_offset_t)ring_mem;
}
vm_offset_t hakios_physmap_wc(uint64_t pa, uint64_t size) { return plain(pa, size, "wc"); }
vm_offset_t hakios_physmap_cached(uint64_t pa, uint64_t size) { (void)pa; seq_trace("physmap cached +%#llx", (unsigned long long)size); return (vm_offset_t)ring_mem; }
vm_offset_t hakios_physmap(uint64_t pa, uint64_t size) { return plain(pa, size, "plain"); }
void *seq_ring(void) { return ring_mem; }
uint64_t seq_ring_size(void) { return ring_size; }
uint64_t seq_ring_pa(void) { return ring_pa; }
boolean_t pmap_valid_page(ppnum_t pn) { (void)pn; return FALSE; }
uint64_t kvtophys(vm_offset_t va) { return ring_pa + (va - (vm_offset_t)ring_mem); }
uint64_t ml_static_vtop(vm_offset_t va) { return kvtophys(va); }
void *kalloc_data(vm_size_t size, int flags) { (void)flags; return calloc(1, size); }
void kfree_data(void *p, vm_size_t size) { (void)size; free(p); }

/* ---- I2C ---- */

bool
hakios_hsi2c_map(struct hakios_hsi2c *bus, int (*say)(const char *, ...))
{
	(void)say;
	seq_trace("i2c %s: map", bus->name);
	/* as the HSI2C driver maps them: the controller's page, the USI's and the pins' words, the CMU block; the bus driver's own
	 * accesses are not modelled (the I2C functions below stand in for it), the camera driver's through these are logged */
	bus->regs = ml_io_map(bus->regs_pa, 0x1000);
	bus->usi = bus->usi_mode_pa ? ml_io_map(bus->usi_mode_pa & ~0xfffULL, 0x1000) + (bus->usi_mode_pa & 0xfff) : 0;
	bus->cmu = bus->cmu_pa ? ml_io_map(bus->cmu_pa, bus->cmu_size) : 0;
	bus->pins = bus->pins_pa ? ml_io_map(bus->pins_pa & ~0xfffULL, 0x1000) + (bus->pins_pa & 0xfff) : 0;
	return true;
}
void hakios_hsi2c_power(struct hakios_hsi2c *bus) { seq_trace("i2c %s: power", bus->name); }
void hakios_hsi2c_reset(struct hakios_hsi2c *bus) { seq_trace("i2c %s: reset", bus->name); }

static void
hex(char *out, size_t n, const uint8_t *b, uint32_t len)
{
	size_t o = 0;

	out[0] = 0;
	for (uint32_t i = 0; i < len && o + 4 < n; i++) {
		o += (size_t)snprintf(out + o, n - o, "%s%02x", i ? " " : "", b[i]);
	}
}

uint32_t
hakios_hsi2c_message(struct hakios_hsi2c *bus, uint8_t addr, bool reading, uint8_t *buf, uint32_t len, bool stop)
{
	char h[512];
	uint32_t err;

	if (reading) {
		err = seq_i2c_read(bus->name, addr, buf, len);
	} else {
		err = seq_i2c_write(bus->name, addr, buf, len);
	}
	hex(h, sizeof(h), buf, len);
	seq_trace("i2c %s: %#04x %s [%s]%s -> %u", bus->name, addr, reading ? "R" : "W", h, stop ? "" : " (no stop)", err);
	bus->transfers++;
	if (err) {
		bus->errors++;
		bus->last_error = err;
	}
	return err;
}

uint32_t
hakios_hsi2c_read_reg(struct hakios_hsi2c *bus, uint8_t addr, uint8_t reg, uint8_t *buf, uint32_t len)
{
	uint32_t err = hakios_hsi2c_message(bus, addr, false, &reg, 1, false);

	return err ? err : hakios_hsi2c_message(bus, addr, true, buf, len, true);
}

/* ---- pins ---- */

bool hakios_exynos_gpio_set(uint64_t b, unsigned p, bool h) { seq_trace("gpio %#llx.%u set %d", (unsigned long long)b, p, h); return true; }
bool hakios_exynos_gpio_out(uint64_t b, unsigned p, bool h) { seq_trace("gpio %#llx.%u out %d", (unsigned long long)b, p, h); return true; }
bool hakios_exynos_gpio_in(uint64_t b, unsigned p) { seq_trace("gpio %#llx.%u in", (unsigned long long)b, p); return true; }
bool hakios_exynos_gpio_function(uint64_t b, unsigned p, uint32_t f) { seq_trace("gpio %#llx.%u function %u", (unsigned long long)b, p, f); return true; }
bool hakios_exynos_gpio_pull(uint64_t b, unsigned p, uint32_t u) { seq_trace("gpio %#llx.%u pull %u", (unsigned long long)b, p, u); return true; }
bool hakios_exynos_gpio_drive(uint64_t b, unsigned p, unsigned w, uint32_t s) { seq_trace("gpio %#llx.%u drive %u %u", (unsigned long long)b, p, w, s); return true; }
bool hakios_exynos_gpio_field(uint64_t b, uint32_t r, uint32_t m, uint32_t v) { seq_trace("gpio %#llx field %#x %#x %#x", (unsigned long long)b, r, m, v); return true; }
int hakios_exynos_gpio_get(uint64_t b, unsigned p) { seq_trace("gpio %#llx.%u get", (unsigned long long)b, p); return 0; }

/* ---- threads, locks, sleeping: one thread, run in turn ---- */

struct pending { thread_continue_t fn; void *arg; };
static struct pending threads[8];
static unsigned nthreads, next_thread;

kern_return_t
kernel_thread_start(thread_continue_t fn, void *arg, thread_t *t)
{
	seq_trace("thread start");
	threads[nthreads].fn = fn;
	threads[nthreads].arg = arg;
	*t = (thread_t)(uintptr_t)(++nthreads);
	return KERN_SUCCESS;
}
kern_return_t kernel_thread_start_priority(thread_continue_t fn, void *arg, integer_t pri, thread_t *t) { (void)pri; return kernel_thread_start(fn, arg, t); }

bool
seq_run_next_thread(void)
{
	if (next_thread >= nthreads) {
		return false;
	}
	threads[next_thread].fn(threads[next_thread].arg, 0);
	next_thread++;
	return true;
}

void thread_deallocate(thread_t t) { (void)t; }
kern_return_t thread_terminate(thread_t t) { (void)t; return KERN_SUCCESS; }
void
thread_terminate_self(void)
{
	seq_trace("thread ends");
	longjmp(seq_cut, 2);
}
void thread_set_thread_name(thread_t t, const char *n) { (void)t; (void)n; }
thread_t current_thread(void) { return (thread_t)(uintptr_t)1; }
void lck_mtx_lock(lck_mtx_t *m) { m->held++; }
void lck_mtx_unlock(lck_mtx_t *m) { m->held--; }
void lck_spin_lock(lck_spin_t *m) { m->held++; }
void lck_spin_unlock(lck_spin_t *m) { m->held--; }

int
msleep(void *chan, lck_mtx_t *mtx, int pri, const char *wmesg, struct timespec *ts)
{
	(void)chan;
	(void)mtx;
	(void)pri;
	seq_trace("msleep %s", wmesg);
	advance(ts ? (uint64_t)ts->tv_sec * 1000000000ULL + (uint64_t)ts->tv_nsec : 1000000000ULL);
	return EWOULDBLOCK;
}
void wakeup(void *chan) { (void)chan; }
void wakeup_one(void *chan) { (void)chan; }
wait_result_t
assert_wait_deadline(event_t e, wait_interrupt_t i, uint64_t deadline)
{
	(void)e;
	(void)i;
	if (deadline > now_ns) {
		advance(deadline - now_ns);
	}
	return THREAD_TIMED_OUT;
}
wait_result_t assert_wait(event_t e, wait_interrupt_t i) { (void)e; (void)i; advance(1000000000ULL); return THREAD_TIMED_OUT; }
wait_result_t thread_block(thread_continue_t c) { (void)c; return THREAD_TIMED_OUT; }
kern_return_t thread_wakeup_prim(event_t e, boolean_t one, wait_result_t r) { (void)e; (void)one; (void)r; return KERN_SUCCESS; }

/* ---- what the driver asks of BSD: answered "nobody" (no reader, no files) ---- */

int seq_enodev(void) { return ENODEV; }
int cdevsw_add(int index, const struct cdevsw *csw) { (void)csw; seq_trace("cdevsw_add %d", index); return 42; }
void *
devfs_make_node(dev_t dev, int chrblk, uid_t uid, int gid, int perms, const char *fmt, ...)
{
	(void)dev;
	(void)chrblk;
	seq_trace("devfs %s uid %u gid %d mode %o", fmt, uid, gid, perms);
	return (void *)1;
}
int seq_sysctl_in(struct sysctl_req *r, void *p, size_t l) { (void)r; (void)p; (void)l; return 0; }
int seq_sysctl_out(struct sysctl_req *r, const void *p, size_t l) { (void)r; (void)p; (void)l; return 0; }
int sysctl_handle_int(struct sysctl_oid *o, void *a1, int a2, struct sysctl_req *r) { (void)o; (void)a1; (void)a2; (void)r; return 0; }
user_ssize_t uio_resid(struct uio *uio) { (void)uio; return 0; }
int uiomove(const char *cp, int n, struct uio *uio) { (void)cp; (void)n; (void)uio; return 0; }
int copyin(user_addr_t u, void *k, size_t l) { (void)u; (void)k; (void)l; return EFAULT; }
int copyout(const void *k, user_addr_t u, size_t l) { (void)k; (void)u; (void)l; return EFAULT; }
proc_t current_proc(void) { return NULL; }
int proc_selfpid(void) { return 1; }
int proc_selfppid(void) { return 0; }
void proc_selfname(char *buf, int size) { snprintf(buf, (size_t)size, "launchd"); }
int proc_pid(proc_t p) { (void)p; return 1; }
void proc_name(int pid, char *buf, int size) { (void)pid; snprintf(buf, (size_t)size, "launchd"); }
kauth_cred_t kauth_cred_get(void) { return NULL; }
uid_t kauth_cred_getuid(kauth_cred_t c) { (void)c; return 0; }
vfs_context_t vfs_context_kernel(void) { return NULL; }
proc_t vfs_context_proc(vfs_context_t c) { (void)c; return NULL; }
kauth_cred_t vfs_context_ucred(vfs_context_t c) { (void)c; return NULL; }
int vnode_open(const char *path, int f, int c, int fl, vnode_t *vpp, vfs_context_t ctx) { (void)f; (void)c; (void)fl; (void)ctx; seq_trace("vnode_open %s", path); *vpp = NULL; return ENOENT; }
int vnode_close(vnode_t vp, int f, vfs_context_t c) { (void)vp; (void)f; (void)c; return 0; }
int vnode_put(vnode_t vp) { (void)vp; return 0; }
int vn_getpath(vnode_t vp, char *b, int *l) { (void)vp; (void)b; (void)l; return ENOENT; }
int vn_rdwr(int rw, vnode_t vp, caddr_t b, int l, int64_t o, int s, int i, kauth_cred_t c, int *r, proc_t p) { (void)rw; (void)vp; (void)b; (void)l; (void)o; (void)s; (void)i; (void)c; (void)r; (void)p; return EIO; }
unsigned panic_active(void) { return 0; }
void loader_return(void) { }
int cpu_number(void) { return 0; }
int get_preemption_level(void) { return 0; }
vm_offset_t pe_arm_get_soc_base_phys(void) { return EXYNOS_SOC_BASE_PA; }
vm_offset_t ml_io_map_unmappable(vm_offset_t pa, vm_size_t size, unsigned flags) { (void)flags; return ml_io_map(pa, size); }
void ml_io_unmap(vm_offset_t addr, vm_size_t sz) { (void)addr; (void)sz; }
void FlushPoC_DcacheRegion(vm_offset_t va, size_t length) { (void)va; (void)length; }
void CleanPoC_DcacheRegion(vm_offset_t va, size_t length) { (void)va; (void)length; }
int seq_kprintf(const char *f, ...) { (void)f; return 0; }
vnode_t proc_getexecutablevnode(proc_t p) { (void)p; return NULL; }

/* the console's camshot: the picture's sum stands for the picture */
int
hakios_usb_picture(uintptr_t rgb, uint32_t width, uint32_t height, const char *what)
{
	const uint8_t *p = (const uint8_t *)rgb;
	uint64_t h = 1469598103934665603ULL;

	for (uint64_t i = 0; i < (uint64_t)width * height * 3; i++) {
		h = (h ^ p[i]) * 1099511628211ULL;
	}
	seq_trace("usb_picture %ux%u %s fnv1a %016llx", width, height, what, (unsigned long long)h);
	return 0;
}
