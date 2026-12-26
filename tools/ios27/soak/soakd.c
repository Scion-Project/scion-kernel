/*
 * SPDX-License-Identifier: MIT-0
 * soakd: what a running iOS uses, written to the console every minute, for a long run on a TEST root (tools/ios27/soak/README.md).
 * One reading is a row of lines "SOAK KIND ...", all numbers absolute, so that soak-report.py can compare any two of them:
 *
 *   SOAK T up wall free active inactive wired compressor zones files vnodes     seconds, then MB, then counts
 *   SOAK S kernel's census of IOSurfaces (kern.hakios.sweetsurf)      SOAK O the memory overlay under the root (kern.hakios.overlay)
 *   SOAK P pid parent footprint_KB threads files ports cpu_s state band limit_MB group name     one per process. state is its first
 *          thread's: R runs or wants to, S stopped, W waits, U waits in the kernel, and the thread's priority, with an H before it
 *          when the whole process is suspended; band and limit are jetsam's; group is its jetsam coalition: the processes of one
 *          coalition share one turn at the processor
 *   SOAK M pid KB what                                                after a process at 70 % of its limit: what fills it (regions.c)
 *   SOAK F pid count what                                             every fifth time, a process with 200 open files or more: where
 *                                                                     they are (openfiles.c)
 *   SOAK Z used KB name                                               a kernel zone, SOAK W KB name = wired memory by owner,
 *   SOAK C count class                                                live IOKit objects; these three every tenth time
 *
 *   usage: soakd [SECONDS]      between two readings, 60 without it. Runs as root (another user sees no zones).
 */
#include <CoreFoundation/CoreFoundation.h>
#include <fcntl.h>
#include <mach/mach.h>
#include <mach/mach_time.h>
#include <mach_debug/mach_debug.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/resource.h>
#include <sys/sysctl.h>
#include <time.h>
#include <unistd.h>
#include "soakd.h"

/* libproc's and libsystem_kernel's, which the iPhoneOS SDK does not declare (XNU's bsd/sys/proc_info.h, proc_info_private.h, libproc) */
#define PROC_ALL_PIDS           1
#define PROC_PIDLISTFDS         1
#define PROC_PIDTASKINFO        4
#define PROC_PIDTHREADINFO      5
#define PROC_PIDLISTTHREADS     6
#define PROC_PIDT_SHORTBSDINFO  13
#define PROC_PIDCOALITIONINFO   20
#define PROC_PIDIPCTABLEINFO    32
struct proc_taskinfo {
	uint64_t virtual_size, resident_size, total_user, total_system, threads_user, threads_system;
	int32_t policy, faults, pageins, cow_faults, messages_sent, messages_received, syscalls_mach, syscalls_unix, csw, threadnum,
	    numrunning, priority;
};
struct proc_bsdshortinfo {
	uint32_t pid, ppid, pgid, status;
	char comm[16];
	uint32_t flags, uid, gid, ruid, rgid, svuid, svgid, rfu;
};
struct proc_threadinfo {
	uint64_t user_time, system_time;
	int32_t cpu_usage, policy, run_state, flags, sleep_time, curpri, priority, maxpriority;
	char name[64];
};
struct proc_ipctableinfo {
	uint32_t size, free;
};
struct proc_coalitions {
	uint64_t id[2], reserved[3];            /* 0: resource, 1: jetsam, whose threads are one thread group to the scheduler */
};
int proc_listpids(uint32_t type, uint32_t typeinfo, void *buffer, int buffersize);
int proc_name(int pid, void *buffer, uint32_t buffersize);
int proc_pid_rusage(int pid, int flavor, rusage_info_t *buffer);
/* bsd/sys/kern_memorystatus.h, private */
#define MEMORYSTATUS_CMD_GET_PRIORITY_LIST      1
struct jetsam {
	int32_t pid, band;
	uint64_t user_data;
	int32_t limit;
	uint32_t state;
};
int memorystatus_control(uint32_t command, int32_t pid, uint32_t flags, void *buffer, size_t size);

#define SITE_COUNTER    3u              /* VM_KERN_SITE_TYPE's value for a counter that is no owner */
#define SITE_TYPE       0xffu
#define SITE_WIRED      0x100u

typedef mach_port_t io_registry_entry_t;
extern io_registry_entry_t IORegistryGetRootEntry(mach_port_t main_port);
extern CFTypeRef IORegistryEntryCreateCFProperty(io_registry_entry_t entry, CFStringRef key, CFAllocatorRef allocator, uint32_t options);

static int console = -1;

void
say(const char *format, ...)
{
	char line[1024];
	va_list args;
	int n;

	va_start(args, format);
	n = vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	if (n > 0) {
		(void)write(console >= 0 ? console : STDOUT_FILENO, line, (size_t)n < sizeof(line) ? (size_t)n : sizeof(line) - 1);
	}
}

static int
number(const char *name)
{
	int value = -1;
	size_t size = sizeof(value);

	return sysctlbyname(name, &value, &size, NULL, 0) == 0 ? value : -1;
}

static void
text(char kind, const char *name)
{
	char value[800];
	size_t size = sizeof(value) - 1;

	/* a census longer than this is cut: the kernel fills what fits and says ENOMEM */
	memset(value, 0, sizeof(value));
	(void)sysctlbyname(name, value, &size, NULL, 0);
	if (value[0] != 0) {
		say("SOAK %c %s\n", kind, value);
	}
}

static double
seconds(uint64_t ticks)
{
	static mach_timebase_info_data_t base;

	if (base.denom == 0) {
		mach_timebase_info(&base);
	}
	return (double)ticks * base.numer / base.denom / 1e9;
}

/* A process may be held while its threads look like running */
static int
held(int pid)
{
	mach_port_t task = MACH_PORT_NULL;
	struct mach_task_basic_info info = {0};
	mach_msg_type_number_t n = MACH_TASK_BASIC_INFO_COUNT;

	if (task_name_for_pid(mach_task_self(), pid, &task) != KERN_SUCCESS) {
		return 0;
	}
	(void)task_info(task, MACH_TASK_BASIC_INFO, (task_info_t)&info, &n);
	mach_port_deallocate(mach_task_self(), task);
	return info.suspend_count > 0;
}

/* The state and priority of a process's first thread, as in "W31"; H in front when the whole process is held */
static void
first_thread(int pid, char out[16])
{
	uint64_t ids[256];              /* the call fills what fits */
	struct proc_threadinfo t = {0};

	strlcpy(out, "-", 16);
	if (proc_pidinfo(pid, PROC_PIDLISTTHREADS, 0, ids, sizeof(ids)) >= (int)sizeof(ids[0]) &&
	    proc_pidinfo(pid, PROC_PIDTHREADINFO, ids[0], &t, sizeof(t)) > 0) {
		snprintf(out, 16, "%s%c%d", held(pid) ? "H" : "", t.run_state >= 1 && t.run_state <= 5 ? "RSWUH"[t.run_state - 1] : '?', t.curpri);
	}
}

static void
processes(int print)
{
	static struct jetsam jetsam[2048];       /* the kernel takes 64 KB at most */
	int bands = memorystatus_control(MEMORYSTATUS_CMD_GET_PRIORITY_LIST, 0, 0, jetsam, sizeof(jetsam)) / (int)sizeof(jetsam[0]);
	static int pids[4096];
	static struct open_file files[8192];
	int n = proc_listpids(PROC_ALL_PIDS, 0, pids, sizeof(pids)) / (int)sizeof(pids[0]);

	for (int i = 0; i < n; i++) {
		struct proc_taskinfo task = {0};
		struct proc_bsdshortinfo bsd = {0};
		struct proc_ipctableinfo ports = {0};
		struct proc_coalitions coalitions = {0};
		struct rusage_info_v4 use = {0};
		char name[64] = "?";
		char state[16];
		int opened, j = 0;

		if (pids[i] == 0 || proc_pidinfo(pids[i], PROC_PIDTASKINFO, 0, &task, sizeof(task)) <= 0) {
			continue;
		}
		(void)proc_name(pids[i], name, sizeof(name));
		(void)proc_pidinfo(pids[i], PROC_PIDT_SHORTBSDINFO, 0, &bsd, sizeof(bsd));
		(void)proc_pidinfo(pids[i], PROC_PIDIPCTABLEINFO, 0, &ports, sizeof(ports));
		(void)proc_pidinfo(pids[i], PROC_PIDCOALITIONINFO, 0, &coalitions, sizeof(coalitions));
		(void)proc_pid_rusage(pids[i], RUSAGE_INFO_V4, (rusage_info_t *)&use);
		opened = proc_pidinfo(pids[i], PROC_PIDLISTFDS, 0, files, sizeof(files)) / (int)sizeof(files[0]);
		first_thread(pids[i], state);
		while (j < bands && jetsam[j].pid != pids[i]) {
			j++;
		}
		say("SOAK P %d %u %llu %d %d %u %.1f %s %d %d %llu %s\n", pids[i], bsd.ppid, use.ri_phys_footprint >> 10, task.threadnum, opened,
		    ports.size - ports.free, seconds(task.total_user + task.total_system), state,
		    j < bands ? jetsam[j].band : -1, j < bands ? jetsam[j].limit : -1, coalitions.id[1], name);
		if (j < bands && jetsam[j].limit > 0 && use.ri_phys_footprint / 1024 > (uint64_t)jetsam[j].limit * 700) {
			regions(pids[i], (unsigned)getpagesize() >> 10);
		}
		if (print && opened >= 200) {
			open_files(pids[i], files, opened);
		}
	}
}

/* zones and wired memory; returns the zones' bytes. Printed when `print` is set */
static uint64_t
kernel_memory(host_t host, int print)
{
	mach_zone_name_t *names = NULL;
	mach_zone_info_t *zones = NULL;
	mach_memory_info_t *sites = NULL;
	mach_msg_type_number_t names_n = 0, zones_n = 0, sites_n = 0;
	uint64_t sum = 0;
	kern_return_t kr = mach_memory_info(host, &names, &names_n, &zones, &zones_n, &sites, &sites_n);

	if (kr != KERN_SUCCESS) {
		say("SOAK ! mach_memory_info: %#x\n", kr);
		return 0;
	}
	for (unsigned i = 0; i < zones_n && i < names_n; i++) {
		sum += zones[i].mzi_cur_size;
		if (print && zones[i].mzi_cur_size >= 128 << 10) {
			say("SOAK Z %llu %llu %.79s\n", zones[i].mzi_count, zones[i].mzi_cur_size >> 10, names[i].mzn_name);
		}
	}
	for (unsigned i = 0; print && i < sites_n; i++) {
		if ((sites[i].flags & SITE_WIRED) && (sites[i].flags & SITE_TYPE) != SITE_COUNTER && sites[i].size >= 128 << 10) {
			if (sites[i].name[0] != 0) {
				say("SOAK W %llu %.79s\n", sites[i].size >> 10, sites[i].name);
			} else {
				say("SOAK W %llu type%llu.%llu.%u\n", sites[i].size >> 10, sites[i].flags & SITE_TYPE, sites[i].site, sites[i].tag);
			}
		}
	}
	vm_deallocate(mach_task_self(), (vm_address_t)names, names_n * sizeof(*names));
	vm_deallocate(mach_task_self(), (vm_address_t)zones, zones_n * sizeof(*zones));
	vm_deallocate(mach_task_self(), (vm_address_t)sites, sites_n * sizeof(*sites));
	return sum;
}

static void
class_line(const void *key, const void *value, void *context)
{
	char name[128];
	int64_t count = 0;

	(void)context;
	if (CFGetTypeID(value) == CFNumberGetTypeID() && CFNumberGetValue(value, kCFNumberSInt64Type, &count) && count >= 20 &&
	    CFStringGetCString(key, name, sizeof(name), kCFStringEncodingUTF8)) {
		say("SOAK C %lld %s\n", count, name);
	}
}

static void
kernel_objects(void)
{
	CFDictionaryRef all = IORegistryEntryCreateCFProperty(IORegistryGetRootEntry(MACH_PORT_NULL), CFSTR("IOKitDiagnostics"), NULL, 0);
	CFDictionaryRef classes = all != NULL ? CFDictionaryGetValue(all, CFSTR("Classes")) : NULL;

	if (classes != NULL) {
		CFDictionaryApplyFunction(classes, class_line, NULL);
	}
	if (all != NULL) {
		CFRelease(all);
	}
}

/* above everything that has a priority: when all processors are taken, a reading that waits its turn is minutes late */
static void
on_time(void)
{
	mach_timebase_info_data_t base;
	struct thread_time_constraint_policy p = {0};

	mach_timebase_info(&base);
	p.computation = (uint32_t)(20e6 * base.denom / base.numer);
	p.constraint = (uint32_t)(50e6 * base.denom / base.numer);
	p.preemptible = TRUE;
	(void)thread_policy_set(mach_thread_self(), THREAD_TIME_CONSTRAINT_POLICY, (thread_policy_t)&p, THREAD_TIME_CONSTRAINT_POLICY_COUNT);
}

int
main(int argc, char **argv)
{
	int every = argc > 1 && atoi(argv[1]) > 0 ? atoi(argv[1]) : 60;
	host_t host = mach_host_self();
	vm_size_t page = 0;

	console = open("/dev/console", O_WRONLY | O_NOCTTY);
	host_page_size(host, &page);
	on_time();
	for (unsigned round = 0;; round++) {
		vm_statistics64_data_t vm = {0};
		mach_msg_type_number_t n = HOST_VM_INFO64_REV1_COUNT;    /* a newer SDK's whole count is a complaint in the log */
		uint64_t zones = kernel_memory(host, round % 10 == 0);
		double mb = (double)page / (1 << 20);

		host_statistics64(host, HOST_VM_INFO64, (host_info64_t)&vm, &n);
		say("SOAK T %.1f %.1f %.0f %.0f %.0f %.0f %.0f %.1f %d %d\n", seconds(mach_continuous_time()),
		    clock_gettime_nsec_np(CLOCK_REALTIME) / 1e9, vm.free_count * mb, vm.active_count * mb, vm.inactive_count * mb,
		    vm.wire_count * mb, vm.compressor_page_count * mb, zones / 1048576.0, number("kern.num_files"), number("kern.num_vnodes"));
		text('S', "kern.hakios.sweetsurf");
		text('O', "kern.hakios.overlay");
		processes(round % 5 == 0);
		if (round % 10 == 0) {
			kernel_objects();
		}
		say("SOAK E %u\n", round);
		sleep((unsigned)every);
	}
}
