/*
 * SPDX-License-Identifier: MIT-0
 * lookprobe: which launchd Mach services can this process see?
 * For each name: bootstrap_look_up() on the inherited bootstrap port, then an XPC connection with one
 * synchronous message (CONNECTION_INVALID = the look-up failed; INTERRUPTED or a reply = the service exists).
 * Prints the uid, ppid and the bootstrap port so runs from the dev shell and from a launchd job can be compared.
 * No network traffic, nothing written. See docs/ios27/DEVSH.md ("Which launchd services a line can reach").
 * Build: xcrun -sdk iphoneos clang -arch arm64 -mios-version-min=16.0 -Wall -o lookprobe lookprobe.c && codesign -f -s - lookprobe
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <mach/mach.h>
/* servers/bootstrap.h is not in the iOS SDK; libSystem exports these. */
extern mach_port_t bootstrap_port;
kern_return_t bootstrap_look_up(mach_port_t bp, const char *service_name, mach_port_t *sp);
const char *bootstrap_strerror(kern_return_t r);
#include <xpc/xpc.h>
#include <dispatch/dispatch.h>

/* marked unavailable in the iOS SDK headers, but exported by libxpc */
extern xpc_connection_t lp_create_mach_service(const char *name, dispatch_queue_t q, uint64_t flags)
    __asm__("_xpc_connection_create_mach_service");

static const char *defaults[] = {
	"com.apple.dnssd.service", "com.apple.mDNSResponder.control", "com.apple.mDNSResponder_Helper",
	"com.apple.cfprefsd.daemon", "com.apple.lsd.mapdb", "com.apple.runningboard", "com.apple.CARenderServer",
	"com.apple.usymptomsd", "com.apple.nehelper", "com.apple.networkd", "com.apple.trustd",
	"com.apple.nsurlsessiond", "com.apple.scion.no.such.service", NULL
};

static void probe(const char *name)
{
	mach_port_t p = MACH_PORT_NULL;
	kern_return_t kr = bootstrap_look_up(bootstrap_port, name, &p);
	const char *xs = "?";

	xpc_connection_t c = lp_create_mach_service(name, NULL, 0);
	xpc_connection_set_event_handler(c, ^(xpc_object_t e) { (void)e; });
	xpc_connection_resume(c);
	xpc_object_t m = xpc_dictionary_create(NULL, NULL, 0);
	xpc_dictionary_set_uint64(m, "scion_lookprobe", 1);
	xpc_object_t r = xpc_connection_send_message_with_reply_sync(c, m);
	if (r == XPC_ERROR_CONNECTION_INVALID) {
		xs = "INVALID (look-up failed)";
	} else if (r == XPC_ERROR_CONNECTION_INTERRUPTED) {
		xs = "interrupted (service exists)";
	} else if (xpc_get_type(r) == XPC_TYPE_DICTIONARY) {
		xs = "reply (service exists)";
	} else if (xpc_get_type(r) == XPC_TYPE_ERROR) {
		xs = "other error";
	}
	xpc_connection_cancel(c);
	printf("LOOK %-36s bootstrap %d (0x%x %s)%s  xpc %s\n", name, kr, kr, kr ? bootstrap_strerror(kr) : "ok",
	    p != MACH_PORT_NULL ? " port" : "", xs);
	if (p != MACH_PORT_NULL) {
		mach_port_deallocate(mach_task_self(), p);
	}
}

int main(int argc, char **argv)
{
	setvbuf(stdout, NULL, _IOLBF, 0);
	printf("LOOKPROBE uid %d euid %d pid %d ppid %d bootstrap_port 0x%x\n", getuid(), geteuid(), getpid(), getppid(),
	    bootstrap_port);
	if (argc > 1) {
		for (int i = 1; i < argc; i++) {
			probe(argv[i]);
		}
	} else {
		for (int i = 0; defaults[i]; i++) {
			probe(defaults[i]);
		}
	}
	printf("LOOKPROBE-END\n");
	return 0;
}
