// SPDX-License-Identifier: MIT-0
/*
 * The few functions of the kernel that com.apple.uart.bluetooth's files use, as tools/bt_kctl_test.c has them:
 * tools/bt-host-test.sh puts this file in the place of every kernel header those files name. The locks say when one is taken
 * twice, or held where it must not be.
 */
#ifndef BT_KCTL_KERNEL_H
#define BT_KCTL_KERNEL_H

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifndef __unused
#define __unused __attribute__((unused))
#endif

int say(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
bool PE_parse_boot_argn(const char *name, void *value, int size);
bool PE_parse_boot_arg_str(const char *name, char *value, int size);
uint64_t mach_absolute_time(void);
#define absolutetime_to_nanoseconds(t, ns) (*(ns) = (t))
#define NSEC_PER_SEC    1000000000ull
#define NSEC_PER_MSEC   1000000ull
#define bzero(p, n)     memset(p, 0, n)
#undef strlcpy
#define strlcpy(to, from, cap) ((void)snprintf(to, cap, "%s", from))

typedef int32_t SInt32;
typedef int errno_t;
typedef uint32_t u_int32_t;
typedef unsigned int u_int;
typedef unsigned long u_long;

static inline bool
OSCompareAndSwap(uint32_t was, uint32_t is, volatile SInt32 *at)
{
	bool yes = (uint32_t)*at == was;

	*at = yes ? (SInt32)is : *at;
	return yes;
}

typedef struct { bool held; } lck_mtx_t;
#define LCK_GRP_DECLARE(name, text) int name##_unused __unused
#define LCK_MTX_DECLARE(name, group) lck_mtx_t name
extern int locks_held;
void lck_mtx_lock(lck_mtx_t *m);
void lck_mtx_unlock(lck_mtx_t *m);
bool lck_mtx_try_lock(lck_mtx_t *m);

typedef void *proc_t;
#define current_proc()  NULL
#define proc_pid(p)     77

/* kernel controls */
typedef struct mbuf { const uint8_t *b; size_t n; } *mbuf_t;
#define mbuf_pkthdr_len(m)      ((m)->n)
#define mbuf_copydata(m, off, len, to) (memcpy(to, (m)->b + (off), len), 0)
#define mbuf_freem(m)           ((void)(m))
typedef void *kern_ctl_ref;
struct sockaddr_ctl { uint32_t sc_unit; };
struct kern_ctl_reg {
	char ctl_name[96];
	uint32_t ctl_flags, ctl_recvsize;
	errno_t (*ctl_connect)(kern_ctl_ref, struct sockaddr_ctl *, void **);
	errno_t (*ctl_disconnect)(kern_ctl_ref, u_int32_t, void *);
	errno_t (*ctl_send)(kern_ctl_ref, u_int32_t, void *, mbuf_t, int);
	errno_t (*ctl_getopt)(kern_ctl_ref, u_int32_t, void *, int, void *, size_t *);
	errno_t (*ctl_setopt)(kern_ctl_ref, u_int32_t, void *, int, void *, size_t);
};
#define CTL_FLAG_REG_SOCK_STREAM 4
errno_t ctl_register(struct kern_ctl_reg *reg, kern_ctl_ref *ref);
errno_t ctl_enqueuedata(kern_ctl_ref ref, u_int32_t unit, void *b, size_t n, uint32_t flags);

/* termios, as much as the control answers with */
typedef unsigned long speed_t;
struct termios { unsigned long c_cflag; speed_t c_ispeed, c_ospeed; };
#define CS8     1
#define CREAD   2
#define CLOCAL  4
#define CRTSCTS 8
#define TIOCGETA  0x40487413
#define TIOCSETA  0x80487414
#define TIOCSETAW 0x80487415
#define TIOCSETAF 0x80487416

#define hakios_dev_open_check(what, programs) ((void)(programs), 0)

#endif /* BT_KCTL_KERNEL_H */
