/* SPDX-License-Identifier: MIT-0 */
/*
 * pid1.h: what a test's process 1 needs with no libc and no dyld (qemu/lga-ufs-*-test.py): XNU's system calls, lines on the
 * console, the kernel's arguments, eight processes at once, and a pattern that says where every byte belongs. Static
 * functions, one program per include. PID1_NAME, set first, begins every line it says.
 */
#ifndef SCION_PID1_H
#define SCION_PID1_H

#ifndef PID1_NAME
#error "PID1_NAME, the program's name, comes before pid1.h"
#endif

typedef unsigned long u64;
typedef unsigned int u32;
typedef unsigned char u8;

#define SYS_exit    1
#define SYS_fork    2
#define SYS_read    3
#define SYS_write   4
#define SYS_open    5
#define SYS_close   6
#define SYS_wait4   7
#define SYS_unlink  10
#define SYS_ioctl   54
#define SYS_reboot  55
#define SYS_fcntl   92
#define SYS_select  93
#define SYS_fsync   95
#define SYS_rename  128
#define SYS_mkdir   136
#define SYS_pread   153
#define SYS_pwrite  154
#define SYS_unmount 159
#define SYS_mount   167
#define SYS_sysctlbyname 274
#define SYS_statfs64 345
#define O_RDONLY    0
#define O_RDWR      2
#define O_CREAT     0x200
#define O_TRUNC     0x400

static int console;

/* XNU's system call: the number in x16, up to six arguments; the answer, or minus errno; *second: the second result (fork) */
static long
call(long num, long a, long b, long c, long d, long e, long f, long *second)
{
	register long x16 __asm__("x16") = num;
	register long x0 __asm__("x0") = a;
	register long x1 __asm__("x1") = b;
	register long x2 __asm__("x2") = c;
	register long x3 __asm__("x3") = d;
	register long x4 __asm__("x4") = e;
	register long x5 __asm__("x5") = f;
	long failed;

	__asm__ volatile ("svc #0x80\n\tcset %1, cs" : "+r" (x0), "=&r" (failed), "+r" (x1) : "r" (x16), "r" (x2), "r" (x3), "r" (x4),
	    "r" (x5) : "memory", "cc");
	if (second != 0) {
		*second = x1;
	}
	return failed ? -x0 : x0;
}

#define CALL3(n, a, b, c)       call(n, (long)(a), (long)(b), (long)(c), 0, 0, 0, 0)
#define CALL4(n, a, b, c, d)    call(n, (long)(a), (long)(b), (long)(c), (long)(d), 0, 0, 0)

/* ---- saying things, a line at a time ---- */

static char line[1400];
static u32 used;

static void
text(const char *s)
{
	while (*s != 0 && used < sizeof(line)) {
		line[used++] = *s++;
	}
}

static void
number(long v)
{
	char digits[24];
	int i = sizeof(digits);

	if (v < 0) {
		text("-");
		v = -v;
	}
	digits[--i] = 0;
	do {
		digits[--i] = (char)('0' + v % 10);
		v /= 10;
	} while (v != 0);
	text(digits + i);
}

static void
begin(const char *s)
{
	used = 0;
	text(PID1_NAME ": ");
	text(s);
}

static void
say(void)
{
	text("\n");
	CALL3(SYS_write, console, line, used);
}

static u32
length(const char *s)
{
	u32 n = 0;

	while (s[n] != 0) {
		n++;
	}
	return n;
}

/* a string sysctl, as "name=value" */
static void
show(const char *name)
{
	static char value[1024];
	u64 size = sizeof(value) - 1;

	begin(name);
	text("=");
	if (call(SYS_sysctlbyname, (long)name, length(name), (long)value, (long)&size, 0, 0, 0) == 0) {
		value[size < sizeof(value) ? size : sizeof(value) - 1] = 0;
		text(value);
	} else {
		text("(none)");
	}
	say();
}

/* the word is in the kernel's command line */
static int
asked(const char *word)
{
	static char args[2048 + 1];
	u64 size = sizeof(args) - 1;

	if (call(SYS_sysctlbyname, (long)"kern.bootargs", 13, (long)args, (long)&size, 0, 0, 0) != 0) {
		return 0;
	}
	for (char *c = args; *c != 0; c++) {
		u32 i = 0;

		while (word[i] != 0 && c[i] == word[i]) {
			i++;
		}
		if (word[i] == 0 && (c == args || c[-1] == ' ')) {
			return 1;
		}
	}
	return 0;
}

static void
seconds(long n)
{
	long tv[2] = { n, 0 };

	(void)call(SYS_select, 0, 0, 0, 0, (long)tv, 0, 0);
}

/* ---- the pattern: every eight bytes say where they are (the scripts work out the same) ---- */

static u64
word_at(u64 offset)
{
	u64 v = (offset / 8 + 1) * 0x9e3779b97f4a7c15ul;

	return v ^ v >> 29;
}

static void
fill(u8 *b, u64 offset, u32 len)
{
	for (u32 i = 0; i < len; i++) {
		b[i] = (u8)(word_at(offset + i) >> 8 * ((offset + i) % 8));
	}
}

static int
right(const u8 *b, u64 offset, u32 len)
{
	for (u32 i = 0; i < len; i++) {
		if (b[i] != (u8)(word_at(offset + i) >> 8 * ((offset + i) % 8))) {
			return 0;
		}
	}
	return 1;
}

/* ---- several at once ---- */

/* the work of `of` processes side by side, each told which one it is; how many of them said something was wrong */
static int
side_by_side(u32 of, int (*work)(u32 id, u64 with), u64 with)
{
	int bad = 0;

	for (u32 i = 0; i < of; i++) {
		long child = 0, pid = call(SYS_fork, 0, 0, 0, 0, 0, 0, &child);

		if (pid >= 0 && child == 1) {
			CALL3(SYS_exit, work(i, with), 0, 0);
		}
		bad += pid < 0;
	}
	for (;;) {
		int status = 0;
		long pid = CALL4(SYS_wait4, -1, &status, 0, 0);

		if (pid < 0) {
			break;
		}
		bad += status != 0;
	}
	return bad;
}

#endif
