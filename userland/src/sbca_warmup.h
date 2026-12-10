/*
 * sbca_warmup.h: CoreAnimation's shader warm-up off backboardd's main thread (included by sbca.c, backboardd only).
 *
 * The cause (upstream oosexgang/hakios-xnu-kernel 236d342, iOS 27.2.1 24B156, the S9's build): +[CAWindowServer
 * serverWithOptions:] makes CoreAnimation's renderer (AccelServer::renderer()), whose CA::OGL::MetalContext::warmup_shaders
 * queues its Metal pipelines on the pipeline queue and waits for them all; only after that does backboardd's
 * StartWindowServer let other processes see the displays. Here the pipelines are translated by the Metal plug-in, which
 * takes seconds (tens of seconds on a cold shader cache), and a process that asks +[CADisplay displays] meanwhile is
 * answered 0xfb294002 and aborts in query_displays ("Unable to query displays from server (-81182718)"). On the S9 that is
 * chronod once a boot: SIGABRT from QuartzCore under a UIKit class's +initialize, 0xfb294002 in its registers (phone 1,
 * 9 Dec 2026, every boot).
 *
 * The warm-up is a virtual function whose base (CA::OGL::Context's) does nothing, and its pipelines are built on the
 * pipeline queue as CoreAnimation builds any other asynchronously: the MetalContext table's entry is sent to a serial
 * queue of its own, where a thread waits for the pipelines instead of the main thread. Left alone unless the entry holds
 * this build's function (QC_METAL_WARMUP_SLOT / QC_METAL_WARMUP_SHADERS in tools/ios27/builds/<BUILD>-sbca.txt, checked
 * by sbca_table.py verify), and unless sbwarm=1 is on the boot line (off by default until a phone boot has shown it).
 *
 * sbwarm=1  CoreAnimation's shader warm-up waits on a queue of its own, not on backboardd's main thread (off by default)
 */
#ifndef _SBCA_WARMUP_H_
#define _SBCA_WARMUP_H_
#if defined(QC_METAL_WARMUP_SLOT) && defined(QC_METAL_WARMUP_SHADERS)
#include <dispatch/dispatch.h>
#include <time.h>

static void (*warmup_original)(void *context, bool flag);

static void
warmup_in_the_background(void *context, bool flag)
{
	static dispatch_queue_t queue;
	static dispatch_once_t once;

	dispatch_once(&once, ^{
		queue = dispatch_queue_create("sbca.ca-warmup",
		    dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
	});
	say("sbca: sbwarm=1: CoreAnimation's shader warm-up goes on off the window server's main thread\n");
	dispatch_async(queue, ^{
		uint64_t start = clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
		warmup_original(context, flag);
		say("sbca: sbwarm=1: CoreAnimation's shader warm-up done in %.2f s\n",
		    (double)(clock_gettime_nsec_np(CLOCK_UPTIME_RAW) - start) / 1e9);
	});
}

static void
warmup_off_the_main_thread(void)
{
	if (!scion_boot_arg_is("sbwarm", "1")) {
		return;
	}
	warmup_original = (void (*)(void *, bool))replace_virtual("MetalContext::warmup_shaders", QC_METAL_WARMUP_SLOT,
	    QC_METAL_WARMUP_SHADERS, (void *)warmup_in_the_background);
}
#else
static void
warmup_off_the_main_thread(void)
{
}
#endif
#endif /* _SBCA_WARMUP_H_ */
