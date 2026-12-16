/*
 * joblog: read a launchd job's os_log on an iOS 27 root where logd is off (Scion, own code).
 *
 *   joblog on LABEL [-n]   restart the job with its os_log on its stderr, into /private/var/local/oslog/LABEL.log
 *   joblog off LABEL [-n]  restart the job as it was (or only stop it, if launchd would not start it at boot)
 *   joblog plist LABEL     print the job description as found, where it was found, and any launchctl override
 *
 * How: libsystem_trace formats every os_log message of a process whose environment has
 * OS_ACTIVITY_DT_MODE=YES and writes it to that process's stderr ("date proc[pid:tid] [category] text",
 * default level and up). launchd passes EnvironmentVariables on (it drops only DYLD_*), so the job is
 * restarted from a copy of its own description with that variable and StandardErrorPath/StandardOutPath
 * added. The description comes from /System/Library/xpc/launchd.plist (jobs started at boot),
 * /System/Library/xpc/launchd-disabled.plist (jobs a Scion root keeps off) or, last,
 * /System/Library/LaunchDaemons/LABEL.plist (iOS ships one for every job, loaded or not). A job disabled by a
 * launchctl override (/private/var/db/com.apple.xpc.launchd/disabled.plist) is refused: launchd would not load it. The copies are written to /private/var/local/oslog/jobs/.
 * Nothing on the root is changed; a reboot restores every job. -n prints the launchctl commands
 * instead of running them. Needs launchctl (/var/jb/usr/bin/launchctl on Scion roots).
 */
#include <CoreFoundation/CoreFoundation.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <spawn.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

extern char **environ;
#define DIR_OUT "/private/var/local/oslog"
static const char *launchctl = "/var/jb/usr/bin/launchctl";
static int dry;

static CFPropertyListRef load_plist(const char *path)
{
	CFURLRef u = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path, strlen(path), false);
	CFReadStreamRef s = CFReadStreamCreateWithFile(NULL, u);
	CFPropertyListRef p = NULL;
	if (s && CFReadStreamOpen(s)) {
		p = CFPropertyListCreateWithStream(NULL, s, 0, kCFPropertyListMutableContainersAndLeaves, NULL, NULL);
		CFReadStreamClose(s);
	}
	if (s) CFRelease(s);
	CFRelease(u);
	return p;
}

static int save_plist(CFPropertyListRef p, const char *path)
{
	CFDataRef d = CFPropertyListCreateData(NULL, p, kCFPropertyListXMLFormat_v1_0, 0, NULL);
	FILE *f = fopen(path, "w");
	if (!d || !f) { if (d) CFRelease(d); if (f) fclose(f); return -1; }
	fwrite(CFDataGetBytePtr(d), 1, (size_t)CFDataGetLength(d), f);
	fclose(f);
	CFRelease(d);
	return 0;
}

/* the job whose Label is label inside launchd.plist ({LaunchDaemons: {path: job}}) or launchd-disabled.plist ({path: job}) */
static CFMutableDictionaryRef find_in(const char *path, CFStringRef label)
{
	CFPropertyListRef p = load_plist(path);
	CFMutableDictionaryRef found = NULL;
	if (!p || CFGetTypeID(p) != CFDictionaryGetTypeID()) { if (p) CFRelease(p); return NULL; }
	CFDictionaryRef ld = CFDictionaryGetValue(p, CFSTR("LaunchDaemons"));
	if (!ld) ld = p;
	if (CFGetTypeID(ld) == CFDictionaryGetTypeID()) {
		CFIndex n = CFDictionaryGetCount(ld);
		const void **vals = calloc((size_t)n, sizeof(void *));
		CFDictionaryGetKeysAndValues(ld, NULL, vals);
		for (CFIndex i = 0; i < n && !found; i++) {
			if (CFGetTypeID(vals[i]) != CFDictionaryGetTypeID()) continue;
			CFStringRef l = CFDictionaryGetValue(vals[i], CFSTR("Label"));
			if (l && CFEqual(l, label)) found = (CFMutableDictionaryRef)CFRetain(vals[i]);
		}
		free(vals);
	}
	CFRelease(p);
	return found;
}

/* where the job is described: 1 launchd.plist (loaded at boot), 2 launchd-disabled.plist (kept off by this root),
 * 3 only its LaunchDaemons plist (iOS keeps one for every job, loaded or not) */
static const char *where_s[] = { "", "in launchd.plist", "in launchd-disabled.plist: kept off by this root",
	"only in LaunchDaemons: not in launchd.plist" };

static CFMutableDictionaryRef find_job(const char *label_c, int *where)
{
	CFStringRef label = CFStringCreateWithCString(NULL, label_c, kCFStringEncodingUTF8);
	CFMutableDictionaryRef j;
	char path[1024];
	*where = 1;
	if ((j = find_in("/System/Library/xpc/launchd.plist", label))) goto out;
	*where = 2;
	if ((j = find_in("/System/Library/xpc/launchd-disabled.plist", label))) goto out;
	*where = 3;
	snprintf(path, sizeof(path), "/System/Library/LaunchDaemons/%s.plist", label_c);
	if ((j = (CFMutableDictionaryRef)load_plist(path))) goto out;
	*where = 0;
out:
	CFRelease(label);
	return j;
}

/* launchctl disable/enable override (launchd refuses to bootstrap a job disabled there) */
static bool override_disabled(const char *label_c)
{
	CFPropertyListRef p = load_plist("/private/var/db/com.apple.xpc.launchd/disabled.plist");
	bool off = false;
	if (p && CFGetTypeID(p) == CFDictionaryGetTypeID()) {
		CFStringRef label = CFStringCreateWithCString(NULL, label_c, kCFStringEncodingUTF8);
		CFTypeRef v = CFDictionaryGetValue(p, label);
		off = v && CFGetTypeID(v) == CFBooleanGetTypeID() && CFBooleanGetValue(v);
		CFRelease(label);
	}
	if (p) CFRelease(p);
	return off;
}

static int run(const char *a1, const char *a2, const char *a3)
{
	const char *argv[] = { launchctl, a1, a2, a3, NULL };
	pid_t pid;
	int st = 0;
	printf("+ launchctl %s %s%s%s\n", a1, a2, a3 ? " " : "", a3 ? a3 : "");
	if (dry) return 0;
	if (posix_spawn(&pid, launchctl, NULL, NULL, (char **)argv, environ) != 0) { perror("posix_spawn launchctl"); return -1; }
	waitpid(pid, &st, 0);
	return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

/* where launchd has the job now: "system/L" or "user/foreground/L", or NULL */
static const char *domain_of(const char *label, char *buf, size_t n)
{
	const char *doms[] = { "system", "user/foreground" };
	for (int i = 0; i < 2; i++) {
		snprintf(buf, n, "%s/%s", doms[i], label);
		const char *argv[] = { launchctl, "print", buf, NULL };
		pid_t pid; int st = 0;
		posix_spawn_file_actions_t fa;
		posix_spawn_file_actions_init(&fa);
		posix_spawn_file_actions_addopen(&fa, 1, "/dev/null", O_WRONLY, 0);
		posix_spawn_file_actions_addopen(&fa, 2, "/dev/null", O_WRONLY, 0);
		int r = posix_spawn(&pid, launchctl, &fa, NULL, (char **)argv, environ);
		posix_spawn_file_actions_destroy(&fa);
		if (r == 0 && waitpid(pid, &st, 0) > 0 && WIFEXITED(st) && WEXITSTATUS(st) == 0) return buf;
	}
	return NULL;
}

static void stop(const char *label)
{
	char d[300];
	const char *dom = domain_of(label, d, sizeof(d));
	if (!dom) return;
	run("bootout", dom, NULL);
	for (int i = 0; i < 20 && !dry && domain_of(label, d, sizeof(d)); i++) usleep(500000); /* bootout is asynchronous */
}

static void start(const char *plist, const char *label)
{
	char d[300];
	run("bootstrap", "system", plist);
	if (domain_of(label, d, sizeof(d)) || dry) run("kickstart", dry ? "system/LABEL" : d, NULL);
}

int main(int argc, char **argv)
{
	if (argc < 3) {
		fprintf(stderr, "usage: joblog on|off|plist LABEL [-n]\n");
		return 2;
	}
	const char *cmd = argv[1], *label = argv[2];
	int where;
	dry = argc > 3 && !strcmp(argv[3], "-n");
	if (access(launchctl, X_OK) != 0) launchctl = "/bin/launchctl";
	CFMutableDictionaryRef job = find_job(label, &where);
	if (!job) { fprintf(stderr, "joblog: no job labelled %s in launchd.plist, LaunchDaemons or launchd-disabled.plist\n", label); return 1; }
	mkdir(DIR_OUT, 0755);
	mkdir(DIR_OUT "/jobs", 0755);
	char orig[600], mod[600], log[600];
	snprintf(orig, sizeof(orig), DIR_OUT "/jobs/%s.plist", label);
	snprintf(mod, sizeof(mod), DIR_OUT "/jobs/%s.log.plist", label);
	snprintf(log, sizeof(log), DIR_OUT "/%s.log", label);
	bool ovr = override_disabled(label);
	if (!strcmp(cmd, "plist")) {
		CFDataRef d = CFPropertyListCreateData(NULL, job, kCFPropertyListXMLFormat_v1_0, 0, NULL);
		fwrite(CFDataGetBytePtr(d), 1, (size_t)CFDataGetLength(d), stdout);
		printf("(%s%s)\n", where_s[where], ovr ? "; launchctl override: disabled" : "");
		return 0;
	}
	if (save_plist(job, orig) != 0) { fprintf(stderr, "joblog: cannot write %s: %s\n", orig, strerror(errno)); return 1; }
	if (!strcmp(cmd, "on")) {
		CFMutableDictionaryRef env = (CFMutableDictionaryRef)CFDictionaryGetValue(job, CFSTR("EnvironmentVariables"));
		if (!env) {
			env = CFDictionaryCreateMutable(NULL, 0, &kCFTypeDictionaryKeyCallBacks, &kCFTypeDictionaryValueCallBacks);
			CFDictionarySetValue(job, CFSTR("EnvironmentVariables"), env);
			CFRelease(env);
		}
		CFDictionarySetValue(env, CFSTR("OS_ACTIVITY_DT_MODE"), CFSTR("YES"));
		CFStringRef lp = CFStringCreateWithCString(NULL, log, kCFStringEncodingUTF8);
		CFDictionarySetValue(job, CFSTR("StandardErrorPath"), lp);
		CFDictionarySetValue(job, CFSTR("StandardOutPath"), lp);
		CFRelease(lp);
		if (save_plist(job, mod) != 0) { fprintf(stderr, "joblog: cannot write %s\n", mod); return 1; }
		/* the log file must be writable by the job's user */
		FILE *f = fopen(log, "a");
		if (f) fclose(f);
		chmod(log, 0666);
		if (ovr) {
			fprintf(stderr, "joblog: %s is disabled by a launchctl override, so launchd would refuse it; "
			    "'launchctl enable system/%s' first (that change stays across reboots)\n", label, label);
			return 1;
		}
		stop(label);
		start(mod, label);
		printf("joblog: %s (%s) restarted with its os_log in %s\n", label, where_s[where], log);
	} else if (!strcmp(cmd, "off")) {
		stop(label);
		if (where == 1 && !ovr) {
			start(orig, label);
			printf("joblog: %s restarted as found\n", label);
		} else {
			printf("joblog: %s stopped (%s%s: not started at boot either)\n", label, where_s[where],
			    ovr ? "; launchctl override: disabled" : "");
		}
	} else {
		fprintf(stderr, "joblog: unknown command %s\n", cmd);
		return 2;
	}
	return 0;
}
