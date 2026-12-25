/* SPDX-License-Identifier: MIT-0 */
/*
 * The few functions of the kernel that the sensors' way to iOS uses, as tools/sensor_feed_test.c has them:
 * tools/sensor-feed-test.sh puts this file in the place of every kernel header those files name. There is one thread, so a
 * lock only says whether it is taken twice, and a reader that would sleep is told EINTR instead.
 */
#ifndef SENSOR_FEED_KERNEL_H
#define SENSOR_FEED_KERNEL_H

#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

#ifndef __unused
#define __unused        __attribute__((unused))
#endif
#define KERNEL          1

int say(const char *fmt, ...);            /* unchecked: a kernel's uint64_t is an unsigned long long, not so here */

typedef uintptr_t vm_offset_t;
typedef int wait_result_t, vfs_context_t, kauth_cred_t;
#ifndef __APPLE__ /* macOS's own headers have it */
typedef long user_ssize_t;
#endif
typedef struct proc *proc_t;
typedef struct vnode *vnode_t;
#define NULLVP          NULL
#define NSEC_PER_USEC   1000ull
#define NSEC_PER_MSEC   1000000ull
#define NSEC_PER_SEC    1000000000ull

typedef struct lck_mtx { int held; } lck_mtx_t;
typedef int lck_grp_t;
#define LCK_GRP_DECLARE(name, text) lck_grp_t name __unused
#define LCK_MTX_DECLARE(name, grp) lck_mtx_t name = { 0 * sizeof(grp) }
static inline void lck_mtx_lock(lck_mtx_t *l) { if (l->held++) { abort(); } }
static inline void lck_mtx_unlock(lck_mtx_t *l) { if (--l->held) { abort(); } }

extern uint64_t test_now_ns;
static inline uint64_t mach_absolute_time(void) { return test_now_ns; }
static inline void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns) { *ns = t; }
static inline void nanoseconds_to_absolutetime(uint64_t ns, uint64_t *t) { *t = ns; }
void delay_for_interval(uint32_t n, uint64_t unit);

struct uio { uint8_t *at; user_ssize_t left; bool to_program; };
static inline user_ssize_t uio_resid(struct uio *u) { return u->left; }
static inline void uio_setresid(struct uio *u, user_ssize_t n) { u->left = n; }
int uiomove(caddr_t at, int n, struct uio *u);

#define PZERO           22
#define PCATCH          0x100
int msleep(void *on, lck_mtx_t *lock, int priority, const char *why, void *deadline);
void wakeup(void *on);

struct cdevsw {
	int (*d_open)(dev_t, int, int, proc_t);
	int (*d_close)(dev_t, int, int, proc_t);
	int (*d_read)(dev_t, struct uio *, int);
	int (*d_write)(dev_t, struct uio *, int);
	void *d_ioctl, *d_stop, *d_reset, *d_select, *d_mmap, *d_strategy;
	int d_type;
};
#define eno_ioctl       NULL
#define eno_stop        NULL
#define eno_reset       NULL
#define eno_select      NULL
#define eno_mmap        NULL
#define eno_strat       NULL
int cdevsw_add(int at, const struct cdevsw *sw);
#define DEVFS_CHAR      0
#define UID_ROOT        0
#define GID_WHEEL       0
#undef makedev
#define makedev(major, minor) ((dev_t)((major) << 24 | (minor)))
void *devfs_make_node(dev_t dev, int kind, int uid, int gid, int mode, const char *name);
void proc_selfname(char *to, int cap);
int proc_selfpid(void);
int hakios_dev_open_check(const char *path, const char *const *programs);

/* the S9's reader inside the kernel (shub_selfread=) */
#define SYSCTL_DECL(x)
#define SYSCTL_INT(...)
#define FREAD           1
#define UIO_READ        0
#define UIO_SYSSPACE    2
#define vfs_context_kernel() 0
#define vfs_context_ucred(c) (c)
#define vfs_context_proc(c) NULL
int vnode_open(const char *path, int flags, int mode, int link, vnode_t *vp, vfs_context_t c);
int vnode_close(vnode_t vp, int flags, vfs_context_t c);
int vn_rdwr(int rw, vnode_t vp, caddr_t at, int n, off_t from, int seg, int flags, kauth_cred_t cred, int *left, proc_t p);

/* named by the S9's internal header and not used here */
struct hakios_exynos_spi { int none; };

#endif /* SENSOR_FEED_KERNEL_H */
