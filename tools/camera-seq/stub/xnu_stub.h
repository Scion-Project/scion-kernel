/* SPDX-License-Identifier: MIT-0 */
/* tools/camera-seq: just enough of XNU's kernel interface for the S9 camera driver to compile on a build machine. */
#ifndef XNU_STUB_H
#define XNU_STUB_H
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdarg.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>
typedef uintptr_t vm_offset_t;
typedef uintptr_t vm_size_t;
typedef uintptr_t vm_address_t;
typedef uint64_t vm_map_offset_t;
typedef uint32_t ppnum_t;
typedef int boolean_t;
typedef int kern_return_t;
typedef int errno_t;
/* XNU's own size: the build machine's C library may have another (glibc's is 64 bits) */
#include <sys/types.h>
typedef int32_t xnu_dev_t;
#define dev_t xnu_dev_t
typedef int64_t off_t_;
typedef void *thread_t;
typedef void (*thread_continue_t)(void *, int);
typedef int wait_result_t;
struct proc; struct uio; struct vnode;
#define KERN_SUCCESS 0
#define TRUE 1
#define FALSE 0
#define THREAD_NULL NULL
#define NSEC_PER_USEC 1000ULL
#define NSEC_PER_MSEC 1000000ULL
#define NSEC_PER_SEC 1000000000ULL
#define USEC_PER_SEC 1000000ULL
#define PAGE_SHIFT 14
#define PAGE_SIZE (1u << PAGE_SHIFT)
#define PAGE_MASK (PAGE_SIZE - 1)
#ifndef __printflike
#define __printflike(a, b) __attribute__((format(printf, a, b)))
#endif
#define __unused __attribute__((unused))
#define __improbable(x) (x)
#define __probable(x) (x)
#define OS_NOINLINE __attribute__((noinline))
/* time (tools/camera-seq/seq_fake.c: a virtual clock, 1 tick = 1 ns) */
uint64_t mach_absolute_time(void);
void absolutetime_to_nanoseconds(uint64_t t, uint64_t *ns);
void nanoseconds_to_absolutetime(uint64_t ns, uint64_t *t);
void clock_interval_to_deadline(uint32_t interval, uint32_t scale, uint64_t *deadline);
void clock_get_uptime(uint64_t *t);
void IOSleep(unsigned ms);
void IODelay(unsigned us);
void delay(int us);
/* log */
#define printf seq_kprintf
int seq_kprintf(const char *, ...);
void loader_log_line(const char *line);
/* boot-args */
boolean_t PE_parse_boot_argn(const char *name, void *ptr, int size);
/* mapping */
vm_offset_t ml_io_map(uint64_t pa, vm_size_t size);
vm_offset_t ml_io_map_wcomb(uint64_t pa, vm_size_t size);
uint64_t ml_static_vtop(vm_offset_t va);
/* memory */
void *kalloc_data(vm_size_t size, int flags);
void kfree_data(void *p, vm_size_t size);
#define Z_WAITOK 0
#define Z_ZERO 1
#define Z_NOFAIL 2

#define EXYNOS_STUB_EXTRA
#include "sys/hakios.exynos9810_soc.h"
#ifndef HAKIOS_SOC_HAS
#define HAKIOS_SOC_HAS(name) 1
#endif
typedef char *caddr_t;
typedef int64_t user_ssize_t;
typedef uint64_t user_addr_t;
typedef void *event_t;
typedef int wait_interrupt_t;
typedef int integer_t;
typedef void *pmap_t;
typedef uint64_t addr64_t;
typedef void *task_t;
typedef void *processor_t;
typedef struct vnode *vnode_t;
typedef struct vfs_context *vfs_context_t;
typedef struct ucred *kauth_cred_t;
typedef uint32_t uid_t;
typedef int pid_t;
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define MAX(a, b) ((a) > (b) ? (a) : (b))
#define NULLVP ((vnode_t)0)
#define PZERO 22
#define PCATCH 0x100
#define PRIBIO 16
#define FREAD 1
#define FWRITE 2
#define UID_ROOT 0
#define GID_WHEEL 0
#define UIO_READ 0
#define UIO_WRITE 1
#define UIO_SYSSPACE 2
#define IO_NODELOCKED 0
#define IO_UNIT 0
#define DEVFS_CHAR 0
#define OID_AUTO (-1)
#define CTLFLAG_RD 1
#define CTLFLAG_RW 3
#define CTLFLAG_WR 2
#define CTLFLAG_LOCKED 0
#define CTLFLAG_ANYBODY 0
#define CTLFLAG_KERN 0
#define CTLTYPE_INT 2
#define CTLTYPE_NODE 1
#define CTLTYPE_STRING 3
#define CTLTYPE_QUAD 4
#define CTLTYPE_OPAQUE 5
#define CTLTYPE_UINT 6
#define THREAD_UNINT 0
#define THREAD_INTERRUPTIBLE 1
#define THREAD_AWAKENED 0
#define THREAD_TIMED_OUT 1
#define THREAD_CONTINUE_NULL ((thread_continue_t)0)
#define EWOULDBLOCK EAGAIN
#define D_TTY 0
#define makedev(maj, min) (((maj) << 24) | (min))
#define major(d) (((d) >> 24) & 0xff)
#define minor(d) ((d) & 0xffffff)
#include <time.h>
#define USER_ADDR_NULL ((user_addr_t)0)
struct sysctl_oid { int unused; };
struct sysctl_req { user_addr_t oldptr; size_t oldlen; user_addr_t newptr; size_t newlen; };
#define SYSCTL_HANDLER_ARGS (struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req)
#define SYSCTL_DECL(name) extern struct sysctl_oid sysctl_stub_decl_##name
#define SYSCTL_NODE(parent, nbr, name, access, handler, descr) struct sysctl_oid sysctl_stub_node_##parent##_##name
#define SYSCTL_INT(parent, nbr, name, access, ptr, val, descr) static void *const sysctl_stub_##parent##_##name __attribute__((unused)) = (void *)(ptr)
#define SYSCTL_UINT(parent, nbr, name, access, ptr, val, descr) static void *const sysctl_stub_##parent##_##name __attribute__((unused)) = (void *)(ptr)
#define SYSCTL_QUAD(parent, nbr, name, access, ptr, descr) static void *const sysctl_stub_##parent##_##name __attribute__((unused)) = (void *)(ptr)
#define SYSCTL_PROC(parent, nbr, name, access, ptr, arg, handler, fmt, descr) static int (*const sysctl_stub_##parent##_##name)SYSCTL_HANDLER_ARGS __attribute__((unused)) = handler
#define SYSCTL_STRING(parent, nbr, name, access, arg, len, descr) static void *const sysctl_stub_##parent##_##name __attribute__((unused)) = (void *)(arg)
#define SYSCTL_IN(r, p, l) seq_sysctl_in((r), (p), (l))
#define SYSCTL_OUT(r, p, l) seq_sysctl_out((r), (p), (l))
int seq_sysctl_in(struct sysctl_req *r, void *p, size_t l);
int seq_sysctl_out(struct sysctl_req *r, const void *p, size_t l);
int sysctl_handle_int(struct sysctl_oid *oidp, void *arg1, int arg2, struct sysctl_req *req);
/* locks */
typedef struct { int held; } lck_grp_t;
typedef struct { int held; const char *name; } lck_mtx_t;
typedef struct { int held; } lck_spin_t;
#define LCK_GRP_DECLARE(var, name) lck_grp_t var = { 0 }
#define LCK_MTX_DECLARE(var, grp) lck_mtx_t var = { 0, #var }
#define LCK_SPIN_DECLARE(var, grp) lck_spin_t var = { 0 }
void lck_mtx_lock(lck_mtx_t *m);
void lck_mtx_unlock(lck_mtx_t *m);
void lck_spin_lock(lck_spin_t *m);
void lck_spin_unlock(lck_spin_t *m);
int msleep(void *chan, lck_mtx_t *mtx, int pri, const char *wmesg, struct timespec *ts);
void wakeup(void *chan);
void wakeup_one(void *chan);
wait_result_t assert_wait_deadline(event_t event, wait_interrupt_t interruptible, uint64_t deadline);
wait_result_t assert_wait(event_t event, wait_interrupt_t interruptible);
wait_result_t thread_block(thread_continue_t continuation);
kern_return_t thread_wakeup_prim(event_t event, boolean_t one_thread, wait_result_t result);
#define thread_wakeup(e) thread_wakeup_prim((e), FALSE, THREAD_AWAKENED)
/* threads */
kern_return_t kernel_thread_start(thread_continue_t, void *, thread_t *);
kern_return_t kernel_thread_start_priority(thread_continue_t, void *, integer_t, thread_t *);
void thread_deallocate(thread_t);
kern_return_t thread_terminate(thread_t);
void thread_terminate_self(void);
void thread_set_thread_name(thread_t, const char *);
thread_t current_thread(void);
void delay_for_interval(uint32_t interval, uint32_t scale_factor);
/* memory, mapping, cache */
vm_offset_t ml_io_map_unmappable(vm_offset_t pa, vm_size_t size, unsigned flags);
void ml_io_unmap(vm_offset_t addr, vm_size_t sz);
uint64_t kvtophys(vm_offset_t va);
void FlushPoC_DcacheRegion(vm_offset_t va, size_t length);
void CleanPoC_DcacheRegion(vm_offset_t va, size_t length);
boolean_t pmap_valid_page(ppnum_t pn);
vm_offset_t pe_arm_get_soc_base_phys(void);
vm_offset_t hakios_physmap_wc(uint64_t pa, uint64_t size);
vm_offset_t hakios_physmap_cached(uint64_t pa, uint64_t size);
vm_offset_t hakios_physmap(uint64_t pa, uint64_t size);
unsigned panic_active(void);
void loader_return(void);
int cpu_number(void);
int get_preemption_level(void);
/* the SMC (hakios_smc in the kernel; the drivers call it through a stub of their own name) */
/* BSD */
struct uio;
struct proc;
typedef struct proc *proc_t;
user_ssize_t uio_resid(struct uio *uio);
int uiomove(const char *cp, int n, struct uio *uio);
int copyin(user_addr_t uaddr, void *kaddr, size_t len);
int copyout(const void *kaddr, user_addr_t uaddr, size_t len);
proc_t current_proc(void);
int proc_selfpid(void);
int proc_selfppid(void);
void proc_selfname(char *buf, int size);
int proc_pid(proc_t p);
void proc_name(int pid, char *buf, int size);
kauth_cred_t kauth_cred_get(void);
uid_t kauth_cred_getuid(kauth_cred_t cred);
vfs_context_t vfs_context_kernel(void);
proc_t vfs_context_proc(vfs_context_t ctx);
kauth_cred_t vfs_context_ucred(vfs_context_t ctx);
int vnode_open(const char *path, int fmode, int cmode, int flags, vnode_t *vpp, vfs_context_t ctx);
int vnode_close(vnode_t vp, int flags, vfs_context_t ctx);
int vnode_put(vnode_t vp);
int vn_getpath(vnode_t vp, char *pathbuf, int *len);
int vn_rdwr(int rw, vnode_t vp, caddr_t base, int len, int64_t offset, int segflg, int ioflg, kauth_cred_t cred, int *aresid, proc_t p);
typedef int d_open_t(dev_t dev, int flags, int devtype, struct proc *p);
typedef int d_close_t(dev_t dev, int flags, int devtype, struct proc *p);
typedef int d_read_t(dev_t dev, struct uio *uio, int ioflag);
typedef int d_write_t(dev_t dev, struct uio *uio, int ioflag);
typedef int d_ioctl_t(dev_t dev, unsigned long cmd, caddr_t data, int fflag, struct proc *p);
typedef int d_stop_t(void *tp, int rw);
typedef int d_reset_t(int uban);
typedef int d_select_t(dev_t dev, int which, void *wql, struct proc *p);
typedef int d_mmap_t(void);
typedef int d_strategy_t(void *bp);
struct cdevsw {
	d_open_t *d_open; d_close_t *d_close; d_read_t *d_read; d_write_t *d_write; d_ioctl_t *d_ioctl;
	d_stop_t *d_stop; d_reset_t *d_reset; void *d_ttys; d_select_t *d_select; d_mmap_t *d_mmap;
	d_strategy_t *d_strategy; void *d_reserved_1; void *d_reserved_2; int d_type;
};
#define eno_opcl ((d_open_t *)seq_enodev)
#define eno_rdwrt ((d_read_t *)seq_enodev)
#define eno_ioctl ((d_ioctl_t *)seq_enodev)
#define eno_stop ((d_stop_t *)seq_enodev)
#define eno_reset ((d_reset_t *)seq_enodev)
#define eno_select ((d_select_t *)seq_enodev)
#define eno_mmap ((d_mmap_t *)seq_enodev)
#define eno_strat ((d_strategy_t *)seq_enodev)
#define nulldev ((void *)seq_enodev)
int seq_enodev(void);
int cdevsw_add(int index, const struct cdevsw *csw);
void *devfs_make_node(dev_t dev, int chrblk, uid_t uid, int gid, int perms, const char *fmt, ...);
#endif
