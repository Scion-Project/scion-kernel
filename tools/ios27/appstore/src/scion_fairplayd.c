/*
 * SPDX-License-Identifier: MIT-0
 * scion-fairplayd: minimal Mach MIG responder for com.apple.fairplayd on non-SEP devices.
 *
 * Apple's fairplayd.H2 exits immediately without SEP hardware, leaving AppleMediaServices
 * (appstored, amsaccountsd, AppStore, itunesstored, locationd, Music) blocked waiting on
 * FairPlay MIG replies. This daemon checks in to the FairPlay Mach services via launchd
 * and answers every MIG request with KERN_FAILURE so callers take their immediate
 * fallback path (delegating Mescal signing to sapd and Anisette to unixnu-anisetted).
 */
#include <mach/mach.h>
#include <mach/ndr.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern kern_return_t bootstrap_check_in(mach_port_t bp, const char *service_name, mach_port_t *sp);

typedef struct {
	mach_msg_header_t Head;
	NDR_record_t NDR;
	kern_return_t RetCode;
} scion_mig_reply_error_t;

static volatile sig_atomic_t g_stop = 0;

static void
on_signal(int sig)
{
	(void)sig;
	g_stop = 1;
}

int
main(void)
{
	static const char *const kServices[] = {
		"com.apple.fairplayd",
		"com.apple.fairplayd.versioned",
		"com.apple.fairplayd.H2",
	};
	mach_port_t set = MACH_PORT_NULL;
	kern_return_t kr;
	int checked = 0;

	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);

	kr = mach_port_allocate(mach_task_self(), MACH_PORT_RIGHT_PORT_SET, &set);
	if (kr != KERN_SUCCESS) {
		fprintf(stderr, "scion-fairplayd: mach_port_allocate failed: 0x%x\n", kr);
		return 1;
	}

	for (size_t i = 0; i < sizeof(kServices) / sizeof(kServices[0]); i++) {
		mach_port_t sp = MACH_PORT_NULL;
		kr = bootstrap_check_in(bootstrap_port, kServices[i], &sp);
		if (kr == KERN_SUCCESS && MACH_PORT_VALID(sp)) {
			if (mach_port_move_member(mach_task_self(), sp, set) == KERN_SUCCESS) {
				checked++;
			}
		}
	}

	if (checked == 0) {
		fprintf(stderr, "scion-fairplayd: no FairPlay Mach services checked in; sleeping\n");
		while (!g_stop) {
			sleep(60);
		}
		return 0;
	}

	fprintf(stderr, "scion-fairplayd: serving %d FairPlay Mach service(s) (fast KERN_FAILURE)\n", checked);
	fflush(stderr);

	while (!g_stop) {
		union {
			mach_msg_header_t Head;
			unsigned char buf[8192];
		} req;
		memset(&req, 0, sizeof(req.Head));
		kr = mach_msg(&req.Head, MACH_RCV_MSG, 0, sizeof(req), set,
		    MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
		if (kr != KERN_SUCCESS) {
			if (g_stop) {
				break;
			}
			continue;
		}
		mach_port_t reply = req.Head.msgh_remote_port;
		if (MACH_PORT_VALID(reply)) {
			scion_mig_reply_error_t rep;
			memset(&rep, 0, sizeof(rep));
			rep.Head.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_MOVE_SEND_ONCE, 0);
			rep.Head.msgh_size = sizeof(rep);
			rep.Head.msgh_remote_port = reply;
			rep.Head.msgh_local_port = MACH_PORT_NULL;
			rep.Head.msgh_voucher_port = MACH_PORT_NULL;
			rep.Head.msgh_id = req.Head.msgh_id + 100;
			rep.NDR = NDR_record;
			rep.RetCode = KERN_FAILURE;
			(void)mach_msg(&rep.Head, MACH_SEND_MSG, sizeof(rep), 0, MACH_PORT_NULL,
			    MACH_MSG_TIMEOUT_NONE, MACH_PORT_NULL);
		}
	}

	return 0;
}
